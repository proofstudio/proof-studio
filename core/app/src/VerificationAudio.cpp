// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "LivePlay.h"
#include "StallWatch.h"
#include "Verification.h"
#include "daw/domain/commands/PatternCommands.h"
#include "daw/domain/commands/TrackCommands.h"
#include "daw/domain/commands/TransportCommands.h"
#include "daw/engine/AudioSettings.h"
#include "daw/engine/LiveInput.h"
#include "daw/engine/PassingCard.h"
#include "daw/ui/panels/AudioPanel.h"

#include <algorithm>
#include <cmath>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#if JUCE_WINDOWS
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
// After windows.h, which it needs.
#include <tlhelp32.h>
#endif

// --verify-audio: the « Audio » window, on this machine's card.
//
// What it proves:
//   - a buffer chosen in the window is the one the card opens, read back
//     from the engine and measured on the blocks themselves;
//   - the latency the window shows is the one the live input measures, the
//     figure --verify-jeu gives;
//   - a buffer changed while the song plays and a note is held leaves no
//     note sounding, and the card plays on;
//   - a setup that does not open gives the old one back, and says so;
//   - the person's audio settings are the same, to the byte, after the run:
//     the engine played with a copy of them in the run's folder.
// What it does not prove: the ear. The card's own latency is the one it
// declares; a loopback cable measures it, in the phase of trials.

namespace daw::app
{
namespace
{

constexpr double heardDb = -60.0;
constexpr double silentDb = -90.0;
constexpr int sim = domain::live::Router::simulation;

// Blocks the clock must have measured on a card before its numbers count.
constexpr std::int64_t blocksToMeasure = 40;

// A card just opened settles for a second; its blocks are then measured for
// three: the opening's own hiccups are not the card's regime.
constexpr double settleMs = 1000.0;
constexpr double measureMs = 3000.0;

std::string fixed(double value, int decimals = 2)
{
    return juce::String(value, decimals).toStdString();
}

juce::File personalSettings()
{
    return juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
        .getChildFile("DAW IA")
        .getChildFile("Settings.xml");
}

// The file's bytes, compared whole: « the same, to the byte ».
juce::MemoryBlock bytesOf(const juce::File& file)
{
    juce::MemoryBlock bytes;
    if (file.existsAsFile())
        file.loadFileAsData(bytes);
    return bytes;
}

std::string fingerprint(const juce::MemoryBlock& bytes)
{
    return std::to_string(bytes.getSize()) + " octets, " +
           juce::String::toHexString(
               static_cast<juce::int64>(juce::String::fromUTF8(static_cast<const char*>(bytes.getData()),
                                                               static_cast<int>(bytes.getSize()))
                                            .hashCode64()))
               .toStdString();
}

std::string describe(const engine::AudioSettings::Choice& choice)
{
    return "« " + choice.output.toStdString() + " », " + choice.type.toStdString() + ", " +
           std::to_string(choice.buffer) + " échantillons";
}

} // namespace

struct Verification::AudioRun
{
    juce::MemoryBlock settingsBefore;
    juce::Time startedAt;
    engine::AudioSettings::Choice first;
    engine::AudioSettings::Choice chosen;
    domain::TrackId lead;
    domain::PatternId pattern;
    double settleUntilMs{0.0};
    double measuredFromMs{0.0};
    double restartWaitFrom{0.0};
    std::vector<engine::AudioSettings::Choice> regimes;
    juce::String exclusive; // the exclusive driver, empty when none opened
};

void Verification::buildAudio()
{
    auto run = std::make_shared<AudioRun>();
    if (audio_ == nullptr || router_ == nullptr || live_ == nullptr)
    {
        add("la carte son est là", [this] { check(false, "les réglages audio sont branchés"); });
        return;
    }

    add("tes réglages audio, avant",
        [this, run]
        {
            run->settingsBefore = bytesOf(personalSettings());
            run->startedAt = juce::Time::getCurrentTime();
            run->first = audio_->current();
            // The copy, proved by its bytes: plugins.xml, which nothing here
            // rewrites, is in the verification's folder as it is on the machine.
            const auto plugins = personalSettings().getSiblingFile("plugins.xml");
            if (plugins.existsAsFile())
                check(bytesOf(settings_.getChildFile("plugins.xml")) == bytesOf(plugins),
                      "plugins.xml copié à l'octet dans le dossier de la vérification");
            else
                note("pas de plugins.xml sur la machine : la copie n'est prouvée qu'à la fin");
            note("réglages de la machine : " + personalSettings().getFullPathName().toStdString() + ", " +
                 fingerprint(run->settingsBefore));
            note("la carte au départ : " + describe(run->first) + ", " + fixed(audio_->sampleRate(), 0) +
                 " Hz");
            for (const auto& type : audio_->types())
            {
                std::string sizes;
                for (const auto size : audio_->buffers(type, run->first.output))
                    sizes += (sizes.empty() ? "" : ", ") + std::to_string(size);
                note(type.toStdString() + " : " + (sizes.empty() ? "aucun tampon" : sizes));
                note(type.toStdString() +
                     ", sorties : " + audio_->outputs(type).joinIntoString(" | ").toStdString());
            }
        });

    // JUCE without DirectSound (JUCE_DIRECTSOUND=0): the
    // types are WASAPI's only, and neither DirectSound nor the WinMM wave
    // driver, where --verify-flux crashed once in memcpy on a widMessage
    // thread, is loaded in the process.
    add("ni DirectSound ni le pilote WinMM dans le processus",
        [this]
        {
            check(!audio_->types().contains("DirectSound"),
                  "aucun type « DirectSound » : " + audio_->types().joinIntoString(", ").toStdString());
#if JUCE_WINDOWS
            juce::StringArray modules;
            const auto snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE, GetCurrentProcessId());
            if (snapshot != INVALID_HANDLE_VALUE)
            {
                MODULEENTRY32W entry{};
                entry.dwSize = sizeof(entry);
                for (auto more = Module32FirstW(snapshot, &entry); more != FALSE;
                     more = Module32NextW(snapshot, &entry))
                    modules.add(juce::String{entry.szModule}.toLowerCase());
                CloseHandle(snapshot);
            }
            check(modules.size() > 10, std::to_string(modules.size()) + " modules lus");
            check(!modules.contains("dsound.dll"), "dsound.dll absent");
            // Still loaded, DirectSound gone: WinMM's MIDI
            // (Tracktion opens « Microsoft GS Wavetable Synth »), probable,
            // not proven. Said, not checked, until the MIDI is moved off WinMM.
            note(std::string{"wdmaud.drv "} + (modules.contains("wdmaud.drv") ? "chargé" : "absent"));
#endif
        });

