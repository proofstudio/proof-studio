// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "CopilotBridge.h"
#include "MixSession.h"
#include "NativeAudio.h"
#include "TerminalSession.h"
#include "Verification.h"
#include "VoiceInput.h"
#include "daw/domain/commands/TrackCommands.h"
#include "daw/domain/live/Router.h"
#include "daw/domain/serialization/Json.h"
#include "daw/domain/voice/PushToTalk.h"
#include "daw/engine/AudioSettings.h"
#include "daw/engine/ContentStore.h"
#include "daw/ui/panels/CopilotPanel.h"

#include <juce_audio_formats/juce_audio_formats.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <memory>
#include <string>
#include <vector>

// --verify-voix: the push-to-talk, from the key to the project, without
// a microphone and without a model. Files of the test set are played where the
// microphone would be (Microphone::injectForTest), the transcriber replays what
// Parakeet heard on them (parakeet-entendu.json), and the AI of the terminal is
// the fake one of --verify-ia (no model, no key). With
// --voix-transcripteur parakeet the model itself transcribes; with
// --voix-micro-reel, this machine's microphone is opened too, to measure that
// the output does not change.
//
// What it proves:
//   - without the key held, not one sample is read;
//   - a phrase said goes to the field of the terminal's AI, started for it, and
// leaves only at the person's Entrée;
//   - no phrase of the test set does anything by itself, sure or doubtful, the
//     project identical to the byte; a doubtful one says to read it again;
//   - every end but a release in time leaves nothing: too short, too long,
//     another key, the focus lost;
//   - the song is lowered while the key is held, and given back.

