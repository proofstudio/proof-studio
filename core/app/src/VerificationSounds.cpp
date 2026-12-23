// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "CopilotBridge.h"
#include "ProcessTree.h"
#include "RunPodCall.h"
#include "SoundService.h"
#include "StallWatch.h"
#include "Verification.h"
#include "daw/domain/commands/AddNote.h"
#include "daw/domain/commands/PatternCommands.h"
#include "daw/domain/commands/SampleCommands.h"
#include "daw/domain/commands/TrackCommands.h"
#include "daw/domain/commands/TransportCommands.h"
#include "daw/domain/kit/Generate.h"
#include "daw/domain/serialization/Json.h"
#include "daw/engine/ContentStore.h"
#include "daw/ui/TitleBarView.h"
#include "daw/ui/model/PatternEditing.h"
#include "daw/ui/panels/CopilotPanel.h"
#include "daw/ui/panels/ReplaceView.h"

#include <juce_audio_formats/juce_audio_formats.h>

#include <cmath>
#include <memory>
#include <numbers>
#include <set>
#include <string>
#include <vector>

// --verify-sons: « Générer » in the card « Remplacer ce son
// », played by the window's hand, on the fake model (the CI's; the real one is proven by
// hand):
//   - the setting off, no row; Fichier > Génération > Générer des sons, the row and the model loading;
//   - four sounds arriving one by one, each said by its measure; « plus court », a word filtered on the seeds
//     the model does not follow; « Encore », another phrase, a sound of no role or like one shown refused;
//   - one tried, written at once in one group by the generator, the channel saying « Kick généré »;
//     « Remplacer », one entry, Ctrl+Z to the byte; reopened on the same words, the same sounds from the
//     cache; « Refuser », the old sound back;
//   - Échap stops the sound in flight; the light display refused with its sentence; the card closed during a
//     sound, the model gone; an 808 says its note, « plus court » left out with its reason;
// - on a rented GPU, the fake endpoint of this machine: four sounds from it, only the phrase,
//     its seconds and the seed sent; a key refused, no card, no network: made here, said; « non »: nothing.
// The project is given back to the byte.

namespace daw::app
{
namespace
{

constexpr double rate = 44100.0;
constexpr double soundsTimeoutMs = 60000.0;

void writeWav(const juce::File& file, const std::vector<float>& samples)
{
    static_cast<void>(file.getParentDirectory().createDirectory());
    static_cast<void>(file.deleteFile());
    juce::AudioBuffer<float> buffer{1, static_cast<int>(samples.size())};
    buffer.copyFrom(0, 0, samples.data(), static_cast<int>(samples.size()));
    std::unique_ptr<juce::OutputStream> stream = std::make_unique<juce::FileOutputStream>(file);
    juce::WavAudioFormat wav;
    auto writer = wav.createWriterFor(
        stream,
        juce::AudioFormatWriterOptions{}.withSampleRate(rate).withNumChannels(1).withBitsPerSample(24));
    if (writer != nullptr)
        static_cast<void>(writer->writeFromAudioSampleBuffer(buffer, 0, buffer.getNumSamples()));
}

// A tone gliding from `from` to `to` Hz in `glide` s, 60 dB down at `length` s.
std::vector<float> tone(double from, double to, double glide, double length, double seconds)
{
    std::vector<float> samples(static_cast<std::size_t>(seconds * rate));
    double phase = 0.0;
    for (std::size_t index = 0; index < samples.size(); ++index)
    {
        const auto t = static_cast<double>(index) / rate;
        const auto hz = t < glide ? from * std::pow(to / from, t / glide) : to;
        phase += 2.0 * std::numbers::pi * hz / rate;
        samples[index] = static_cast<float>(0.8 * std::pow(10.0, -3.0 * t / length) * std::sin(phase));
    }
    return samples;
}

// A stop of the message thread inside Direct2D (the driver presenting or drawing glyphs) against one in
// Proof's own code: only the second is the generation's to answer for; the control without generation says
// how many of the first the machine has anyway.
struct Stops
{
    std::size_t ours{0};
    std::size_t direct2d{0};
};

Stops sorted(const std::vector<std::string>& stops)
{
    Stops counted;
    for (const auto& stop : stops)
        ++(stop.find("Direct2D") != std::string::npos ? counted.direct2d : counted.ours);
    return counted;
}

struct SoundsRun
{
    std::string start;
    std::size_t startDepth{0};
    domain::TrackId kick;
    domain::TrackId bass;
    domain::PatternId pattern;
    std::string before; // with the two channels
    std::size_t depth{0};
    std::set<std::size_t> seen;  // how many sounds the card showed, tick after tick
    std::size_t rendered{0};     // the service's renders after « Encore »
    std::string firstOfAgain;    // what the first sound of « Encore » said
    double waitFrom{0.0};        // a wait timed by the clock, nothing to poll
    Stops control;               // the message thread's stops during the play without generation
    std::int64_t controlLate{0}; // the card's late blocks during the same play
    std::size_t remotely{0};     // the sounds the rented GPU had rendered before a step
    std::size_t jobs{0};         // the jobs the fake endpoint had received before a step
};

// The fake RunPod endpoint (daw_services.sons.faux_point) on 127.0.0.1: started by the check,
// killed with the Python under its launcher (ProcessTree.h) by its own id, whatever ends the check.
struct FakePoint
{
    juce::ChildProcess process;
    processes::Id id{0};
    juce::String root; // http://127.0.0.1:<port>/