    add(
        "F12 ouvre la fenêtre Audio, qui montre la carte telle que le moteur l'a ouverte",
        [this] { key(juce::KeyPress{juce::KeyPress::F12Key}); },
        [this] { return panel("audio") != nullptr; },
        3000.0);

    add("ce qu'elle montre et ce qu'elle conseille",
        [this]
        {
            const auto* window = dynamic_cast<ui::AudioPanel*>(panel("audio"));
            if (window == nullptr)
            {
                check(false, "la fenêtre Audio est un AudioPanel");
                return;
            }
            const auto now = audio_->current();
            check(window->bufferShown().startsWith(juce::String(now.buffer) + " "),
                  "le tampon affiché : « " + window->bufferShown().toStdString() + " »");
            note(window->adviceLine().toStdString());
            note(window->latencyLine().toStdString());
            note(window->blocksLine().toStdString());
        });

    // --- the advice is measured: the card tried, setup by setup
    add(
        "« Tester ma carte » essaie chaque réglage, puis rouvre celui du départ",
        [this]
        {
            auto* window = dynamic_cast<ui::AudioPanel*>(panel("audio"));
            if (window == nullptr)
                return;
            window->startTrial();
            check(audio_->trialRunning(), "l'essai a commencé");
        },
        [this] { return !audio_->trialRunning(); },
        90000.0);