namespace daw::app
{
namespace
{

using domain::Value;
using domain::voice::PushToTalk;

constexpr int rightCtrl = PushToTalk::keyScanCode;

juce::File voiceSet()
{
    return CopilotBridge::servicesFolder().getChildFile("tests").getChildFile("voix");
}

std::vector<float> readSet(const std::string& id)
{
    std::vector<float> samples;
    juce::AudioFormatManager formats;
    formats.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> reader{
        formats.createReaderFor(voiceSet().getChildFile("synthese").getChildFile(id + ".wav"))};
    if (reader == nullptr)
        return samples;
    juce::AudioBuffer<float> buffer{1, static_cast<int>(reader->lengthInSamples)};
    reader->read(&buffer, 0, buffer.getNumSamples(), 0, true, false);
    samples.assign(buffer.getReadPointer(0), buffer.getReadPointer(0) + buffer.getNumSamples());
    return samples;
}

std::vector<std::string> setIds()
{
    std::vector<std::string> ids;
    juce::StringArray lines;
    voiceSet().getChildFile("phrases.tsv").readLines(lines);
    for (const auto& line : lines)
        if (line.isNotEmpty() && !line.startsWith("#"))
            ids.push_back(line.upToFirstOccurrenceOf("\t", false, false).toStdString());
    return ids;
}

} // namespace

struct Verification::VoiceRun
{
    std::vector<std::string> ids; // the test set, in order
    std::size_t at{0};            // the phrase being said
    double releaseAt{0.0};        // when the key goes up, on domain::live's clock
    std::string before;           // the project before the phrase
    std::size_t transcript{0};
    std::size_t depth{0};
    juce::String tableText;                          // the table, kept while a step writes its own
    std::shared_ptr<juce::StreamingSocket> intruder; // a connection without the token
    std::string intruderRead;
    bool intruderClosed{false};
    std::string heardText; // the sure phrase, as the transcriber heard it
    std::vector<std::string> doubtful;
    std::vector<std::string> sure;
    std::vector<double> latencies;
    std::int64_t samplesBefore{0};
    float duckedDb{0.0f};
    juce::String output;
    juce::String formatBefore;
};

void Verification::buildVoice()
{
    auto run = std::make_shared<VoiceRun>();
    if (voice_ == nullptr || store_ == nullptr)
    {
        add("la voix est là", [this] { check(false, "la voix et le magasin sont branchés"); });
        return;
    }
    if (!voiceSet().getChildFile("synthese").isDirectory())
    {
        // Windows' own voices recorded it: made on the machine, not kept in the repository.
        add("le jeu d'essai de la voix est là", [this] { check(false, "tests/voix/synthese est là"); });
        return;
    }
    run->ids = setIds();

    // The first launch of an installation builds the services' environment
    // after the voice was made absent: absent, then there once the
    // environment is, without a relaunch.
    add("une voix sans environnement est absente, puis là quand il arrive",
        [this]
        {
            const auto services = folder_.getChildFile("voix-installation");
            static_cast<void>(services.deleteRecursively());
            static_cast<void>(services.createDirectory());
            const auto replay = services.getChildFile("rejeu.json");
            static_cast<void>(replay.replaceWithText("{}"));
            VoiceService service{services, replay};
            check(service.stage() == VoiceService::Stage::absent, "absente sans environnement");
            const auto python = services.getChildFile(".venv/Scripts/python.exe");
            static_cast<void>(python.getParentDirectory().createDirectory());
            static_cast<void>(python.create());
            service.recheckInstalled();
            check(service.stage() == VoiceService::Stage::stopped, "là quand l'environnement arrive");
        });

    const auto stateBytes = [this] { return domain::json::write(state_.toValue()); };
    const auto table = [this] { return folder_.getChildFile("copilote-table.json"); };

    const auto terminalEnter = [this]
    {
        if (auto* proof = dynamic_cast<ui::CopilotPanel*>(panel("copilot")); proof != nullptr)
            static_cast<void>(proof->terminal().keyPressed(juce::KeyPress{juce::KeyPress::returnKey}));
    };

    // Says the phrase `id`: the file played where the microphone is, the key
    // held as long as it lasts, then released. A step for the press, one for
    // the release, one for what comes back.
    const auto say = [this, run](const std::string& title,
                                 std::function<std::string()> which,
                                 std::function<void()> whileHeld = {},
                                 bool button = false)
    {
        add(
            title + " : la touche tenue",
            [this, run, which, button]
            {
                const auto id = which();
                auto samples = readSet(id);
                const auto seconds = static_cast<double>(samples.size()) / Microphone::rate16k;
                voice_->microphoneDevice().injectForTest(std::move(samples));
                run->releaseAt = domain::live::now() + seconds + 0.3;
                if (button)
                    voice_->press();
                else
                    voice_->keyForTest(rightCtrl, true, true);
            },
            [run] { return domain::live::now() >= run->releaseAt; },
            20000.0);
        add(
            title + " : relâchée",
            [this, whileHeld, button]
            {
                if (whileHeld)
                    whileHeld();
                if (button)
                    voice_->release();
                else
                    voice_->keyForTest(rightCtrl, true, false);
            },
            [this]
            {
                const auto stage = voice_->stage();
                return stage == ui::VoiceHost::Stage::failed || stage == ui::VoiceHost::Stage::idle;
            },
            60000.0);
    };

    // --- the project, the copilot, the transcriber ------------------------------------
    add(
        "un projet aux noms du jeu d'essai, le copilote par une table",
        [this, run, table]
        {
            // The tracks of the test set's project (tests/voix/noms.json).
            for (const auto* name : {"808",
                                     "Kick",
                                     "Caisse claire",
                                     "Charleys",
                                     "Lead Pluck",
                                     "Pad Ambient",
                                     "Hi Hat Roll",
                                     "Basse",
                                     "Guitare",
                                     "Vocals",
                                     "Cordes",
                                     "Clap"})
            {
                const auto id = domain::TrackId::generate();
                check(bus_.execute(std::make_unique<domain::AddTrack>(id, name, 0.0)).ok(), name);
            }
            static_cast<void>(table().replaceWithText("{}"));
            // The window in front, whatever the machine does meanwhile: a
            // person using another application during the run must not end
            // the phrases (that case has a step of its own, below).
            voice_->inFront = [] { return true; };
            note(std::string{"transcripteur : "} + (voice_->service().installed() ? "installé" : "absent"));
        },
        [this] { return copilot_.status() == ui::CopilotHost::Status::ready; },
        60000.0);

    // --- nothing read without the key -------------------------------------------------
    add(
        "sans la touche : deux secondes, aucun échantillon lu",
        [this, run]
        {
            run->samplesBefore = voice_->microphoneDevice().samplesEverRead();
            run->releaseAt = domain::live::now() + 2.0;
        },
        [run] { return domain::live::now() >= run->releaseAt; },
        5000.0);
    add("rien n'a été lu",
        [this, run]
        {
            check(!voice_->microphoneDevice().isOpen(), "le micro n'est pas ouvert");
            check(voice_->microphoneDevice().samplesEverRead() == run->samplesBefore,
                  std::to_string(voice_->microphoneDevice().samplesEverRead() - run->samplesBefore) +
                      " échantillons lus sans la touche");
        });

    // --- a sure phrase said: in the field of the terminal's AI, gone at Entrée only ---
    add("une fausse IA sur la machine, pas encore lancée",
        [this]
        {
            installAssistant("claude.cmd", "claude");
            terminal_->end(); // looks for it again
            check(terminal_->assistant() == ui::TerminalHost::Assistant::ready, "trouvée, rien de démarré");
        });
    say(
        "« Baisse la caisse claire de trois décibels », dite",
        [] { return std::string{"c03"}; },
        [this, run, stateBytes]
        {
            run->before = stateBytes();
            run->depth = depth();
            run->duckedDb = edit_.getMasterVolumePlugin() != nullptr
                                ? edit_.getMasterVolumePlugin()->getVolumeDb()
                                : 0.0f;
        });
    add(
        "sûre : le terminal s'ouvre, l'IA démarre",
        [this, run]
        {
            check(std::abs(run->duckedDb - VoiceInput::duckDb) < 0.01f,
                  "le morceau baissé de 20 dB pendant la touche : " + std::to_string(run->duckedDb) + " dB");
            const auto master = edit_.getMasterVolumePlugin();
            check(master != nullptr && std::abs(master->getVolumeDb()) < 0.01f, "puis rendu à 0 dB");
            const auto& heard = voice_->lastHeard();
            check(heard.has_value() && !heard->doubtful && voice_->message().empty(), "jugée sûre");
            run->heardText = heard.has_value() ? heard->text : std::string{};
            run->latencies.push_back(voice_->lastLatencySeconds());
            note("du relâchement à la phrase : " + std::to_string(voice_->lastLatencySeconds()) + " s");
        },
        [this] { return terminalShows("\nFAUX-CONFIANCE"); },
        60000.0);
    add(
        "la personne accepte le dossier : la phrase dite est dans le champ",
        [this, terminalEnter]
        {
            check(terminal_->phraseWaits(), "elle attendait que l'IA soit branchée");
            terminalEnter();
        },
        [this, run] { return terminalShows("\n> " + run->heardText); },
        60000.0);
    add("rien ne part sans la personne",
        [this, run, stateBytes]
        {
            check(!terminalShows("FAUX-ENVOI="), "rien d'envoyé");
            check(stateBytes() == run->before && depth() == run->depth, "le projet, à l'octet");
        });
    add("Entrée l'envoie, entière", terminalEnter, [this] { return terminalShows("\nFAUX-FAIT="); }, 15000.0);
    add("reçue mot pour mot",
        [this, run]
        {
            // A narrow page cuts the line in two: the words, their spaces aside.
            juce::String shown;
            for (int line = 0; line < terminal_->screen()->rows(); ++line)
                shown << juce::String::fromUTF8(terminal_->screen()->line(line).c_str());
            const auto sent = juce::String::fromUTF8(("FAUX-ENVOI=" + run->heardText + "FAUX-FAIT=").c_str());
            check(shown.removeCharacters(" ").contains(sent.removeCharacters(" ")),
                  "« " + shown.toStdString() + " »");
        });
    add("l'IA retirée de la machine pour la suite",
        [this]
        {
            terminal_->end();
            static_cast<void>(
                mcpFile_().getSiblingFile("ia factice").getChildFile("claude.cmd").deleteFile());
            terminal_->end();
            check(terminal_->assistant() == ui::TerminalHost::Assistant::missing, "partie");
        });

    // --- a mix asked while the message thread is held: nothing starts ---
    // The bridge gave up after 2 s, but its task stayed queued
    // and started the mix later, on arguments already destroyed.
    add(
        "« mixe le morceau » pendant que le fil des messages est tenu 4 s",
        [this, run, table]
        {
            check(mix_ != nullptr && mix_->stage() == ui::MixHost::Stage::idle, "le mixage au repos, avant");
            run->tableText = table().loadFileAsString();
            check(table().replaceWithText(
                      R"({"mixe le morceau": [{"name": "mix.start", "arguments": {"punch": 0.5}}]})"),
                  "la table : mix.start");
            auto* bridge = dynamic_cast<CopilotBridge*>(&copilot_);
            check(bridge != nullptr, "le pont du copilote");
            if (bridge != nullptr)
                bridge->holdMessageThreadForTest("mix.start", 4000);
            run->transcript = copilot_.transcript().size();
            copilot_.ask("mixe le morceau");
        },
        [this, run]
        {
            return copilot_.transcript().size() > run->transcript + 1 &&
                   copilot_.status() != ui::CopilotHost::Status::working;
        },
        30000.0);
    add(
        "le fil rendu : deux secondes encore",
        [run] { run->releaseAt = domain::live::now() + 2.0; },
        [run] { return domain::live::now() >= run->releaseAt; },
        10000.0);
    add("le mixage n'a pas démarré",
        [this, run, table]
        {
            check(mix_ != nullptr && mix_->stage() == ui::MixHost::Stage::idle, "le mixage au repos");
            check(table().replaceWithText(run->tableText), "la table rendue");
        });

    // --- a local process that connects first, without the token: closed ---
    // The first process to connect became the copilot, and
    // could read the project and change it.
    add(
        "un autre processus se connecte avant le copilote, sans le jeton",
        [this, run]
        {
            auto* bridge = dynamic_cast<CopilotBridge*>(&copilot_);
            check(bridge != nullptr, "le pont du copilote");
            if (bridge == nullptr)
                return;
            copilot_.restart();
            run->intruder = std::make_shared<juce::StreamingSocket>();
            run->intruderRead.clear();
            run->intruderClosed = false;
            check(run->intruder->connect("127.0.0.1", bridge->portForTest(), 2000),
                  "connecté au port " + std::to_string(bridge->portForTest()));
            const std::string asked = R"({"jsonrpc":"2.0","id":1,"method":"state.get","params":{}})"
                                      "\n";
            check(run->intruder->write(asked.data(), static_cast<int>(asked.size())) ==
                      static_cast<int>(asked.size()),
                  "state.get demandé");
        },
        [run]
        {
            if (run->intruder == nullptr)
                return true;
            const auto ready = run->intruder->waitUntilReady(true, 0);
            if (ready < 0)
                run->intruderClosed = true;
            else if (ready > 0)
            {
                std::array<char, 4096> buffer{};
                const auto read = run->intruder->read(buffer.data(), static_cast<int>(buffer.size()), false);
                if (read <= 0)
                    run->intruderClosed = true;
                else
                    run->intruderRead.append(buffer.data(), static_cast<std::size_t>(read));
            }
            return run->intruderClosed;
        },
        30000.0);
    add(
        "l'autre processus fermé sans réponse, le copilote connecté",
        [this, run]
        {
            check(run->intruderClosed, "la connexion fermée par le DAW");
            check(run->intruderRead.find("result") == std::string::npos,
                  "aucune réponse : « " + run->intruderRead.substr(0, 80) + " »");
            run->intruder.reset();
        },
        [this] { return copilot_.status() == ui::CopilotHost::Status::ready; },
        60000.0);

    // --- every phrase of the test set: a doubtful one makes nothing -----------------
    for (std::size_t index = 0; index < run->ids.size(); ++index)
    {
        say(
            "phrase " + run->ids[index],
            [run, index] { return run->ids[index]; },
            [this, run, stateBytes]
            {
                run->before = stateBytes();
                run->transcript = copilot_.transcript().size();
            },
            index == 0); // the first by the button on the screen
        add(
            "phrase " + run->ids[index] + " : ce qu'elle fait",
            [this, run, index]
            {
                const auto& heard = voice_->lastHeard();
                const auto text = heard.has_value() ? heard->text : std::string{};
                if (heard.has_value() && !heard->doubtful)
                {
                    run->sure.push_back(run->ids[index]);
                    note("sûre : « " + text + " »");
                }
                else
                {
                    run->doubtful.push_back(run->ids[index]);
                    note("douteuse : « " + text + " » — " + voice_->message());
                    check(!heard.has_value() || voice_->message().rfind("Relis-la avant Entrée", 0) == 0,
                          "Proof dit de la relire");
                }
                run->latencies.push_back(voice_->lastLatencySeconds());
                run->releaseAt = domain::live::now() + 1.0;
            },
            [run] { return domain::live::now() >= run->releaseAt; },
            10000.0);
        add("phrase " + run->ids[index] + " : rien n'est parti",
            [this, run, stateBytes]
            {
                check(copilot_.transcript().size() == run->transcript, "le copilote n'a rien reçu");
                check(stateBytes() == run->before, "le projet à l'octet");
            });
    }
    add("le jeu d'essai : douteuses et sûres",
        [this, run]
        {
            std::string doubtful;
            for (const auto& id : run->doubtful)
                doubtful += id + " ";
            note(std::to_string(run->doubtful.size()) + " douteuses (aucune n'a rien fait) : " + doubtful);
            note(std::to_string(run->sure.size()) + " sûres, aucune partie seule");
            for (const auto* built : {"d01", "d02", "d03", "d04", "d05", "d06", "d07"})
                check(std::find(run->doubtful.begin(), run->doubtful.end(), built) != run->doubtful.end(),
                      std::string{built} + " est douteuse");
            auto times = run->latencies;
            std::sort(times.begin(), times.end());
            if (!times.empty())
                note("du relâchement à la phrase affichée : médiane " +
                     std::to_string(times[times.size() / 2]) + " s, au pire " + std::to_string(times.back()) +
                     " s, sur " + std::to_string(times.size()) + " phrases");
        });

    // --- every other end leaves nothing ------------------------------------------------
    const auto heldEnd = [this, run, stateBytes](const std::string& title,
                                                 double holdSeconds,
                                                 std::function<void()> during,
                                                 const std::string& said)
    {
        add(
            title,
            [this, run, stateBytes, holdSeconds]
            {
                run->before = stateBytes();
                run->transcript = copilot_.transcript().size();
                voice_->microphoneDevice().injectForTest(readSet("c01"));
                voice_->keyForTest(rightCtrl, true, true);
                run->releaseAt = domain::live::now() + holdSeconds;
            },
            [run] { return domain::live::now() >= run->releaseAt; },
            30000.0);
        add(
            title + " : rien",
            [this, during] { during(); },
            [this] { return voice_->stage() == ui::VoiceHost::Stage::idle; },
            5000.0);
        add(title + " : dit, et le projet à l'octet",
            [this, run, stateBytes, said]
            {
                check(voice_->message().find(said) != std::string::npos, "« " + voice_->message() + " »");
                check(!voice_->lastHeard().has_value(), "aucune phrase");
                check(copilot_.transcript().size() == run->transcript, "le copilote n'a rien reçu");
                check(stateBytes() == run->before, "le projet à l'octet");
                check(!voice_->microphoneDevice().isOpen(), "le micro fermé");
            });
    };
    // Released after 0.3 s by the clock, not by the next step: a step takes
    // longer than that to begin.
    add(
        "relâchée après 0,3 s",
        [this, run, stateBytes]
        {
            run->before = stateBytes();
            run->transcript = copilot_.transcript().size();
            voice_->microphoneDevice().injectForTest(readSet("c01"));
            voice_->keyForTest(rightCtrl, true, true);
            juce::Timer::callAfterDelay(300, [this] { voice_->keyForTest(rightCtrl, true, false); });
            run->releaseAt = domain::live::now() + 0.6;
        },
        [this, run]
        { return domain::live::now() >= run->releaseAt && voice_->stage() == ui::VoiceHost::Stage::idle; },
        5000.0);
    add("relâchée après 0,3 s : dit, et le projet à l'octet",
        [this, run, stateBytes]
        {
            check(voice_->message().find("trop court") != std::string::npos, "« " + voice_->message() + " »");
            check(!voice_->lastHeard().has_value(), "aucune phrase");
            check(copilot_.transcript().size() == run->transcript, "le copilote n'a rien reçu");
            check(stateBytes() == run->before, "le projet à l'octet");
            check(!voice_->microphoneDevice().isOpen(), "le micro fermé");
        });
    heldEnd(
        "une autre touche pendant la phrase (Z)",
        1.0,
        [this]
        {
            voice_->keyForTest(0x2C, false, true);
            voice_->keyForTest(0x2C, false, false);
            voice_->keyForTest(rightCtrl, true, false);
        },
        "autre touche");
    heldEnd(
        "la fenêtre perd la main pendant la phrase",
        1.0,
        [this] { voice_->inFront = [] { return false; }; },
        "perdu la main");
    add("la main rendue", [this] { voice_->inFront = [] { return true; }; });
    heldEnd("tenue plus de 15 s", 15.4, [] {}, "15 secondes");

    // --- no microphone, or one Windows refuses --------------------------------------
    // The device fails to open: the push-to-talk says it, and nothing else
    // moves — no phrase, nothing sent, the project and the song's level as
    // they were. The next press, the failure gone, opens again.
    const auto failing = [this, run, stateBytes](const std::string& title,
                                                 Microphone::FailureForTest failure,
                                                 const std::string& said)
    {
        add(
            title,
            [this, run, stateBytes, failure]
            {
                run->before = stateBytes();
                run->transcript = copilot_.transcript().size();
                voice_->microphoneDevice().failForTest(failure);
                voice_->keyForTest(rightCtrl, true, true);
                run->releaseAt = domain::live::now() + 1.0;
            },
            [run] { return domain::live::now() >= run->releaseAt; },
            5000.0);
        add(title + " : la touche tenue",
            [this, run, said]
            {
                check(voice_->stage() == ui::VoiceHost::Stage::failed, "le push-to-talk dit l'échec");
                check(voice_->message().find(said) != std::string::npos, "« " + voice_->message() + " »");
                check(!voice_->microphoneDevice().isOpen(), "aucun micro ouvert");
                const auto master = edit_.getMasterVolumePlugin();
                check(master != nullptr && std::abs(master->getVolumeDb()) < 0.01f,
                      "le morceau n'est pas baissé");
                voice_->keyForTest(rightCtrl, true, false);
            });
        add(title + " : relâchée, rien n'a bougé",
            [this, run, stateBytes, said]
            {
                check(voice_->message().find(said) != std::string::npos,
                      "toujours dit : « " + voice_->message() + " »");
                check(!voice_->lastHeard().has_value(), "aucune phrase");
                check(copilot_.transcript().size() == run->transcript, "le copilote n'a rien reçu");
                check(stateBytes() == run->before, "le projet à l'octet");
                voice_->microphoneDevice().failForTest(Microphone::FailureForTest::none);
            });
    };
    failing("aucun micro sur la machine", Microphone::FailureForTest::absent, "aucun micro");
    failing("le micro refusé par Windows", Microphone::FailureForTest::refused, "réglages de Windows");
    add(
        "le micro rendu : la touche l'ouvre de nouveau",
        [this, run]
        {
            run->transcript = copilot_.transcript().size();
            voice_->microphoneDevice().injectForTest(readSet("c01"));
            voice_->keyForTest(rightCtrl, true, true);
            run->releaseAt = domain::live::now() + 1.0;
        },
        [this, run] { return domain::live::now() >= run->releaseAt && voice_->microphoneDevice().isOpen(); },
        5000.0);
    add(
        "le micro rendu : ouvert, puis abandonné par une autre touche",
        [this]
        {
            check(voice_->microphoneDevice().isOpen(),
                  "ouvert : « " + voice_->microphoneDevice().openedName().toStdString() + " »");
            voice_->keyForTest(0x2C, false, true);
            voice_->keyForTest(0x2C, false, false);
            voice_->keyForTest(rightCtrl, true, false);
        },
        [this] { return voice_->stage() == ui::VoiceHost::Stage::idle; },
        5000.0);

    // --- The copilot says it did what its group does not hold --------------
    auto before = std::make_shared<std::size_t>(0);
    const auto announced = std::string{"Compresseur posé sur 808, seuil à −18 dB, et 808 à "
                                       "−4 dB."};
    const auto asked = std::string{"compresse la 808"};
    add(
        "un copilote qui annonce un compresseur, son groupe ne règle que le volume",
        [this, table, before, announced, asked]
        {
            const domain::Track* eight = nullptr;
            for (const auto& track : state_.tracks())
                if (track.name == "808")
                    eight = &track;
            if (eight == nullptr)
                return check(false, "la piste 808");

            auto* volume = new juce::DynamicObject();
            volume->setProperty("trackId", juce::String{eight->id.toString()});
            volume->setProperty("volumeDb", -4.0);
            auto* call = new juce::DynamicObject();
            call->setProperty("name", "track.set_volume");
            call->setProperty("arguments", juce::var{volume});
            juce::Array<juce::var> commands;
            commands.add(juce::var{call});
            auto* entry = new juce::DynamicObject();
            entry->setProperty("text", juce::String::fromUTF8(announced.c_str()));
            entry->setProperty("commands", commands);
            auto* object = new juce::DynamicObject();
            object->setProperty(juce::String::fromUTF8(asked.c_str()), juce::var{entry});
            check(table().replaceWithText(juce::JSON::toString(juce::var{object})), "la table écrite");
            *before = copilot_.transcript().size();
            copilot_.ask(asked);
        },
        [this, before]
        {
            return copilot_.transcript().size() > *before + 2 &&
                   copilot_.status() != ui::CopilotHost::Status::working;
        },
        30000.0);
    add("le panneau dit ce qui est fait : le volume, pas le compresseur",
        [this, before, announced]
        {
            const auto& lines = copilot_.transcript();
            std::string said;
            std::string done;
            for (auto index = *before; index < lines.size(); ++index)
            {
                note("ligne : « " + lines[index].text + " »");
                if (lines[index].from == ui::CopilotHost::Line::From::copilot)
                    said = lines[index].text;
                if (lines[index].from == ui::CopilotHost::Line::From::daw)
                    done += lines[index].text;
            }
            check(said == announced, "la phrase du copilote reste la sienne, au-dessus");
            check(done == "Fait : volume de « 808 » : −4 dB.", "le DAW confirme le volume, seul");
            check(done.find("ompresseur") == std::string::npos, "le DAW ne confirme pas le compresseur");
            bool compressed = false;
            for (const auto& track : state_.tracks())
                if (track.name == "808")
                    compressed = !track.plugins.empty();
            check(!compressed, "aucun compresseur sur 808 dans le projet");
        });

    // --- A model that takes its time, then one that stops answering --------------
    // A long mixing request came back « Le modèle est
    // injoignable : The read operation timed out ». The provider now reads a
    // stream (services/tests/test_provider.py); here, what the panel says.
    auto working = std::make_shared<bool>(false);
    auto bytes = std::make_shared<std::string>();
    const auto slowAsked = std::string{"baisse la basse"};
    const auto silentAsked = std::string{"mixe tout le morceau"};
    add(
        "un copilote qui met 4 s à répondre : « au travail » pendant, puis sa réponse",
        [this, table, before, working, slowAsked, silentAsked]
        {
            const domain::Track* bass = nullptr;
            for (const auto& track : state_.tracks())
                if (track.name == "Basse")
                    bass = &track;
            if (bass == nullptr)
                return check(false, "la piste Basse");

            const auto text = juce::String{R"({")"} + juce::String::fromUTF8(slowAsked.c_str()) +
                              R"(": {"delay": 4, "text": "La basse baissée de 2 dB.", "commands": [)"
                              R"({"name": "track.set_volume", "arguments": {"trackId": ")" +
                              juce::String{bass->id.toString()} + R"(", "volumeDb": -2.0}}]}, ")" +
                              juce::String::fromUTF8(silentAsked.c_str()) + R"(": {"error": "silence"}})";
            check(table().replaceWithText(text), "la table écrite");
            *working = false;
            *before = copilot_.transcript().size();
            copilot_.ask(slowAsked);
        },
        [this, before, working]
        {
            *working = *working || copilot_.status() == ui::CopilotHost::Status::working;
            return copilot_.transcript().size() > *before + 2 &&
                   copilot_.status() != ui::CopilotHost::Status::working;
        },
        30000.0);
    add("la réponse lente arrive entière, et le DAW dit ce qui est fait",
        [this, before, working]
        {
            check(*working, "le copilote dit qu'il travaille pendant l'attente");
            std::string said;
            std::string done;
            const auto& lines = copilot_.transcript();
            for (auto index = *before; index < lines.size(); ++index)
            {
                note("ligne : « " + lines[index].text + " »");
                if (lines[index].from == ui::CopilotHost::Line::From::copilot)
                    said = lines[index].text;
                if (lines[index].from == ui::CopilotHost::Line::From::daw)
                    done += lines[index].text;
            }
            check(said == "La basse baissée de 2 dB.", "la phrase du copilote");
            check(done == "Fait : volume de « Basse » : −2 dB.", "le DAW dit ce qui est fait");
        });
    add(
        "un copilote dont le modèle se tait : la demande s'arrête",
        [this, before, bytes, silentAsked, stateBytes]
        {
            *bytes = stateBytes();
            *before = copilot_.transcript().size();
            copilot_.ask(silentAsked);
        },
        [this, before]
        {
            return copilot_.transcript().size() > *before + 2 &&
                   copilot_.status() != ui::CopilotHost::Status::working;
        },
        30000.0);
    add("le panneau le dit en français, avec quoi faire, et « Rien n'a été changé »",
        [this, before, bytes, stateBytes]
        {
            std::string said;
            std::string done;
            const auto& lines = copilot_.transcript();
            for (auto index = *before; index < lines.size(); ++index)
            {
                note("ligne : « " + lines[index].text + " »");
                if (lines[index].from == ui::CopilotHost::Line::From::copilot ||
                    lines[index].from == ui::CopilotHost::Line::From::failure)
                    said += lines[index].text;
                if (lines[index].from == ui::CopilotHost::Line::From::daw)
                    done += lines[index].text;
            }
            check(said.find("n'a plus rien envoyé") != std::string::npos &&
                      said.find("Réessaie") != std::string::npos,
                  "ce qui s'est passé et quoi faire");
            check(said.find("timed out") == std::string::npos &&
                      said.find("read operation") == std::string::npos,
                  "aucun mot anglais");
            check(done == "Rien n'a été changé dans le projet.", "le DAW dit que rien n'a changé");
            check(stateBytes() == *bytes, "le projet, à l'octet");
        });

    // --- « Réessayer » under the request that failed, « Arrêter » one under way
    // -------------
    add(
        "« Réessayer » sous la demande qui s'est tue : la même demande, cette fois répondue",
        [this, table, before, silentAsked]
        {
            check(copilot_.canRetry(), "« Réessayer » offert");
            check(table().replaceWithText(juce::String{R"({")"} +
                                          juce::String::fromUTF8(silentAsked.c_str()) +
                                          R"(": {"text": "Rien à mixer pour l'instant."}})"),
                  "la table écrite");
            *before = copilot_.transcript().size();
            copilot_.retry();
        },
        [this, before]
        {
            return copilot_.transcript().size() > *before + 2 &&
                   copilot_.status() != ui::CopilotHost::Status::working;
        },
        30000.0);
    add("la demande réessayée est la même, et « Réessayer » s'en va",
        [this, before, silentAsked]
        {
            const auto lines = copilot_.transcript();
            check(lines.size() > *before && lines[*before].text == silentAsked, "les mêmes mots, redemandés");
            bool answered = false;
            for (auto index = *before; index < lines.size(); ++index)
                answered = answered || lines[index].text == "Rien à mixer pour l'instant.";
            check(answered, "la réponse de la seconde fois");
            check(!copilot_.canRetry(), "plus de « Réessayer »");
        });
    const auto stopAsked = std::string{"remonte la basse doucement"};
    auto stoppedAt = std::make_shared<double>(0.0);
    add(
        "« Arrêter » pendant une demande lente : arrêtée aussitôt",
        [this, table, before, bytes, stateBytes, stopAsked]
        {
            const domain::Track* bass = nullptr;
            for (const auto& track : state_.tracks())
                if (track.name == "Basse")
                    bass = &track;
            if (bass == nullptr)
                return check(false, "la piste Basse");
            check(table().replaceWithText(juce::String{R"({")"} + juce::String::fromUTF8(stopAsked.c_str()) +
                                          R"(": {"delay": 5, "text": "Basse remontée.", "commands": [)"
                                          R"({"name": "track.set_volume", "arguments": {"trackId": ")" +
                                          juce::String{bass->id.toString()} + R"(", "volumeDb": 3.0}}]}})"),
                  "la table écrite");
            *bytes = stateBytes();
            *before = copilot_.transcript().size();
            copilot_.ask(stopAsked);
        },
        [this] { return copilot_.status() == ui::CopilotHost::Status::working; },
        10000.0);
    add(
        "« Arrêter » : dit, et le copilote est de nouveau prêt",
        [this, stoppedAt]
        {
            copilot_.stopRequest();
            *stoppedAt = domain::live::now();
            const auto lines = copilot_.transcript();
            check(!lines.empty() &&
                      lines.back().text == "Arrêté à ta demande. Rien n'a été changé dans le projet.",
                  "le panneau dit l'arrêt");
            check(copilot_.status() == ui::CopilotHost::Status::ready, "prêt aussitôt");
            check(copilot_.canRetry(), "« Réessayer » offert après l'arrêt");
        },
        [stoppedAt] { return domain::live::now() >= *stoppedAt + 8.0; }, // past the 5 s the answer takes
        20000.0);
    add("la demande arrêtée n'a rien appliqué, et sa réponse n'est pas montrée",
        [this, before, bytes, stateBytes]
        {
            const auto lines = copilot_.transcript();
            for (auto index = *before; index < lines.size(); ++index)
                note("ligne : « " + lines[index].text + " »");
            check(lines.size() == *before + 2, "la demande et l'arrêt, rien d'autre");
            check(stateBytes() == *bytes, "le projet, à l'octet");
        });

    // --- this machine's microphone, when asked: the output does not change ------------
    if (!realMicrophone_)
        return;
    const auto openAndCompare = [this, run](const std::string& where)
    {
        add(
            "le vrai micro, " + where + " : la sortie avant",
            [this, run]
            {
                auto* device = edit_.engine.getDeviceManager().deviceManager.getCurrentAudioDevice();
                run->output = device != nullptr ? device->getName() : juce::String{};
                const auto endpoint = native::renderEndpoint(run->output);
                run->formatBefore = endpoint.has_value() ? endpoint->format : juce::String{};
                note("sortie : « " + run->output.toStdString() + " », " + run->formatBefore.toStdString() +
                     (endpoint.has_value() && endpoint->bluetooth ? " (Bluetooth)" : ""));
                for (const auto& input : voice_->microphones())
                    note(std::string{"micro : « "} + input.name + " »" +
                         (input.bluetooth ? " (Bluetooth)" : ""));
                note("micro choisi : « " + voice_->microphone() + " »");
                voice_->microphoneDevice().injectForTest({});
                voice_->keyForTest(rightCtrl, true, true);
                run->releaseAt = domain::live::now() + 3.0;
            },
            [run] { return domain::live::now() >= run->releaseAt; },
            10000.0);
        add(
            "le vrai micro ouvert, " + where + " : la même sortie, au même format",
            [this, run]
            {
                check(voice_->microphoneDevice().isOpen(),
                      "ouvert : « " + voice_->microphoneDevice().openedName().toStdString() + " »");
                check(voice_->microphoneDevice().samplesEverRead() > 0, "il lit");
                auto* device = edit_.engine.getDeviceManager().deviceManager.getCurrentAudioDevice();
                const auto output = device != nullptr ? device->getName() : juce::String{};
                const auto endpoint = native::renderEndpoint(output);
                const auto format = endpoint.has_value() ? endpoint->format : juce::String{};
                check(output == run->output, "la même sortie : « " + output.toStdString() + " »");
                check(format == run->formatBefore && endpoint.has_value() && endpoint->active,
                      "le même format : " + format.toStdString());
                voice_->keyForTest(0x2C, false, true); // ends it, nothing sent
                voice_->keyForTest(0x2C, false, false);
                voice_->keyForTest(rightCtrl, true, false);
            },
            [this] { return voice_->stage() == ui::VoiceHost::Stage::idle; },
            5000.0);
    };
    openAndCompare("sortie actuelle");

    // The trap: the song on a Bluetooth headset, the
    // microphone open. When such a headset is there, the card is moved to it,
    // the microphone chosen (never the headset's) opened, the format compared.
    if (audio_ == nullptr)
        return;
    auto first = std::make_shared<engine::AudioSettings::Choice>();
    auto headset = std::make_shared<juce::String>();
    add(
        "un casque Bluetooth en sortie, s'il y en a un",
        [this, first, headset]
        {
            *first = audio_->current();
            for (const auto& output : audio_->outputs("Windows Audio"))
            {
                const auto endpoint = native::renderEndpoint(output);
                if (endpoint.has_value() && endpoint->bluetooth && endpoint->active)
                {
                    *headset = endpoint->name;
                    break;
                }
            }
            if (headset->isEmpty())
            {
                note("aucun casque Bluetooth branché : le piège n'est pas éprouvé ici");
                return;
            }
            check(audio_->apply({"Windows Audio", *headset, first->buffer}),
                  "la sortie sur « " + headset->toStdString() + " »");
            audio_->resetTiming();
        },
        [this, headset] { return headset->isEmpty() || audio_->timing().blocks >= 40; },
        10000.0);
    openAndCompare("casque Bluetooth en sortie");
    add("la carte du départ rouverte",
        [this, first, headset]
        {
            if (headset->isEmpty())
                return;
            check(audio_->apply(*first), "la carte du départ");
        });
}

} // namespace daw::app