    bool start()
    {
        const auto python =
            CopilotBridge::servicesFolder().getChildFile(".venv").getChildFile("Scripts").getChildFile(
                "python.exe");
        const auto before = processes::children();
        if (!process.start(juce::StringArray{python.getFullPathName(), "-m", "daw_services.sons.faux_point"},
                           juce::ChildProcess::wantStdOut))
            return false;
        id = processes::startedBetween(before, processes::children());
        // Its first line is its port. shortcut: blocks until it says it or ends; a thread if it ever hangs.
        juce::String line;
        char byte = 0;
        while (line.length() < 8 && process.readProcessOutput(&byte, 1) == 1 && byte != '\n')
            line += juce::String::charToString(static_cast<juce::juce_wchar>(byte));
        const auto port = line.trim().getIntValue();
        if (port <= 0)
            return false;
        root = "http://127.0.0.1:" + juce::String{port} + "/";
        return true;
    }
    void stop()
    {
        processes::killTree(id);
        id = 0;
        static_cast<void>(process.kill());
    }
    ~FakePoint() { stop(); }

    bool mode(const juce::String& name) const
    {
        return runpod::call("faux", root + "faux/mode", "{\"mode\":\"" + name + "\"}").status == 200;
    }
    // What came: the jobs' inputs, as received, and the cancels.
    [[nodiscard]] juce::var said() const { return runpod::call("faux", root + "faux/compte", {}).json; }
};

} // namespace

void Verification::buildSounds()
{
    using domain::kit::Word;
    auto run = std::make_shared<SoundsRun>();
    const auto written = [this] { return domain::json::write(state_.toValue()); };
    const auto proofPanel = [this] { return dynamic_cast<ui::CopilotPanel*>(panel("copilot")); };
    const auto card = [proofPanel]() -> ui::ReplaceView*
    {
        auto* shown = proofPanel();
        return shown != nullptr ? &shown->replaceView() : nullptr;
    };
    const auto sampleOf = [this](domain::TrackId id) -> const domain::SampleRef*
    {
        const auto* track = state_.findTrack(id);
        return track != nullptr && track->sample.has_value() ? &*track->sample : nullptr;
    };
    const auto pressButton = [this, card](juce::Button* button, const std::string& what)
    {
        if (auto* open = card(); open != nullptr && button != nullptr && open->isParentOf(button))
        {
            open->reveal(*button);
            settle();
        }
        check(button != nullptr && button->isShowing() && button->isEnabled(),
              "« " + what + " » est à l'écran");
        if (button != nullptr)
            handClick(*button, button->getLocalBounds().getCentre());
        settle();
    };
    const auto openDoor = [this, proofPanel, pressButton](domain::TrackId track)
    {
        static_cast<void>(view_.showPage("copilot", true));
        ui::proof::Focus chosen;
        chosen.kind = ui::proof::Focus::Kind::channel;
        chosen.track = track;
        if (const auto* shown = ui::patternEditing::current(state_, selection_); shown != nullptr)
            chosen.pattern = shown->id;
        proof_->setFocus(chosen);
        settle();
        auto* shown = proofPanel();
        pressButton(shown != nullptr ? shown->actionButton(ui::proof::Action::replace) : nullptr,
                    "Remplacer ce son");
    };
    // The batch done: every sound asked has come, or the rules have their four.
    const auto batchDone = [card, run]
    {
        const auto* open = card();
        if (open == nullptr)
            return false;
        run->seen.insert(open->generatedCount());
        return !open->generating();
    };
    const auto ctrlZ = juce::KeyPress{'z', juce::ModifierKeys::ctrlModifier, 0};

    if (sounds_ == nullptr)
    {
        add("le service des sons est là", [this] { check(false, "une SoundService dans ce processus"); });
        return;
    }
    // The fake model's counts are known (fake.py); the real model's are measured, said, not demanded.
    const bool fake = sounds_->fake();
    const auto waitMs = fake ? soundsTimeoutMs : 15.0 * soundsTimeoutMs;
    const auto exactly = [this, fake](bool passed, const std::string& what)
    {
        if (fake)
            check(passed, what);
        else
            note("le vrai modèle : " + what);
    };

    // 390 ms: past the kicks the fake model makes when it does not follow « short » (340 to 380 ms, fake.py),
    // and well past those it makes when it does (170 to 180).
    add("Sons : un canal « Kick » (390 ms) dans un pattern, un canal « 808 » en fa",
        [this, run, written]
        {
            run->start = written();
            run->startDepth = depth();
            static_cast<void>(bus_.execute(std::make_unique<domain::TransportStop>()));
            const auto kickFile = folder_.getChildFile("sons").getChildFile("Kick Proof.wav");
            writeWav(kickFile, tone(160.0, 50.0, 0.03, 0.39, 0.6));
            const auto bassFile = folder_.getChildFile("sons").getChildFile("808 Proof.wav");
            writeWav(bassFile, tone(87.31, 87.31, 0.0, 3.0, 3.2));
            const auto kick = samples_.import(kickFile);
            const auto bass = samples_.import(bassFile);
            check(kick.ok() && bass.ok(), "les deux sons entrent dans le projet");
            if (!kick.ok() || !bass.ok())
                return;
            run->kick = domain::TrackId::generate();
            run->bass = domain::TrackId::generate();
            run->pattern = domain::PatternId::generate();
            std::vector<std::unique_ptr<domain::Command>> commands;
            commands.push_back(
                std::make_unique<domain::AddTrack>(run->kick, "Kick", 0.0, domain::TrackId::generate()));
            commands.push_back(std::make_unique<domain::SetTrackSample>(run->kick, kick.value()));
            commands.push_back(
                std::make_unique<domain::AddTrack>(run->bass, "808", 0.0, domain::TrackId::generate()));
            commands.push_back(std::make_unique<domain::SetTrackSample>(run->bass, bass.value()));
            commands.push_back(std::make_unique<domain::CreatePattern>(run->pattern, "Kick", 4.0));
            const auto row = domain::ClipId::generate();
            domain::Note hit{};
            hit.id = domain::NoteId::generate();
            hit.pitch = 60;
            hit.startBeats = 0.0;
            hit.lengthBeats = 1.0;
            commands.push_back(std::make_unique<domain::AddPatternTrack>(run->pattern, row, run->kick));
            commands.push_back(std::make_unique<domain::AddNote>(row, hit));
            domain::GroupOptions group;
            group.label = "un kick et une 808";
            check(bus_.executeGroup(std::move(commands), group).ok(),
                  "deux canaux sampler, le kick dans le pattern");
            settle();
            run->before = written();
            run->depth = depth();
            // The message thread watched while a sound is made during the play (100 ms), its symbols loaded
            // now, not while it measures.
            stallWatch_ = std::make_unique<StallWatch>(100.0, true);
        });

    add("le réglage éteint : la carte sans « Générer », aucun modèle",
        [this, run, card, openDoor]
        {
            check(!sounds_->enabled(), "Générer des sons est éteint par défaut");
            openDoor(run->kick);
            auto* open = card();
            if (open == nullptr || !open->isOpen())
                return check(false, "la carte est ouverte");
            check(!open->hasGenerateRow() && !open->generateButton().isVisible(),
                  "pas de rangée « Générer »");
            check(sounds_->stage() == ui::SoundHost::Stage::closed && !sounds_->processRunning(),
                  "aucun processus");
        });

    add(
        "Fichier > Génération > Générer des sons : la rangée, le modèle chargé tant que la carte est ouverte",
        [this] { titleBar_.runMenuItem(ui::TitleBarView::soundsItem); },
        [this] { return sounds_->stage() == ui::SoundHost::Stage::ready; },
        waitMs);

    add("…la rangée est là ; « Générer » sans mot : quatre sons, un à un",
        [this, card, pressButton]
        {
            auto* open = card();
            if (open == nullptr || !open->isOpen())
                return check(false, "la carte est ouverte");
            check(sounds_->enabled() && open->hasGenerateRow(), "la rangée « Générer »");
            check(sounds_->processRunning(), "un processus pour la carte");
            note("« " + open->generationLine().toStdString() + " »");
            pressButton(&open->generateButton(), "Générer");
            check(open->generating(), "un son se fait, l'écran libre");
            snapshot("generer-squelette");
        });

    add("…quatre sons arrivés un à un, chacun avec sa mesure", [] {}, batchDone, waitMs);

    add("…quatre gardés sur quatre tirés",
        [this, run, card, written, exactly]
        {
            auto* open = card();
            if (open == nullptr)
                return check(false, "la carte est ouverte");
            exactly(open->generatedCount() == domain::kit::generated::shown,
                    std::to_string(open->generatedCount()) + " sons");
            // One by one: shown as they come, not all at the end; two of the three steps between seen at
            // least (a stop of the message thread can take two arrivals at once).
            const auto between = run->seen.count(1) + run->seen.count(2) + run->seen.count(3);
            check(between >= 2,
                  "arrivés un à un : " + std::to_string(between) + " des trois étapes entre 0 et 4 vues");
            for (std::size_t index = 0; index < open->generatedCount(); ++index)
            {
                note(open->generatedSaid(index));
                check(!open->generatedSaid(index).empty(),
                      "le son " + std::to_string(index + 1) + " dit sa mesure");
            }
            exactly(open->generationLine() == juce::String::fromUTF8("Quatre sons gardés sur 4 tirés."),
                    "« " + open->generationLine().toStdString() + " »");
            if (open->generatedCount() > 0)
                open->reveal(*open->generatedButton(open->generatedCount() - 1));
            snapshot("generer-quatre-sons");
            check(written() == run->before && depth() == run->depth, "rien n'est écrit");
        });

    add("« plus court » : les sons d'avant partent ; « Générer », un mot que le modèle ne suit pas toujours",
        [this, run, card, pressButton]
        {
            auto* open = card();
            if (open == nullptr)
                return check(false, "la carte est ouverte");
            pressButton(&open->wordButton(Word::shorter), std::string{domain::kit::nameOf(Word::shorter)});
            check(open->generatedCount() == 0, "les sons jugés sur d'autres mots sont partis");
            run->seen.clear();
            pressButton(&open->generateButton(), "Générer");
        });

    add(
        "…quatre gardés, les graines qui ne tiennent pas « plus court » jamais montrées",
        [] {},
        batchDone,
        waitMs);

    add("…chacun 15 % plus court au moins, le compte dit",
        [this, card, exactly]
        {
            auto* open = card();
            if (open == nullptr)
                return check(false, "la carte est ouverte");
            exactly(open->generatedCount() == domain::kit::generated::shown,
                    std::to_string(open->generatedCount()) + " sons");
            for (std::size_t index = 0; index < open->generatedCount(); ++index)
            {
                note(open->generatedSaid(index));
                check(open->generatedSaid(index).find("plus court") != std::string::npos,
                      "« plus court » dit");
            }
            // The fake model ignores « short » on seeds 3 and 6, 7 is of no role, and one is heard as a sound
            // already shown (fake.py: eight sounds a phrase, in its own order): eight tried for
            // four.
            exactly(open->generationLine() == juce::String::fromUTF8("Quatre sons gardés sur 8 tirés."),
                    "« " + open->generationLine().toStdString() + " »");
        });

    add(
        "« Encore » : une autre phrase, la graine 7 (aucun rôle) refusée",
        [this, card, pressButton]
        {
            auto* open = card();
            if (open == nullptr)
                return check(false, "la carte est ouverte");
            pressButton(&open->againButton(), "Encore");
        },
        batchDone,
        waitMs);

    add("…sept sons ; huit graines tirées, ce qui ressemble à un son montré refusé et dit",
        [this, run, card, exactly]
        {
            auto* open = card();
            if (open == nullptr)
                return check(false, "la carte est ouverte");
            // « Encore » asks « short, dark » (the phrase varied), past the seeds a batch of it
            // could have shown (9 to 16): 9, 12 and 15 do not follow « short », 14 is of no role, one is
            // heard as one shown.
            exactly(open->generatedCount() == 2 * domain::kit::generated::shown - 1,
                    std::to_string(open->generatedCount()) + " sons");
            exactly(open->generationLine() ==
                        juce::String::fromUTF8(
                            "Il en manque 1 : sur huit graines, 1 ne jouaient pas « kick », 3 ne "
                            "tenaient pas « plus court », 1 ressemblaient à un son déjà montré."),
                    "« " + open->generationLine().toStdString() + " »");
            run->rendered = sounds_->rendered();
            run->firstOfAgain = open->generatedSaid(domain::kit::generated::shown);
        });

    add("un son généré, cliqué : écrit à blanc en un groupe du générateur, « Kick généré »",
        [this, run, card, pressButton, sampleOf]
        {
            auto* open = card();
            if (open == nullptr)
                return check(false, "la carte est ouverte");
            pressButton(open->generatedButton(0), "Kick généré 1");
            samples_.stopAudition();
            check(open->triedGenerated() == std::optional<std::size_t>{0}, "le premier essayé");
            check(depth() == run->depth + 1, "une entrée");
            const auto* now = sampleOf(run->kick);
            check(now != nullptr && now->name == "Kick généré",
                  "le canal dit « " + (now != nullptr ? now->name : "") + " »");
            const auto& entries = history_.entries();
            const auto* last = history_.cursor() > 0 ? &entries[history_.cursor() - 1] : nullptr;
            check(last != nullptr && last->actor == domain::Actor::generator && last->context.has_value(),
                  "marquée générateur, sa provenance par empreinte");
        });

    add("« Remplacer » : une entrée ; Ctrl+Z à l'octet",
        [this, run, card, proofPanel, pressButton, sampleOf, written, ctrlZ]
        {
            auto* shown = proofPanel();
            if (shown == nullptr || card() == nullptr || !card()->isOpen())
                return check(false, "la carte est ouverte");
            pressButton(&shown->keepButton(), "Remplacer");
            check(!card()->isOpen(), "la carte est partie");
            check(depth() == run->depth + 1, "une entrée");
            const auto* now = sampleOf(run->kick);
            check(now != nullptr && now->name == "Kick généré", "gardé");
            check(handKey(ctrlZ), "Ctrl+Z est pris");
            settle();
            check(written() == run->before, "Ctrl+Z : le projet à l'octet");
        });

    add(
        "rouverte sur « plus court » : « Générer » reprend où elle en était, du cache",
        [this, run, card, openDoor, pressButton]
        {
            openDoor(run->kick);
            auto* open = card();
            if (open == nullptr || !open->isOpen())
                return check(false, "la carte est ouverte");
            pressButton(&open->wordButton(Word::shorter), std::string{domain::kit::nameOf(Word::shorter)});
        },
        [this] { return sounds_->stage() == ui::SoundHost::Stage::ready; },
        waitMs);

    add(
        "…les quatre sons d'« Encore », sans un rendu",
        [this, card, pressButton]
        {
            if (auto* open = card(); open != nullptr)
                pressButton(&open->generateButton(), "Générer");
        },
        batchDone,
        waitMs);

    add("…« Refuser » rend l'ancien son",
        [this, run, card, proofPanel, pressButton, written]
        {
            auto* open = card();
            auto* shown = proofPanel();
            if (open == nullptr || shown == nullptr)
                return check(false, "la carte est ouverte");
            check(sounds_->rendered() == run->rendered, "aucun rendu : du cache");
            check(open->generatedSaid(0) == run->firstOfAgain,
                  "le même premier son : « " + open->generatedSaid(0) + " »");
            pressButton(open->generatedButton(1), "Kick généré 2");
            samples_.stopAudition();
            check(depth() == run->depth + 1, "essayé, une entrée");
            pressButton(&shown->refuseButton(), "Refuser");
            check(written() == run->before && depth() == run->depth, "« Refuser » : rien n'est écrit");
        });

    add("Échap pendant un son : il s'arrête, la carte reste",
        [this, run, card, openDoor, pressButton]
        {
            openDoor(run->kick);
            auto* open = card();
            if (open == nullptr || !open->isOpen())
                return check(false, "la carte est ouverte");
            pressButton(&open->wordButton(Word::darker), std::string{domain::kit::nameOf(Word::darker)});
            pressButton(&open->generateButton(), "Générer");
            check(open->generating(), "un son se fait");
            check(handKey(juce::KeyPress{juce::KeyPress::escapeKey}), "Échap est pris");
            check(!open->generating() && open->isOpen(), "arrêté, la carte ouverte");
            run->rendered = sounds_->rendered();
            run->waitFrom = juce::Time::getMillisecondCounterHiRes();
        });

    add(
        "…aucun son n'arrive après (1,5 s, plus que trois rendus du faux modèle)",
        [] {},
        [run] { return juce::Time::getMillisecondCounterHiRes() - run->waitFrom > 1500.0; },
        5000.0);

    add("…rien ne s'est montré",
        [this, card]
        {
            auto* open = card();
            check(open != nullptr && open->generatedCount() == 0, "aucun son montré");
            check(open != nullptr && open->generationLine().startsWith(juce::String::fromUTF8("Arrêté")),
                  "« " + (open != nullptr ? open->generationLine().toStdString() : std::string{}) + " »");
        });

    add("l'affichage léger : refusé, avec sa phrase",
        [this, card]
        {
            titleBar_.runMenuItem(ui::TitleBarView::lightDisplayItem);
            settle();
            auto* open = card();
            if (open == nullptr || !open->isOpen())
                return check(false, "la carte est ouverte");
            const auto line = open->generationLine().toStdString();
            check(line.rfind("En affichage léger, Proof ne génère pas de sons", 0) == 0, "« " + line + " »");
            if (open->generateButton().isShowing())
                handClick(open->generateButton(), open->generateButton().getLocalBounds().getCentre());
            settle();
            check(!open->generating() && open->generatedCount() == 0, "« Générer » ne fait rien");
            titleBar_.runMenuItem(ui::TitleBarView::fluidDisplayItem);
            settle();
            check(open->generationLine().startsWith(juce::String::fromUTF8("Arrêté")),
                  "fluide : « " + open->generationLine().toStdString() + " »");
        });

    add(
        "la carte fermée pendant un son : le son arrêté, le modèle gardé 5 min, rien n'arrive",
        [this, run, card, proofPanel, pressButton]
        {
            auto* open = card();
            auto* shown = proofPanel();
            if (open == nullptr || shown == nullptr || !open->isOpen())
                return check(false, "la carte est ouverte");
            pressButton(&open->wordButton(Word::darker), std::string{domain::kit::nameOf(Word::darker)});
            pressButton(&open->wordButton(Word::brighter), std::string{domain::kit::nameOf(Word::brighter)});
            pressButton(&open->generateButton(), "Générer");
            check(open->generating(), "un son se fait");
            pressButton(&shown->refuseButton(), "Refuser");
            check(!open->isOpen(), "la carte est partie");
            check(sounds_->stage() == ui::SoundHost::Stage::ready && sounds_->processRunning(),
                  "le modèle reste chargé, pour la carte suivante");
            run->rendered = sounds_->rendered();
        },
        [] { return true; },
        5000.0);

    add("…rien n'est écrit, aucun rendu après",
        [this, run, written]
        {
            check(written() == run->before && depth() == run->depth, "rien n'est écrit");
            check(sounds_->rendered() == run->rendered, "aucun rendu après la fermeture");
        });

    add(
        "une 808 : sa note dite ; « plus court » laissé, avec sa raison",
        [this, run, card, openDoor, pressButton]
        {
            openDoor(run->bass);
            auto* open = card();
            if (open == nullptr || !open->isOpen())
                return check(false, "la carte est ouverte");
            const auto line = open->generationLine().toStdString();
            check(line.find("808 en fa") != std::string::npos, "« " + line + " »");
            pressButton(&open->wordButton(Word::shorter), std::string{domain::kit::nameOf(Word::shorter)});
            const auto refused = open->generationRefused().toStdString();
            check(refused == "Sans « plus court » : sur une 808, la longueur se règle à la page du sample",
                  "« " + refused + " »");
        },
        [this] { return sounds_->stage() == ui::SoundHost::Stage::ready; },
        waitMs);

    add(
        "…« Générer » : des 808 en fa",
        [this, card, pressButton]
        {
            if (auto* open = card(); open != nullptr)
                pressButton(&open->generateButton(), "Générer");
        },
        batchDone,
        waitMs);

    add("…chacune dit « en fa » ; « Refuser »",
        [this, run, card, proofPanel, pressButton, written, exactly]
        {
            auto* open = card();
            auto* shown = proofPanel();
            if (open == nullptr || shown == nullptr)
                return check(false, "la carte est ouverte");
            exactly(open->generatedCount() == domain::kit::generated::shown,
                    std::to_string(open->generatedCount()) + " sons");
            for (std::size_t index = 0; index < open->generatedCount(); ++index)
            {
                note(open->generatedSaid(index));
                check(open->generatedSaid(index).rfind("en fa", 0) == 0, "en fa");
            }
            if (open->generatedCount() > 0)
                open->reveal(*open->generatedButton(open->generatedCount() - 1));
            snapshot("generer-808");
            pressButton(&shown->refuseButton(), "Refuser");
            check(written() == run->before && depth() == run->depth, "rien n'est écrit");
        });

    // Never measured before (the question): the model renders beside the engine, under the normal
    // priority, while the pattern plays; on the real model no block may come late. « plus long », the word
    // the model follows least: on the fake model half the seeds, and the seventh of no role, so the card says
    // what is missing and why.
    add(
        "la lecture témoin : le pattern joue 8 s, la carte ouverte, sans générer",
        [this, run, card, openDoor]
        {
            openDoor(run->kick);
            if (card() == nullptr || !card()->isOpen())
                return check(false, "la carte est ouverte");
            static_cast<void>(bus_.execute(
                std::make_unique<domain::TransportSetMode>(domain::PlayMode::pattern, run->pattern)));
            static_cast<void>(bus_.execute(std::make_unique<domain::TransportPlay>()));
            if (audio_ != nullptr)
                audio_->resetTiming();
            if (stallWatch_ == nullptr)
                stallWatch_ = std::make_unique<StallWatch>(100.0, true);
            static_cast<void>(stallWatch_->take());
            stallWatch_->arm(true);
            run->waitFrom = juce::Time::getMillisecondCounterHiRes();
        },
        [run] { return juce::Time::getMillisecondCounterHiRes() - run->waitFrom > 8000.0; },
        20000.0);

    add("…les arrêts du fil des messages sans générer, dits",
        [this, run]
        {
            stallWatch_->arm(false);
            const auto stops = stallWatch_->take();
            for (const auto& stop : stops)
                note(stop);
            run->control = sorted(stops);
            note(std::to_string(run->control.ours) + " arrêts hors de Direct2D, " +
                 std::to_string(run->control.direct2d) + " dans Direct2D");
            if (audio_ != nullptr)
            {
                const auto timing = audio_->timing();
                run->controlLate = timing.late;
                note(std::to_string(timing.late) + " blocs de la carte en retard sur " +
                     std::to_string(timing.blocks));
            }
            static_cast<void>(bus_.execute(std::make_unique<domain::TransportStop>()));
        });

    add(
        "pendant la lecture : « plus long », les décrochages du son comptés",
        [this, run, card, pressButton]
        {
            auto* open = card(); // the control's, its model loaded
            if (open == nullptr || !open->isOpen())
                return check(false, "la carte est ouverte");
            pressButton(&open->wordButton(Word::longer), std::string{domain::kit::nameOf(Word::longer)});
            static_cast<void>(bus_.execute(
                std::make_unique<domain::TransportSetMode>(domain::PlayMode::pattern, run->pattern)));
            static_cast<void>(bus_.execute(std::make_unique<domain::TransportPlay>()));
            if (audio_ != nullptr)
                audio_->resetTiming();
            if (stallWatch_ == nullptr)
                stallWatch_ = std::make_unique<StallWatch>(100.0, true);
            static_cast<void>(stallWatch_->take());
            stallWatch_->arm(true);
            run->waitFrom = juce::Time::getMillisecondCounterHiRes();
            pressButton(&open->generateButton(), "Générer");
        },
        batchDone,
        waitMs);

    add("…la lecture a tenu ; le temps de chaque son ; ce qui manque, dit",
        [this, run, card, proofPanel, pressButton, written]
        {
            auto* open = card();
            auto* shown = proofPanel();
            if (open == nullptr || shown == nullptr)
                return check(false, "la carte est ouverte");
            check(state_.transport().playing, "la lecture continue");
            stallWatch_->arm(false);
            const auto stops = stallWatch_->take();
            for (const auto& stop : stops)
                note(stop);
            const auto counted = sorted(stops);
            check(counted.ours == 0,
                  "le fil des messages jamais arrêté 100 ms hors de Direct2D : " +
                      std::to_string(counted.ours) + " arrêts ; " + std::to_string(counted.direct2d) +
                      " dans Direct2D, " + std::to_string(run->control.direct2d) +
                      " pendant la lecture témoin sans générer");
            if (audio_ != nullptr)
            {
                const auto timing = audio_->timing();
                const auto said = std::to_string(timing.late) + " décrochages sur " +
                                  std::to_string(timing.blocks) + " blocs, le pire " +
                                  std::to_string(static_cast<int>(timing.worstSeconds * 1000.0)) +
                                  " ms entre deux ; " + std::to_string(run->controlLate) +
                                  " pendant la lecture témoin sans générer";
                check(timing.blocks > 0, "la carte joue");
                // The fake model costs the machine nothing: its late blocks are the card's own, which come by
                // episodes after a build (seen once, cause not found), so a CI pass would fall by
                // chance. The real model is what can make the card late: there, none.
                if (sounds_->fake())
                    note(said);
                else
                    check(timing.late == 0, said);
            }
            note("en " +
                 std::to_string(
                     static_cast<int>((juce::Time::getMillisecondCounterHiRes() - run->waitFrom) / 1000.0)) +
                 " s pour la série");
            for (std::size_t index = 0; index < open->generatedCount(); ++index)
                if (const auto* sound = open->generatedSound(index); sound != nullptr)
                    note("graine " + std::to_string(sound->seed) + " : " +
                         std::to_string(static_cast<int>(sound->renderSeconds * 10.0) / 10.0).substr(0, 4) +
                         " s, " + open->generatedSaid(index));
            const auto line = open->generationLine().toStdString();
            note("« " + line + " »");
            if (sounds_->fake())
                check(line ==
                          "Il en manque 1 : sur huit graines, 1 ne jouaient pas « kick », 2 ne tenaient pas "
                          "« plus long », 2 ressemblaient à un son déjà montré.",
                      "ce qui manque, et pourquoi");
            static_cast<void>(bus_.execute(std::make_unique<domain::TransportStop>()));
            pressButton(&shown->refuseButton(), "Refuser");
            check(written() == run->before, "rien n'est écrit");
        });

    // The rented GPU, on the fake endpoint of this machine: the card
    // wakes it, four sounds come from it and nothing is rendered here; only the phrase, its seconds and the
    // seed leave; a key refused, no card, no network: the sounds are made here and the card says why; the box
    // answered « non »: nothing leaves.
    auto point = std::make_shared<FakePoint>();
    const auto inputs = [point]
    {
        const auto said = point->said().getProperty("inputs", {});
        return said.isArray() ? *said.getArray() : juce::Array<juce::var>{};
    };
    const auto openOn = [this, run, openDoor](bool remote)
    {
        sounds_->chooseRemote(remote); // what the first-send box writes; the kept model let go
        openDoor(run->kick);
    };
    const auto fellBackReady = [this]
    { return !sounds_->fellBack().empty() && sounds_->stage() == ui::SoundHost::Stage::ready; };
    const auto refuse = [this, run, proofPanel, pressButton, written]
    {
        if (auto* shown = proofPanel(); shown != nullptr)
            pressButton(&shown->refuseButton(), "Refuser");
        check(written() == run->before && depth() == run->depth, "rien n'est écrit");
    };

    const auto modalBox = []
    { return dynamic_cast<juce::AlertWindow*>(juce::Component::getCurrentlyModalComponent()); };
    add(
        "sur un ordinateur loué (un faux point d'accès) : « Générer », la boîte du premier envoi",
        [this, run, point, card, openDoor, pressButton]
        {
            if (!point->start())
                return check(false, "le faux point d'accès est lancé");
            sounds_->checkWith(point->root + "v2/");
            check(sounds_->remoteOffered() && !sounds_->remoteChosen().has_value(),
                  "l'ordinateur loué offert, pas encore choisi");
            run->remotely = sounds_->renderedRemotely();
            openDoor(run->kick);
            auto* open = card();
            if (open == nullptr || !open->isOpen())
                return check(false, "la carte est ouverte");
            pressButton(&open->generateButton(), "Générer");
        },
        [modalBox] { return modalBox() != nullptr; },
        3000.0);

    add(
        "…elle dit ce qui part ; rien n'est parti avant le oui ; « Envoyer »",
        [this, inputs, card, modalBox]
        {
            auto* box = modalBox();
            auto* send = box != nullptr ? box->getButton(juce::String::fromUTF8("Envoyer")) : nullptr;
            if (send == nullptr || card() == nullptr)
                return check(false, "la boîte et son bouton « Envoyer »");
            const auto said = card()->remoteBoxSaid().toStdString();
            note("« " + said + " »");
            check(said.find("la phrase (« kick") != std::string::npos &&
                      said.find("la durée et la graine. Jamais un son, jamais ton projet.") !=
                          std::string::npos,
                  "la phrase, la durée, la graine ; jamais un son ni le projet");
            check(inputs().isEmpty(), "aucun job avant le oui, le réveil compris");
            snapshot("boite-premier-envoi");
            handClick(*send, send->getLocalBounds().getCentre());
        },
        [this, card, batchDone]
        {
            const auto* open = card();
            return sounds_->remoteNow() && open != nullptr && open->generatedCount() > 0 && batchDone();
        },
        waitMs);

    add("…quatre sons venus de l'ordinateur loué, aucun processus ici ; seuls la phrase, ses secondes et la "
        "graine sont partis",
        [this, run, card, inputs, exactly, refuse]
        {
            auto* open = card();
            if (open == nullptr)
                return check(false, "la carte est ouverte");
            exactly(open->generatedCount() == domain::kit::generated::shown,
                    std::to_string(open->generatedCount()) + " sons");
            const auto remotely = sounds_->renderedRemotely() - run->remotely;
            check(remotely >= open->generatedCount(),
                  std::to_string(remotely) + " sons rendus par l'ordinateur loué");
            check(!sounds_->processRunning(), "aucun modèle sur cette machine");
            const auto came = inputs();
            check(!came.isEmpty() && came[0].getProperty("sons", {}).isArray() &&
                      came[0].getProperty("sons", {}).getArray()->isEmpty(),
                  "le réveil : un job vide");
            std::size_t sent = 0;
            auto only = true;
            for (const auto& job : came)
            {
                const auto* object = job.getDynamicObject();
                const auto* sounds = job.getProperty("sons", {}).getArray();
                only = only && object != nullptr && object->getProperties().size() == 1 &&
                       sounds != nullptr && sounds->size() <= 4;
                for (const auto& sound : sounds != nullptr ? *sounds : juce::Array<juce::var>{})
                {
                    const auto* fields = sound.getDynamicObject();
                    only = only && fields != nullptr && fields->getProperties().size() == 3 &&
                           sound.hasProperty("phrase") && sound.hasProperty("secondes") &&
                           sound.hasProperty("graine");
                    ++sent;
                }
            }
            check(only,
                  "chaque job : « sons », quatre au plus, chacun phrase, secondes, graine, rien d'autre");
            check(sent == remotely,
                  std::to_string(sent) + " sons demandés, " + std::to_string(remotely) + " rendus, en " +
                      std::to_string(came.size()) + " jobs");
            check(sounds_->remoteUsed() == came.size() - 1,
                  "compté sur la machine, le réveil à part : " + std::to_string(sounds_->remoteUsed()));
            // Nothing runs here: the light display does not refuse the rented GPU.
            titleBar_.runMenuItem(ui::TitleBarView::lightDisplayItem);
            settle();
            check(sounds_->refusal().empty(), "en affichage léger, « Générer » reste");
            titleBar_.runMenuItem(ui::TitleBarView::fluidDisplayItem);
            settle();
            // The provenance a sound tried would carry: the rented GPU's card, never this machine's.
            std::string machine;
            if (const auto* sound = open->generatedCount() > 0 ? open->generatedSound(0) : nullptr;
                sound != nullptr && store_ != nullptr)
                if (const auto made = sounds_->provenance(*sound); made.has_value())
                    if (const auto read = store_->get(*made); read)
                        machine = read.value().toString().toStdString();
            check(machine.find("ordinateur loué, faux") != std::string::npos,
                  "la provenance dit l'ordinateur loué : " + machine.substr(0, 300));
            snapshot("ordinateur-loue");
            run->remotely = sounds_->renderedRemotely();
            refuse();
        });

    add(
        "la clé refusée : la carte se fait sur cette machine",
        [point, openOn]
        {
            static_cast<void>(point->mode("cle"));
            openOn(true);
        },
        fellBackReady,
        waitMs);

    add(
        "…elle le dit ; « Générer » : les sons se font ici",
        [this, card, pressButton]
        {
            check(sounds_->fellBack() == "RunPod refuse la clé", "« " + sounds_->fellBack() + " »");
            check(!sounds_->remoteNow() && sounds_->processRunning(), "le modèle de cette machine");
            note("« " + sounds_->status() + " »");
            if (auto* open = card(); open != nullptr)
                pressButton(&open->generateButton(), "Générer");
        },
        batchDone,
        waitMs);

    add("…quatre sons, aucun de l'ordinateur loué",
        [this, run, card, exactly, refuse]
        {
            auto* open = card();
            exactly(open != nullptr && open->generatedCount() == domain::kit::generated::shown,
                    "quatre sons");
            check(sounds_->renderedRemotely() == run->remotely, "aucun son de l'ordinateur loué");
            refuse();
        });

    add(
        "aucune carte libre : 30 s dans la file, puis cette machine",
        [point, openOn]
        {
            static_cast<void>(point->mode("sans-carte"));
            openOn(true);
        },
        fellBackReady,
        waitMs + 40000.0);

    add("…elle le dit ; le job est annulé",
        [this, point, refuse]
        {
            check(sounds_->fellBack() == "Aucune carte libre chez RunPod", "« " + sounds_->fellBack() + " »");
            const auto cancels = point->said().getProperty("cancels", {});
            check(cancels.isArray() && !cancels.getArray()->isEmpty(),
                  "le job laissé dans la file est annulé");
            refuse();
        });

    add(
        "200 générations ce mois-ci : la carte sur cette machine, sans appel",
        [this, run, point, inputs, openOn]
        {
            static_cast<void>(point->mode("ok"));
            run->jobs = static_cast<std::size_t>(inputs().size());
            sounds_->checkUsed(200);
            openOn(true);
        },
        fellBackReady,
        waitMs);

    add("…elle le dit ; aucun job",
        [this, run, inputs, refuse]
        {
            check(sounds_->fellBack() == "200 générations sur l'ordinateur loué ce mois-ci, la limite",
                  "« " + sounds_->fellBack() + " »");
            check(static_cast<std::size_t>(inputs().size()) == run->jobs, "aucun job reçu, pas de réveil");
            refuse();
            sounds_->checkUsed(0);
        });

    add(
        "la boîte dite non : la carte sur cette machine",
        [run, point, inputs, openOn]
        {
            static_cast<void>(point->mode("ok"));
            run->jobs = static_cast<std::size_t>(inputs().size());
            openOn(false);
        },
        [this] { return sounds_->stage() == ui::SoundHost::Stage::ready; },
        waitMs);

    add(
        "…« Générer »",
        [card, pressButton]
        {
            if (auto* open = card(); open != nullptr)
                pressButton(&open->generateButton(), "Générer");
        },
        batchDone,
        waitMs);

    add("…rien n'est parti",
        [this, run, inputs, refuse]
        {
            check(static_cast<std::size_t>(inputs().size()) == run->jobs, "aucun job reçu");
            check(!sounds_->remoteNow() && sounds_->fellBack().empty(), "jamais sur l'ordinateur loué");
            refuse();
        });

    add(
        "pas de réseau (le point d'accès fermé) : cette machine",
        [point, openOn]
        {
            point->stop();
            openOn(true);
        },
        fellBackReady,
        waitMs);

    add("…elle le dit ; l'ordinateur loué n'est plus offert après la vérification",
        [this, refuse]
        {
            check(sounds_->fellBack() == "Pas de réseau", "« " + sounds_->fellBack() + " »");
            refuse();
            sounds_->chooseRemote(false);
            sounds_->checkWith({});
            check(!sounds_->remoteOffered(), "sans clé ni point d'accès, rien n'est offert");
        });

    add("Générer des sons éteint : rien ne reste",
        [this, run, written]
        {
            titleBar_.runMenuItem(ui::TitleBarView::soundsItem);
            settle();
            check(!sounds_->enabled() && !sounds_->processRunning(), "éteint, aucun processus");
            static_cast<void>(bus_.undo());
            settle();
            check(written() == run->start && depth() == run->startDepth, "le projet de départ, à l'octet");
        });
}

} // namespace daw::app