    add("ce que l'essai a mesuré, et le conseil qu'il en tire",
        [this, run]
        {
            const auto trials = audio_->trials();
            check(!trials.empty(), std::to_string(trials.size()) + " réglages essayés");
            for (const auto& trial : trials)
                note(trial.type + ", " + std::to_string(trial.buffer) +
                     " échantillons : " + std::to_string(trial.timing.blocks) + " blocs, un toutes les " +
                     fixed(trial.timing.meanSeconds * 1000.0) + " ms, au pire " +
                     fixed(trial.timing.worstSeconds * 1000.0) + " ms, " + std::to_string(trial.timing.late) +
                     " décrochages ; la carte déclare " + fixed(trial.outputSeconds * 1000.0) +
                     " ms ; au pire de la touche à l'oreille " +
                     fixed(domain::live::worstKeyToEar(trial) * 1000.0) + " ms" +
                     (domain::live::held(trial) ? "" : " — ne tient pas"));

            const auto advice = audio_->advice();
            note("conseil : " + advice.sentence);
            check(advice.measured, "le conseil vient de l'essai");
            // Never a setup that dropped a block; the least wait among those
            // that held, at 256 or less when one held there.
            const domain::live::CardTrial* chosen = nullptr;
            double least = 1.0e9;
            double leastSmall = 1.0e9;
            for (const auto& trial : trials)
            {
                if (trial.type == advice.type && trial.buffer == advice.buffer)
                    chosen = &trial;
                if (!domain::live::held(trial))
                    continue;
                least = std::min(least, domain::live::worstKeyToEar(trial));
                if (trial.buffer <= domain::live::advisedMaxBuffer)
                    leastSmall = std::min(leastSmall, domain::live::worstKeyToEar(trial));
            }
            const auto anyHeld = least < 1.0e9;
            if (anyHeld)
            {
                // Read from the trial's own numbers, not by held(), which
                // the advice uses: a held() gone wrong would agree with itself.
                check(chosen != nullptr && chosen->timing.late == 0 &&
                          chosen->timing.blocks >= blocksToMeasure,
                      "le réglage conseillé a tenu sans décrocher" +
                          (chosen != nullptr
                               ? " : " + std::to_string(chosen->timing.late) + " décrochages en " +
                                     std::to_string(chosen->timing.blocks) + " blocs"
                               : std::string{}));
                const auto wanted = leastSmall < 1.0e9 ? leastSmall : least;
                check(chosen != nullptr && std::abs(domain::live::worstKeyToEar(*chosen) - wanted) < 1.0e-9,
                      "c'est celui qui attend le moins, au pire, parmi ceux qui tiennent");
            }
            else
            {
                check(advice.already, "aucun réglage n'a tenu : rien n'est conseillé");
            }
            check(audio_->current() == run->first,
                  "la carte du départ est rouverte : " + describe(audio_->current()));
            check(settings_.getChildFile("carte-audio.json").existsAsFile(),
                  "l'essai est gardé sur la machine (ici, la copie de la vérification)");
            audio_->resetTiming();
        });

    // --- a buffer chosen is the one the card opens
    add(
        "un tampon choisi dans la fenêtre est celui que la carte ouvre",
        [this, run]
        {
            auto* window = dynamic_cast<ui::AudioPanel*>(panel("audio"));
            if (window == nullptr)
                return;
            // Another buffer than the first, 256 samples when a driver offers
            // it: what the card opens is then told apart from what it had.
            // Chosen through the window, the driver first, then the buffer.
            for (const auto& type : audio_->types())
            {
                const auto sizes = audio_->buffers(type, run->first.output);
                auto size = std::find(sizes.begin(), sizes.end(), 256) != sizes.end() ? 256 : 0;
                for (const auto offered : sizes)
                    size = size != 0 ? size : (offered != run->first.buffer ? offered : 0);
                if (size == 0)
                    continue;
                run->chosen = {type, run->first.output, size};
                if (type != run->first.type)
                    window->chooseType(type.toStdString());
                window->chooseBuffer(size);
                return;
            }
            note("cette carte n'offre ni autre tampon ni autre pilote : rien à changer");
        },
        [this, run]
        {
            const auto timing = audio_->timing();
            return run->chosen.buffer == 0 ||
                   (audio_->current().buffer == run->chosen.buffer && timing.blocks >= blocksToMeasure);
        },
        8000.0);

    add(
        "une seconde pour se poser, puis trois secondes mesurées",
        [run]
        {
            run->settleUntilMs = juce::Time::getMillisecondCounterHiRes() + settleMs;
            run->measuredFromMs = 0.0;
        },
        [this, run]
        {
            const auto now = juce::Time::getMillisecondCounterHiRes();
            if (now < run->settleUntilMs)
                return false;
            if (run->measuredFromMs == 0.0)
            {
                audio_->resetTiming();
                run->measuredFromMs = now;
                return false;
            }
            return now - run->measuredFromMs >= measureMs && audio_->timing().blocks >= blocksToMeasure;
        },
        settleMs + measureMs + 3000.0);

    add("relu au moteur et mesuré sur les blocs",
        [this, run]
        {
            if (run->chosen.buffer == 0)
            {
                check(false, "un autre tampon a pu être choisi");
                return;
            }
            const auto now = audio_->current();
            const auto timing = audio_->timing();
            note("ouvert : " + describe(now) + " ; " + audio_->said().toStdString());
            check(now.type == run->chosen.type, "le pilote : " + now.type.toStdString());
            check(now.buffer == run->chosen.buffer,
                  "le moteur relit " + std::to_string(now.buffer) + " échantillons");
            check(timing.lastSize == run->chosen.buffer,
                  "les blocs que la carte demande en font " + std::to_string(timing.lastSize));
            const auto block = run->chosen.buffer / audio_->sampleRate();
            check(std::abs(timing.meanSeconds - block) < 0.25 * block,
                  "un bloc toutes les " + fixed(timing.meanSeconds * 1000.0) + " ms (attendu " +
                      fixed(block * 1000.0) + " ms), au pire " + fixed(timing.worstSeconds * 1000.0) +
                      " ms, " + std::to_string(timing.late) + " décrochages sur " +
                      std::to_string(timing.blocks) + " blocs");
            check(audio_->said().contains("ouvert"), "la fenêtre dit ce qui s'est ouvert");
        });

