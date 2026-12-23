// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "Verification.h"
#include "daw/domain/commands/LaneCommands.h"
#include "daw/domain/commands/PatternCommands.h"
#include "daw/domain/commands/SampleCommands.h"
#include "daw/domain/commands/TrackCommands.h"
#include "daw/ui/Icons.h"
#include "daw/ui/Tokens.h"
#include "daw/ui/panels/CanvasPanel.h"

#include <algorithm>
#include <cmath>
#include <memory>
#include <string>
#include <vector>

namespace daw::app
{

// The tools of FL in the canvas, played by the hand through
// the window: the keys and the buttons, the pencil that lays the pattern of the
// selector and slides it, the brush, a block's two edges, the cut, the
// selection, a cut block copied, and PAT that leaves the canvas as it is. They
// work on a line and a one-bar pattern of their own, made when they start; the
// gesture step after them undoes everything to the byte.
void Verification::addToolSteps()
{
    const auto canvas = [this] { return dynamic_cast<ui::CanvasPanel*>(panel("canvas")); };
    struct Target
    {
        domain::LaneId lane{};
        domain::PatternId pattern{};
        domain::PatternId other{};
    };
    auto target = std::make_shared<Target>();
    const auto onLine = [this, target]
    {
        const auto lane = target->lane;
        std::vector<const domain::Placement*> found;
        for (const auto& placement : state_.arrangement())
        {
            if (placement.laneId == lane)
                found.push_back(&placement);
        }
        return found;
    };
    const auto at = [onLine](double beats) -> const domain::Placement*
    {
        for (const auto* placement : onLine())
        {
            if (std::abs(placement->startBeats - beats) < 1e-6)
                return placement;
        }
        return nullptr;
    };
    const auto mainLine = [this, target]
    {
        const auto index = state_.laneIndex(target->lane);
        return index ? static_cast<int>(index.value()) : 0;
    };
    const auto lastLaid = [this]
    {
        if (state_.arrangement().empty())
            return std::string{"aucun bloc"};
        const auto& last = state_.arrangement().back();
        const auto* laidPattern = state_.findPattern(last.patternId);
        const auto index = state_.laneIndex(last.laneId);
        return "dernier bloc : « " + (laidPattern != nullptr ? laidPattern->name : std::string{"?"}) +
               " », ligne " + std::to_string(index ? static_cast<int>(index.value()) : -1) + ", temps " +
               std::to_string(last.startBeats);
    };
    // Both ends of a gesture in sight before either is aimed at, as a hand
    // scrolls first: a long song may leave them off the screen.
    const auto sight = [this](int line, double from, double to)
    {
        static_cast<void>(playlistBeat(line, to));
        static_cast<void>(playlistBeat(line, from));
    };
    const auto letter = [](char code) { return juce::KeyPress{static_cast<int>(code)}; };
    const auto ctrl = [](int code) { return juce::KeyPress{code, juce::ModifierKeys::ctrlModifier, 0}; };

    add("Outils : P, B, C, E au clavier, et les boutons en haut de la toile",
        [this, canvas, letter, target]
        {
            auto* view = canvas();
            if (view == nullptr || state_.tracks().empty())
                return;

            // A line of their own on top, and a pattern of one bar on the
            // first track, chosen in the selector.
            target->lane = domain::LaneId::generate();
            target->pattern = domain::PatternId::generate();
            target->other = domain::PatternId::generate();
            std::vector<std::unique_ptr<domain::Command>> commands;
            commands.push_back(
                std::make_unique<domain::CreatePattern>(target->pattern, "Outils", 4.0, false));
            commands.push_back(std::make_unique<domain::AddPatternTrack>(
                target->pattern, domain::ClipId::generate(), state_.tracks().front().id));
            commands.push_back(std::make_unique<domain::CreateLane>(target->lane, "Outils", 0));
            domain::GroupOptions group{};
            group.label = "outils : une ligne et un pattern";
            check(bus_.executeGroup(std::move(commands), group).ok(), "la ligne et le pattern « Outils »");
            selection_.selectPattern(target->pattern);
            static_cast<void>(handKey(juce::KeyPress{juce::KeyPress::escapeKey}));
            view->showWholeSong();
            settle();
            const auto edge = view->timelineArea().getCentre().withX(view->timelineArea().getX() + 1);
            for (int notch = 0; notch < 200 && view->beatWidth() < 8.0 && !view->notesGrabbable(); ++notch)
                wheel(*view, edge, 0.1f, false, true);
            check(!view->notesGrabbable(), "la toile à l'échelle des blocs");

            // A click on the pencil's button: the focus is the canvas's, as
            // after any click on it.
            const auto button = view->toolArea(0).getCentre();
            check(underHand(*view, button) == view, "le bouton du crayon est sous la main");
            handClick(*view, button);
            settle();
            check(handKey(letter('c')) && view->tool() == ui::CanvasPanel::Tool::slice, "C prend Couper");
            check(handKey(letter('b')) && view->tool() == ui::CanvasPanel::Tool::paint, "B prend Pinceau");
            check(handKey(letter('e')) && view->tool() == ui::CanvasPanel::Tool::select, "E prend Sélection");
            handClick(*view, button);
            settle();
            check(view->tool() == ui::CanvasPanel::Tool::draw, "un clic sur « Crayon » le prend");
        });

    add("Crayon : un clic sur la ligne d'un autre pattern pose le pattern du sélecteur, comme FL",
        [this, canvas, target, lastLaid]
        {
            auto* view = canvas();
            if (view == nullptr)
                return;
            // A second pattern with a line of its own, the selector on "Outils".
            check(
                bus_.execute(std::make_unique<domain::CreatePattern>(target->other, "Autre", 4.0, true)).ok(),
                "un pattern « Autre », sa ligne");
            selection_.selectPattern(target->pattern);
            settle();
            const auto index = state_.laneIndex(domain::ProjectState::laneOfPattern(target->other));
            if (!index)
                return;
            const auto line = static_cast<int>(index.value());
            const auto point = playlistBeat(line, 40.5);
            check(view->timelineArea().contains(point), "la ligne « Autre » est à l'écran");
            handClick(*view, point);
            settle();
            const auto laid = std::find_if(
                state_.arrangement().begin(),
                state_.arrangement().end(),
                [target](const domain::Placement& placement)
                { return placement.laneId == domain::ProjectState::laneOfPattern(target->other); });
            check(laid != state_.arrangement().end() && laid->patternId == target->pattern,
                  "le bloc posé est « Outils », le pattern du sélecteur (" + lastLaid() + ")");
        });

    add("Crayon tenu : le bloc posé suit la main",
        [this, canvas, onLine, at, mainLine, lastLaid, sight]
        {
            auto* view = canvas();
            if (view == nullptr)
                return;
            const auto before = onLine().size();
            const auto depthBefore = depth();
            sight(mainLine(), 47.5, 57.5);
            handDrag(*view, view->pointFor(mainLine(), 48.5), view->pointFor(mainLine(), 56.5));
            settle();
            check(onLine().size() == before + 1,
                  "un seul bloc posé, pas " + std::to_string(onLine().size() - before) + " (" + lastLaid() +
                      ")");
            check(at(56.0) != nullptr, "il est à la mesure 15, où la main l'a lâché");
            check(depth() == depthBefore + 1, "une entrée d'historique");
        });

    add("Pinceau : glisser sur une ligne pose le pattern bout à bout",
        [this, canvas, onLine, at, letter, mainLine, sight]
        {
            auto* view = canvas();
            if (view == nullptr)
                return;
            static_cast<void>(handKey(letter('b')));
            const auto before = onLine().size();
            sight(mainLine(), 63.5, 76.0);
            handDrag(*view, view->pointFor(mainLine(), 64.5), view->pointFor(mainLine(), 75.0));
            settle();
            check(onLine().size() == before + 3,
                  "trois blocs, pas " + std::to_string(onLine().size() - before));
            check(at(64.0) != nullptr && at(68.0) != nullptr && at(72.0) != nullptr,
                  "aux mesures 17, 18 et 19");
        });

    // Blocks picked by Ctrl + click follow the right edge
    // of one of them, by as much; none shrinks under a bar.
    add("Bord droit de deux blocs choisis par Ctrl + clic : tous deux allongés d'autant, en une entrée ; "
        "jamais sous une mesure",
        [this, canvas, at, onLine, mainLine, sight]
        {
            auto* view = canvas();
            if (view == nullptr || at(64.0) == nullptr || at(72.0) == nullptr)
                return;
            const auto played = [this, at](double beats)
            { return at(beats) != nullptr ? state_.playedLength(*at(beats)) : 0.0; };
            const auto bar = played(64.0);
            const auto depthBefore = depth();
            // Ctrl + click on each block of the line whose choice is not the
            // one wanted: the brush left the blocks it laid chosen.
            const auto choose = [this, view, onLine, mainLine](std::vector<double> wanted)
            {
                std::vector<double> clicks;
                for (const auto* placement : onLine())
                {
                    const ui::CanvasPanel::Item item{false, placement->id.toString()};
                    const auto& chosen = view->selected();
                    const auto in = std::find(chosen.begin(), chosen.end(), item) != chosen.end();
                    const auto want =
                        std::find(wanted.begin(), wanted.end(), placement->startBeats) != wanted.end();
                    if (in != want)
                        clicks.push_back(placement->startBeats + 1.5);
                }
                // Ctrl does not come through the window's peer (Windows reads
                // it from the keyboard): the click is given to the canvas, as
                // the Alt steps are.
                for (const auto beats : clicks)
                    click(*view, view->pointFor(mainLine(), beats), false, false, true);
                settle();
            };
            sight(mainLine(), 63.0, 79.0);
            choose({64.0, 72.0});
            check(view->selected().size() == 2,
                  "deux blocs choisis, pas " + std::to_string(view->selected().size()));
            const auto edge = view->pointFor(mainLine(), 72.0 + bar) - juce::Point<int>{2, 0};
            handDrag(*view, edge, view->pointFor(mainLine(), 72.0 + bar - 2.0));
            settle();
            check(depth() == depthBefore && played(64.0) == bar && played(72.0) == bar,
                  "deux temps de moins les mettraient sous une mesure : ils restent comme avant");
            handDrag(*view, edge, view->pointFor(mainLine(), 72.0 + bar + 2.0));
            settle();
            check(played(64.0) == bar + 2.0 && played(72.0) == bar + 2.0,
                  "deux temps de plus chacun : " + std::to_string(played(64.0)) + " et " +
                      std::to_string(played(72.0)));
            check(depth() == depthBefore + 1, "une entrée d'historique");
            check(view->selected().size() == 2, "la sélection reste");
            check(bus_.undo().ok(), "Ctrl+Z");
            settle();
            check(played(64.0) == bar && played(72.0) == bar, "Ctrl+Z : les deux comme avant");
            // Let go of them for the steps after: Ctrl + click takes each out.
            choose({});
            check(view->selected().empty(), "plus aucun bloc choisi");
        });

    add("Bord droit tiré : le bloc raccourci à deux temps, en une entrée d'historique",
        [this, canvas, at, mainLine, sight]
        {
            auto* view = canvas();
            if (view == nullptr)
                return;
            const auto depthBefore = depth();
            sight(mainLine(), 65.0, 69.0);
            // (E): the edge says it is pulled across, with Proof's own cursor.
            handMove(*view, view->pointFor(mainLine(), 68.0) - juce::Point<int>{2, 0});
            settle();
            check(view->getMouseCursor() ==
                      ui::iconCursor(ui::Tokens::builtIn(), ui::Icon::resizeAcross, {8.0f, 8.0f}),
                  "au survol du bord, le curseur gauche-droite de Proof");
            handDrag(*view,
                     view->pointFor(mainLine(), 68.0) - juce::Point<int>{2, 0},
                     view->pointFor(mainLine(), 66.0));
            settle();
            const auto* block = at(64.0);
            check(block != nullptr && state_.playedLength(*block) == 2.0,
                  "il joue deux temps : " +
                      std::to_string(block != nullptr ? state_.playedLength(*block) : 0.0));
            check(depth() == depthBefore + 1, "une entrée d'historique");
        });

    // (schema 10): a block drawn
    // past its pattern plays it once, then silence; « Répéter le pattern dans
    // le bloc » (Alt + clic droit) makes it play again on each turn.
    add("Bord droit tiré au-delà du pattern : le bloc s'allonge, son pattern une fois, en une entrée",
        [this, canvas, at, mainLine, sight]
        {
            auto* view = canvas();
            const auto* block = at(72.0);
            const auto* pattern = block != nullptr ? state_.findPattern(block->patternId) : nullptr;
            if (view == nullptr || pattern == nullptr)
                return;
            const auto length = pattern->lengthBeats;
            const auto depthBefore = depth();
            sight(mainLine(), 71.0, 72.0 + 2.0 * length + 1.0);
            handDrag(*view,
                     view->pointFor(mainLine(), 72.0 + length) - juce::Point<int>{2, 0},
                     view->pointFor(mainLine(), 72.0 + 2.0 * length));
            settle();
            block = at(72.0);
            check(block != nullptr && std::abs(state_.playedLength(*block) - 2.0 * length) < 1e-9,
                  "il dure deux fois son pattern : " +
                      std::to_string(block != nullptr ? state_.playedLength(*block) : 0.0) + " temps");
            check(block != nullptr && !block->repeats, "il ne le répète pas : du silence après lui");
            check(depth() == depthBefore + 1, "une entrée d'historique");
        });

    add(
        "Alt + clic droit sur le bloc allongé : son menu",
        [this, canvas, at, mainLine]
        {
            // At the song's scale: at the scale of notes a right-click in a
            // band is the band's.
            auto* view = canvas();
            const auto* block = at(72.0);
            if (view == nullptr || block == nullptr)
                return;
            view->showWholeSong();
            settle();
            // Alt does not come through the window's peer (Windows reads it from
            // the keyboard): the click is given to the canvas, as the other
            // Alt steps are.
            const auto middle = view->pointFor(mainLine(), 72.0 + state_.playedLength(*block) / 2.0);
            // A right drag parks the real pointer itself (Verification::drag): the menu it
            // opens at the pointer has no item lit under it.
            drag(*view, middle, middle, false, false, false, true, true);
        },
        [] { return juce::Component::getCurrentlyModalComponent() != nullptr; });

    add(
        "« Répéter le pattern dans le bloc » : le pattern rejoue à chaque tour, une entrée ; Ctrl+Z, puis "
        "Ctrl+Z",
        [this] { chooseMenuItem(juce::String::fromUTF8(u8"Répéter le pattern dans le bloc")); },
        [this, at] { return at(72.0) != nullptr && at(72.0)->repeats; });

    add("le bloc répète, défait d'un Ctrl+Z, puis l'allongement d'un autre",
        [this, at]
        {
            check(lastCommandType() == "placement.set_repeat",
                  "un placement.set_repeat : " + lastCommandType());
            check(bus_.undo().ok(), "Ctrl+Z");
            settle();
            check(at(72.0) != nullptr && !at(72.0)->repeats, "il ne répète plus");
            check(bus_.undo().ok(), "Ctrl+Z");
            settle();
        });

    add("Bord gauche tiré : le bloc commence un temps plus tard, ce qu'il joue reste où il sonne",
        [this, canvas, at, mainLine, sight]
        {
            auto* view = canvas();
            if (view == nullptr)
                return;
            sight(mainLine(), 63.0, 66.0);
            handDrag(*view,
                     view->pointFor(mainLine(), 64.0) + juce::Point<int>{2, 0},
                     view->pointFor(mainLine(), 65.0));
            settle();
            const auto* block = at(65.0);
            check(block != nullptr && block->offsetBeats == 1.0 && state_.playedLength(*block) == 1.0,
                  "à la mesure 17, un temps plus loin dans son pattern, un temps joué");
        });

    add("Couper : un clic sur un bloc le coupe en deux, au temps, en une entrée d'historique",
        [this, canvas, at, letter, mainLine, sight]
        {
            auto* view = canvas();
            if (view == nullptr)
                return;
            static_cast<void>(handKey(letter('c')));
            const auto depthBefore = depth();
            sight(mainLine(), 73.2, 75.2);
            handClick(*view, view->pointFor(mainLine(), 74.2));
            settle();
            const auto* left = at(72.0);
            const auto* right = at(74.0);
            check(left != nullptr && state_.playedLength(*left) == 2.0, "la moitié gauche : deux temps");
            check(right != nullptr && right->offsetBeats == 2.0 && state_.playedLength(*right) == 2.0,
                  "la moitié droite : les deux derniers temps de son pattern");
            check(depth() == depthBefore + 1, "une entrée d'historique");
        });

    add("Sélection : glisser dans le vide choisit les blocs qu'il traverse",
        [this, canvas, letter, mainLine, sight]
        {
            auto* view = canvas();
            if (view == nullptr)
                return;
            static_cast<void>(handKey(letter('e')));
            sight(mainLine(), 61.5, 78.0);
            handDrag(*view,
                     view->pointFor(mainLine(), 62.5),
                     view->pointFor(mainLine(), 77.0) + juce::Point<int>{0, 3});
            settle();
            check(view->selected().size() == 4,
                  "les quatre blocs des mesures 17 à 19, pas " + std::to_string(view->selected().size()));
        });

    add("Un bloc coupé, copié puis collé, garde sa coupe",
        [this, canvas, onLine, ctrl, mainLine, sight]
        {
            auto* view = canvas();
            if (view == nullptr)
                return;
            // A click in the empty grid lets the four go, as in FL; a click on
            // a block among the chosen ones would keep them all.
            sight(mainLine(), 60.5, 62.5);
            handClick(*view, view->pointFor(mainLine(), 61.5));
            sight(mainLine(), 64.5, 66.5);
            handClick(*view, view->pointFor(mainLine(), 65.5));
            settle();
            check(view->selected().size() == 1, "le bloc coupé de la mesure 17 choisi");
            const auto before = onLine().size();
            check(handKey(ctrl('c')) && handKey(ctrl('v')), "Ctrl+C et Ctrl+V sont pris");
            settle();
            const auto& placements = state_.arrangement();
            const auto pasted = std::count_if(placements.begin(),
                                              placements.end(),
                                              [this](const domain::Placement& placement) {
                                                  return placement.offsetBeats == 1.0 &&
                                                         state_.playedLength(placement) == 1.0;
                                              });
            check(onLine().size() == before + 1 && pasted == 2,
                  "la copie joue le même temps de son pattern (" + std::to_string(pasted) + " blocs ainsi)");
        });

    add("En PAT, la toile garde le morceau, et le crayon y pose un bloc",
        [this, canvas, onLine, mainLine, sight]
        {
            auto* view = canvas();
            if (view == nullptr)
                return;
            press("PAT");
            settle();
            check(view->blockCount() == state_.arrangement().size() + state_.audioClips().size(),
                  "la toile ne change pas : tous les blocs du morceau");
            // The focus went to PAT: the button, not the key.
            handClick(*view, view->toolArea(0).getCentre());
            settle();
            const auto before = onLine().size();
            sight(mainLine(), 87.5, 89.5);
            // The pasted block is a choice: a first click lets it go and lays nothing, as FL.
            handClick(*view, view->pointFor(mainLine(), 88.5));
            settle();
            check(onLine().size() == before && view->selected().empty(),
                  "un premier clic lâche le bloc collé, sans rien poser");
            handClick(*view, view->pointFor(mainLine(), 88.5));
            settle();
            check(onLine().size() == before + 1, "un bloc posé en PAT");
            press("SONG");
            settle();
        });

    // Without a channel a pattern has no band: the
    // double-click that unfolds one says so instead of only framing the block.
    // The channels are taken off in one group, and given back by its undo.
    add("Sans canal, un double-clic sur un bloc dit d'ajouter un canal",
        [this, canvas, mainLine, sight]
        {
            auto* view = canvas();
            if (view == nullptr)
                return;
            std::vector<std::unique_ptr<domain::Command>> commands;
            for (const auto& track : state_.tracks())
                commands.push_back(std::make_unique<domain::RemoveTrack>(track.id));
            domain::GroupOptions group{};
            group.label = "outils : sans canal";
            check(bus_.executeGroup(std::move(commands), group).ok() && state_.tracks().empty(),
                  "les canaux retirés");
            sight(mainLine(), 87.5, 89.5);
            handDoubleClick(*view, view->pointFor(mainLine(), 88.5));
            settle();
            check(!view->rollOpen() && view->toolHint().contains("Channel rack"),
                  "la barre des outils le dit : « " + view->toolHint().toStdString() + " »");
            static_cast<void>(bus_.undo());
            settle();
            check(!state_.tracks().empty(), "les canaux rendus par l'annulation");
            handClick(*view, view->pointFor(mainLine(), 88.5));
            settle();
            check(view->toolHint().isEmpty(), "le clic suivant l'efface");
        });

    // The last clip clicked is what the pencil lays, as in FL:
    // a sample once its clip is clicked, the pattern again once a
    // pattern block is.
    add("Crayon : un sample cliqué est ce qu'un clic dans le vide pose ensuite",
        [this, canvas, target, mainLine, sight]
        {
            auto* view = canvas();
            if (view == nullptr)
                return;
            const auto file = folder_.getChildFile("outils-sample.wav");
            {
                constexpr double rate = 48000.0;
                juce::AudioBuffer<float> tone{1, static_cast<int>(rate)};
                for (int index = 0; index < tone.getNumSamples(); ++index)
                    tone.setSample(0, index, 0.1f * std::sin(static_cast<float>(index) * 0.05f));
                static_cast<void>(file.deleteFile());
                std::unique_ptr<juce::OutputStream> stream = std::make_unique<juce::FileOutputStream>(file);
                juce::WavAudioFormat wav;
                auto writer = wav.createWriterFor(stream,
                                                  juce::AudioFormatWriterOptions{}
                                                      .withSampleRate(rate)
                                                      .withNumChannels(1)
                                                      .withBitsPerSample(24));
                check(writer != nullptr && writer->writeFromAudioSampleBuffer(tone, 0, tone.getNumSamples()),
                      "le sample est écrit");
            }
            const auto sample = samples_.import(file);
            check(sample.ok(), "le sample entre dans le projet");
            if (!sample.ok())
                return;
            const auto track = domain::TrackId::generate();
            std::vector<std::unique_ptr<domain::Command>> commands;
            commands.push_back(std::make_unique<domain::AddTrack>(track, "Outils sample", 0.0));
            commands.push_back(std::make_unique<domain::PlaceAudio>(
                domain::AudioClipId::generate(), track, sample.value(), 96.0, target->lane));
            domain::GroupOptions group{};
            group.label = "outils : un sample";
            check(bus_.executeGroup(std::move(commands), group).ok(), "un clip posé au temps 96");

            const auto clipsOf = [this, track]
            {
                return std::count_if(state_.audioClips().begin(),
                                     state_.audioClips().end(),
                                     [track](const domain::AudioClip& clip)
                                     { return clip.trackId == track; });
            };
            sight(mainLine(), 95.5, 97.5);
            handClick(*view, view->pointFor(mainLine(), 96.5));
            settle();
            check(view->brushName() == juce::String::fromUTF8(sample.value().name.c_str()),
                  "le crayon pose « " + view->brushName().toStdString() + " »");

            const auto blocks = state_.arrangement().size();
            sight(mainLine(), 103.5, 105.5);
            handClick(*view, view->pointFor(mainLine(), 104.5));
            settle();
            const auto laid = std::find_if(state_.audioClips().begin(),
                                           state_.audioClips().end(),
                                           [track](const domain::AudioClip& clip)
                                           { return clip.trackId == track && clip.startBeats == 104.0; });
            check(clipsOf() == 2 && laid != state_.audioClips().end() && laid->laneId == target->lane &&
                      state_.arrangement().size() == blocks,
                  "le même sample posé au temps 104, sur sa ligne, aucun bloc de pattern (" +
                      std::to_string(clipsOf()) + " clips)");

            // A pattern block clicked: the pencil lays the pattern again.
            sight(mainLine(), 87.5, 89.5);
            handClick(*view, view->pointFor(mainLine(), 88.5));
            settle();
            check(view->brushName() == "Outils", "le crayon pose de nouveau « Outils »");
            sight(mainLine(), 111.5, 113.5);
            handClick(*view, view->pointFor(mainLine(), 112.5));
            settle();
            check(state_.arrangement().size() == blocks + 1 && clipsOf() == 2,
                  "un bloc du pattern posé au temps 112");
        });
}

} // namespace daw::app