    // --- the latency shown is the one the live input measures
    add(
        "une piste jouée, un pattern en PAT",
        [this, run]
        {
            run->lead = domain::TrackId::generate();
            run->pattern = domain::PatternId::generate();
            check(bus_.execute(std::make_unique<domain::AddTrack>(run->lead, "Lead")).ok(), "la piste Lead");
            check(
                bus_.execute(std::make_unique<domain::CreatePattern>(run->pattern, std::string{}, 16.0)).ok(),
                "le pattern");
            check(bus_.execute(
                          std::make_unique<domain::TransportSetMode>(domain::PlayMode::pattern, run->pattern))
                      .ok(),
                  "PAT sur le pattern");
            selection_.selectTrack(run->lead);
            selection_.selectPattern(run->pattern);
            live_->follow();
        },
        [this, run] { return liveInputOf(run->lead) != nullptr && live_->target() == run->lead.toString(); },
        4000.0);

    add(
        "un la joué s'entend",
        [this] { check(router_->noteOn(sim, 1, 69, 100, domain::live::now()), "la note part"); },
        [this, run] { return levelOf(run->lead.toString()).peakDb > heardDb; },
        3000.0);

    add("la latence affichée est celle que le jeu mesure",
        [this, run]
        {
            const auto* input = liveInputOf(run->lead);
            const auto* window = dynamic_cast<ui::AudioPanel*>(panel("audio"));
            if (input == nullptr || window == nullptr)
            {
                check(false, "l'entrée du jeu et la fenêtre sont là");
                return;
            }
            const auto placed = input->lastPlaced();
            const auto measured = placed.rendered - placed.played;
            const auto card = audio_->outputLatencySeconds();
            const auto line = domain::live::describeLatency(measured, true, card);
            note("mesuré par le jeu : " + fixed(measured * 1000.0) + " ms, attente régulière " +
                 fixed(input->wait() * 1000.0) + " ms, la carte déclare " + fixed(card * 1000.0) + " ms");
            check(window->latencyLine() == juce::String::fromUTF8(line.c_str()),
                  "la fenêtre : « " + window->latencyLine().toStdString() + " »");
            // Regular only when the card's callback is: noted, the window
            // shows what was measured either way.
            note(std::abs(measured - input->wait()) < 0.001
                     ? "la note a attendu l'attente régulière, à la milliseconde"
                     : "la note a attendu " + fixed((measured - input->wait()) * 1000.0) +
                           " ms de plus que l'attente régulière : la carte n'appelle pas à intervalles "
                           "réguliers");
            check(input->wait() > run->chosen.buffer / audio_->sampleRate(),
                  "l'attente suit le tampon ouvert : plus d'un bloc de " +
                      std::to_string(run->chosen.buffer));
        });

    // --- changing the buffer while the song plays and a note is held
    add(
        "le morceau joue, le la tenu",
        [this]
        {
            if (!clock_.isPlaying())
                key(juce::KeyPress{juce::KeyPress::spaceKey});
        },
        [this, run] { return clock_.isPlaying() && levelOf(run->lead.toString()).peakDb > heardDb; },
        3000.0);

    add(
        "le tampon changé pendant la lecture : la note tenue se tait",
        [this, run]
        {
            auto* window = dynamic_cast<ui::AudioPanel*>(panel("audio"));
            if (window == nullptr)
                return;
            if (run->first.type != run->chosen.type)
                window->chooseType(run->first.type.toStdString());
            else
                window->chooseBuffer(run->first.buffer);
        },
        [this, run]
        {
            const auto* input = liveInputOf(run->lead);
            return audio_->current() == run->first && levelOf(run->lead.toString()).peakDb < silentDb &&
                   input != nullptr && input->heldNow() == 0;
        },
        6000.0);

    add(
        "le morceau n'a pas cessé : le projet joue toujours, le moteur repart",
        [this, run]
        {
            check(state_.transport().playing, "le projet joue toujours : aucun arrêt porté au domaine");
            run->restartWaitFrom = juce::Time::getMillisecondCounterHiRes();
        },
        [this] { return clock_.isPlaying(); },
        3000.0);

    add(
        "et la carte joue encore : une note neuve s'entend",
        [this, run]
        {
            note("le moteur est reparti " +
                 fixed(juce::Time::getMillisecondCounterHiRes() - run->restartWaitFrom, 0) +
                 " ms après que la note tenue s'est tue");
            check(!router_->noteOff(sim, 1, 69, domain::live::now()),
                  "le la n'était plus tenu : la réouverture l'avait relâché");
            check(router_->noteOn(sim, 1, 72, 100, domain::live::now()), "un do part");
        },
        [this, run] { return levelOf(run->lead.toString()).peakDb > heardDb; },
        3000.0);

    add(
        "relâché, le do se tait ; le morceau s'arrête",
        [this]
        {
            check(router_->noteOff(sim, 1, 72, domain::live::now()), "le relâché part");
            if (clock_.isPlaying())
                key(juce::KeyPress{juce::KeyPress::spaceKey});
        },
        [this, run] { return levelOf(run->lead.toString()).peakDb < silentDb && !clock_.isPlaying(); },
        3000.0);

    // --- a setup that does not open
    add(
        "une sortie qui n'existe pas : retour à l'ancienne, et la fenêtre le dit",
        [this, run]
        {
            const auto before = audio_->current();
            check(!audio_->apply({before.type, "Sortie qui n'existe pas", before.buffer}),
                  "le réglage est refusé");
            check(audio_->current() == before,
                  "la carte d'avant est rouverte : " + describe(audio_->current()));
            check(audio_->said().contains("ne s'ouvre pas"), "« " + audio_->said().toStdString() + " »");
            audio_->resetTiming();
        },
        [this] { return audio_->timing().blocks >= blocksToMeasure; },
        4000.0);

    // --- an exclusive card lost, its driver gone: the shared one
    // What a card that goes leaves, made on purpose: the device closed, and
    // the exclusive driver refused to the keeper, as when nothing it knows is
    // there any more. Never seen with a real card: said as a simulation.
    const juce::String shared{"Windows Audio"};
    add(
        "la carte ouverte en mode exclusif",
        [this, run]
        {
            for (const auto& type : audio_->types())
                if (type.contains("Exclusive"))
                {
                    const auto sizes = audio_->buffers(type, run->first.output);
                    if (sizes.empty())
                        break;
                    const auto size =
                        std::find(sizes.begin(), sizes.end(), 480) != sizes.end() ? 480 : sizes.front();
                    if (audio_->apply({type, run->first.output, size}))
                    {
                        run->exclusive = type;
                        audio_->resetTiming();
                    }
                    else
                        note("le mode exclusif ne s'ouvre pas : « " + audio_->said().toStdString() + " »");
                    break;
                }
            if (run->exclusive.isEmpty())
                note("pas de mode exclusif sur cette carte : le repli n'est pas éprouvé ici");
        },
        [this, run]
        {
            return run->exclusive.isEmpty() ||
                   (audio_->current().type == run->exclusive && audio_->timing().blocks >= blocksToMeasure);
        },
        8000.0);

    add(
        "l'exclusif perdu, son pilote parti avec la carte : repli sur le partagé",
        [this, run]
        {
            if (run->exclusive.isEmpty() || output_ == nullptr)
                return;
            check(audio_->current().type == run->exclusive, "au départ : " + describe(audio_->current()));
            output_->refuseTypeForTest(run->exclusive);
            output_->loseOutputForTest();
            audio_->resetTiming();
            output_->check();
        },
        [this, run, shared]
        {
            return run->exclusive.isEmpty() ||
                   (audio_->current().type == shared && audio_->timing().blocks >= blocksToMeasure);
        },
        8000.0);

    add(
        "le pilote exclusif revenu : la carte y retourne",
        [this, run, shared]
        {
            if (run->exclusive.isEmpty() || output_ == nullptr)
                return;
            const auto now = audio_->current();
            check(now.type == shared && now.output.isNotEmpty(), "le repli : " + describe(now));
            check(audio_->timing().blocks >= blocksToMeasure,
                  "le partagé joue : " + std::to_string(audio_->timing().blocks) + " blocs");
            output_->refuseTypeForTest({});
            audio_->resetTiming();
            output_->check();
        },
        [this, run]
        {
            return run->exclusive.isEmpty() ||
                   (audio_->current().type == run->exclusive && audio_->timing().blocks >= blocksToMeasure);
        },
        8000.0);

    add(
        "la carte du départ rouverte",
        [this, run]
        {
            if (run->exclusive.isEmpty())
                return;
            check(audio_->current().type == run->exclusive, "de retour : " + describe(audio_->current()));
            const auto reopened = audio_->apply(run->first);
            check(reopened && audio_->current() == run->first,
                  "la carte du départ : " + describe(audio_->current()));
            audio_->resetTiming();
        },
        [this] { return audio_->timing().blocks >= blocksToMeasure; },
        8000.0);

    // --- « Celle de Windows »: the output follows the
    // default of Windows during playback. The change of default is simulated
    // (the keeper is told another output is now Windows'), never a headset
    // really plugged in: said as a simulation.
    struct Following
    {
        juce::String other;
        engine::AudioSettings::Choice before;
    };
    auto following = std::make_shared<Following>();
    add(
        "« Celle de Windows » choisie : la sortie par défaut de Windows ouverte, et suivie",
        [this, run, following]
        {
            if (output_ == nullptr)
                return;
            following->before = audio_->current();
            const auto type = run->first.type;
            const auto windows = audio_->windowsDefault(type);
            for (const auto& name : audio_->outputs(type))
                if (name != windows && following->other.isEmpty())
                    following->other = name;
            check(audio_->apply({type, {}, run->first.buffer, true}), "« Celle de Windows » s'ouvre");
            check(audio_->current().followWindows && audio_->current().output == windows,
                  "ouverte : " + describe(audio_->current()));
            if (following->other.isEmpty())
                note("une seule sortie dans « " + type.toStdString() +
                     " » : le changement de sortie n'est pas éprouvé ici");
            static_cast<void>(bus_.execute(std::make_unique<domain::TransportPlay>()));
            audio_->resetTiming();
        },
        [this] { return audio_->timing().blocks >= blocksToMeasure; },
        8000.0);

    add(
        "Windows change de sortie pendant la lecture (simulé) : le son y passe",
        [this, following]
        {
            if (output_ == nullptr || following->other.isEmpty())
                return;
            output_->windowsDefaultForTest(following->other);
            audio_->resetTiming();
            output_->check();
        },
        [this, run, following]
        {
            return following->other.isEmpty() || (audio_->current().output == following->other &&
                                                  audio_->timing().blocks >= blocksToMeasure &&
                                                  levelOf(run->lead.toString()).peakDb > heardDb);
        },
        8000.0);

    add(
        "le son mesuré sur la nouvelle sortie, puis la sortie d'avant rouverte",
        [this, run, following]
        {
            if (output_ == nullptr)
                return;
            if (following->other.isNotEmpty())
            {
                check(audio_->current().output == following->other && audio_->current().followWindows,
                      "la nouvelle sortie de Windows : " + describe(audio_->current()));
                check(audio_->timing().blocks >= blocksToMeasure,
                      "elle joue : " + std::to_string(audio_->timing().blocks) + " blocs");
                const auto heard = levelOf(run->lead.toString()).peakDb;
                check(heard > heardDb, "la piste s'y entend : " + fixed(heard, 1) + " dBFS");
            }
            output_->windowsDefaultForTest({});
            static_cast<void>(bus_.execute(std::make_unique<domain::TransportStop>()));
            const auto back = audio_->apply(following->before);
            check(back, "les réglages d'avant : " + describe(audio_->current()));
            audio_->resetTiming();
        },
        [this] { return audio_->timing().blocks >= blocksToMeasure; },
        8000.0);

    // An output that changes without the keeper opening it, as a Bluetooth headset switched off makes the
    // driver fall back by itself: said under the position, where nothing was.
    auto moved = std::make_shared<juce::String>();
    add(
        "la sortie change sans Proof (un casque parti) : dit sous la position",
        [this, moved]
        {
            if (output_ == nullptr)
                return;
            const auto now = audio_->current();
            for (const auto& name : audio_->outputs(now.type))
                if (name != now.output && moved->isEmpty())
                    *moved = name;
            if (moved->isEmpty())
            {
                note("une seule sortie sur cette machine : non joué");
                return;
            }
            output_->moveOutputForTest(now.type, *moved);
        },
        [this, moved]
        { return moved->isEmpty() || clock_.outputNotice().find(moved->toStdString()) != std::string::npos; },
        6000.0);
    add("la phrase nomme la sortie où le son est passé",
        [this, moved]
        {
            if (!moved->isEmpty())
                check(clock_.outputNotice().find(moved->toStdString()) != std::string::npos,
                      "« " + clock_.outputNotice() + " » pour « " + moved->toStdString() + " »");
        });

    buildPassingCard(run);

    add("tes réglages audio, après : les mêmes, à l'octet",
        [this, run]
        {
            const auto after = bytesOf(personalSettings());
            check(after.getSize() > 0 && after == run->settingsBefore,
                  personalSettings().getFileName().toStdString() + " : " + fingerprint(after));
            // The buffers changed above are written by the engine where it
            // keeps its settings: there, during this run.
            const auto kept = settings_.getChildFile("Settings.xml");
            check(kept.existsAsFile() && kept.getLastModificationTime() >= run->startedAt,
                  "le moteur a écrit ses réglages dans le dossier de la vérification, pendant ce passage");
            check(!personalSettings().getSiblingFile("carte-audio.json").existsAsFile() ||
                      personalSettings().getSiblingFile("carte-audio.json").getLastModificationTime() <
                          juce::Time::getCurrentTime() - juce::RelativeTime::minutes(30),
                  "l'essai de la carte n'a rien écrit dans tes réglages");
        });
}

// --- A card that comes and goes: the freeze of a Bluetooth headset, played without a
// headset and without touching Windows. Windows put the output on it, Proof followed, the
// headset's endpoint went as it connected, and JUCE's close of it on the message thread never came back
// (AudioSes waited for ever in UnregisterAudioSessionNotification). Here a card of the run's own appears,
// the output follows it as « Celle de Windows » followed the headset, the song plays on it, then it goes
// and its close is held 10 s: the message thread must never stop more than 250 ms, and the sound must
// come back on Windows' output within a few blocks, said on the screen.
void Verification::buildPassingCard(const std::shared_ptr<AudioRun>& run)
{
    struct Passing
    {
        engine::PassingCardType* card{nullptr};
        engine::AudioSettings::Choice before;
        int over250{0};
        double leaveMs{0.0};
        double lastBlockMs{0.0};
        bool pressed{false};
    };
    auto passing = std::make_shared<Passing>();
    constexpr int heldMs = 10000;
    constexpr double stopMostMs = 250.0;
    // The time Windows takes to open its card, nothing waited for: the card left in 158 ms with the
    // reopening inside, the hole 162 ms, against twelve seconds and a frozen screen.
    constexpr double holeMostMs = 250.0;

    add(
        "une carte apparaît (simulée, la carte d'essai) : la sortie la suit",
        [this, passing]
        {
            if (output_ == nullptr)
                return;
            passing->before = audio_->current();
            auto card = std::make_unique<engine::PassingCardType>();
            passing->card = card.get();
            output_->addTypeForTest(std::move(card));
            passing->card->appear();
            const auto opened = audio_->apply({engine::PassingCardType::typeName, {}, 480, true});
            check(opened,
                  "« Celle de Windows » dans le pilote de la carte d'essai : " +
                      audio_->said().toStdString());
            audio_->resetTiming();
        },
        [this, passing]
        {
            return passing->card == nullptr ||
                   (audio_->current().output == engine::PassingCardType::outputName &&
                    passing->card->blocks() >= blocksToMeasure);
        },
        8000.0);

    // Played once the card plays: Tracktion settles on a card after it opened, and a play asked in between
    // is stopped by it (the engine test « passing card: an Edit plays on it »).
    add(
        "le morceau y joue",
        [this, passing]
        {
            if (passing->card != nullptr)
                static_cast<void>(bus_.execute(std::make_unique<domain::TransportPlay>()));
        },
        [this, passing] { return passing->card == nullptr || clock_.isPlaying(); },
        3000.0);

    add(
        "la carte part pendant la lecture, sa fermeture retenue 10 s comme celle d'un casque Bluetooth",
        [this, passing]
        {
            if (passing->card == nullptr)
                return;
            check(audio_->current().output == engine::PassingCardType::outputName,
                  "au départ : " + describe(audio_->current()));
            passing->card->holdClose(heldMs);
            passing->over250 = StallWatch::counts().over250;
            audio_->resetTiming();
            const auto from = juce::Time::getMillisecondCounterHiRes();
            passing->card->leave();
            passing->leaveMs = juce::Time::getMillisecondCounterHiRes() - from;
            passing->lastBlockMs = passing->card->lastBlockMs();
        },
        [this, run, passing]
        {
            if (passing->card == nullptr)
                return true;
            const auto moved = audio_->current().output.isNotEmpty() &&
                               audio_->current().output != engine::PassingCardType::outputName &&
                               audio_->timing().blocks >= blocksToMeasure;
            // The pattern has no note: a la played on the reopened output, as earlier steps hear the card.
            if (moved && !passing->pressed)
                passing->pressed = router_->noteOn(sim, 1, 69, 100, domain::live::now());
            return moved && levelOf(run->lead.toString()).peakDb > heardDb;
        },
        heldMs + 8000.0);

    add("le fil des messages ne s'est pas arrêté, le son est revenu sur la sortie de Windows, et c'est dit",
        [this, passing, stopMostMs, holeMostMs]
        {
            if (passing->card == nullptr)
                return;
            const auto stops = StallWatch::counts().over250 - passing->over250;
            check(passing->leaveMs <= stopMostMs && stops == 0,
                  "la carte partie en " + fixed(passing->leaveMs, 0) + " ms sur le fil des messages ; " +
                      std::to_string(stops) + " arrêts de plus de 250 ms pendant le changement");
            const auto hole = audio_->cardChangedAtMs() - passing->lastBlockMs;
            check(hole <= holeMostMs,
                  "le trou : " + fixed(hole, 0) +
                      " ms entre le dernier bloc de la carte d'essai et la sortie rouverte");
            const auto now = audio_->current();
            check(clock_.outputNotice().find(now.output.toStdString()) != std::string::npos,
                  "« " + clock_.outputNotice() + " » pour « " + now.output.toStdString() + " »");
        });

    // --- The card back, but refusing to open: a Bluetooth headset's stereo output while it is in
    // hands-free. Each change of Windows' list tried it again, and JUCE closed the output that played first:
    // a cut and « sortie perdue » every time. The sound must stay where it is, said once.
    struct Refusing
    {
        juce::String playing;
        int reopened{0};
        double changedAtMs{0.0};
        double since{0.0};
        int changes{0};
    };
    auto refusing = std::make_shared<Refusing>();
    // Windows' list changed three times, 600 ms apart: each change is looked at on its own.
    constexpr double changeEveryMs = 600.0;
    constexpr int listChanges = 3;
    // The keeper tries a refused output again after this when Windows shows nothing new.
    constexpr double retryMs = engine::AudioOutputKeeper::retryRefusedMs;

    add(
        "la carte revient mais refuse de s'ouvrir (un casque en mains libres), la liste change trois fois : "
        "le son "
        "reste où il est",
        [this, passing, refusing]
        {
            if (passing->card == nullptr)
                return;
            refusing->playing = audio_->current().output;
            refusing->reopened = output_->reopenCount();
            refusing->changedAtMs = audio_->cardChangedAtMs();
            passing->card->refuse(true);
            passing->card->appear();
            refusing->changes = 1;
            refusing->since = juce::Time::getMillisecondCounterHiRes();
        },
        [passing, refusing, changeEveryMs, listChanges]
        {
            if (passing->card == nullptr)
                return true;
            const auto elapsed = juce::Time::getMillisecondCounterHiRes() - refusing->since;
            // Gone and back: two changes more.
            if (refusing->changes < listChanges && elapsed > refusing->changes * changeEveryMs)
            {
                if (refusing->changes % 2 == 1)
                    passing->card->leave();
                else
                    passing->card->appear();
                ++refusing->changes;
            }
            return refusing->changes == listChanges && elapsed > (listChanges + 1) * changeEveryMs;
        },
        (listChanges + 1) * changeEveryMs + 4000.0);

    add("aucune coupure ni réouverture, le refus dit",
        [this, passing, refusing]
        {
            if (passing->card == nullptr)
                return;
            // Once when it appears, once when it is back: never in a loop.
            check(passing->card->refusals() == 2,
                  "la carte d'essai essayée " + std::to_string(passing->card->refusals()) + " fois");
            check(audio_->current().output == refusing->playing &&
                      output_->reopenCount() == refusing->reopened &&
                      audio_->cardChangedAtMs() == refusing->changedAtMs,
                  "la sortie : « " + audio_->current().output.toStdString() + " » (avant « " +
                      refusing->playing.toStdString() + " ») ; " +
                      std::to_string(output_->reopenCount() - refusing->reopened) + " réouvertures");
            check(clock_.outputNotice().find("ne s'ouvre pas") != std::string::npos,
                  "« " + clock_.outputNotice() + " »");
        });

    add(
        "elle s'ouvre de nouveau, Windows ne montrant rien de neuf (le casque repassé en stéréo) : reprise "
        "après l'attente",
        [passing]
        {
            if (passing->card != nullptr)
                passing->card->refuse(false);
        },
        [this, passing] {
            return passing->card == nullptr ||
                   audio_->current().output == engine::PassingCardType::outputName;
        },
        retryMs + 5000.0);

    add(
        "la fermeture retenue finit hors du fil des messages, puis les réglages d'avant",
        [this, passing]
        {
            if (passing->card == nullptr)
                return;
            if (std::exchange(passing->pressed, false))
                static_cast<void>(router_->noteOff(sim, 1, 69, domain::live::now()));
            static_cast<void>(bus_.execute(std::make_unique<domain::TransportStop>()));
            // Applied before it is described: the order of a call's arguments is not fixed.
            const auto applied = audio_->apply(passing->before);
            check(applied, "les réglages d'avant : " + describe(audio_->current()));
            audio_->resetTiming();
        },
        [this, passing]
        {
            return passing->card == nullptr ||
                   (passing->card->closesWaiting() == 0 && audio_->timing().blocks >= blocksToMeasure);
        },
        heldMs + 8000.0);
}

} // namespace daw::app
