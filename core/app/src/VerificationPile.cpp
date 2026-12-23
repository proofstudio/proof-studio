// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "Verification.h"
#include "daw/domain/commands/LaneCommands.h"
#include "daw/domain/commands/PatternCommands.h"
#include "daw/domain/commands/SampleCommands.h"
#include "daw/domain/commands/TrackCommands.h"
#include "daw/domain/serialization/Json.h"
#include "daw/ui/panels/CanvasPanel.h"

#include <algorithm>
#include <memory>
#include <string>
#include <vector>

// In --verify-gestes: « écrire une note, toujours ». A pattern of 24 channels: 24
// strips of the stack took the canvas, the roll had two
// rows, no note could be written. Two rules, played by the hand on a pattern of 24 channels, at
// whatever size the window has (--fenetre 1280x720, and the whole screen): a click in a row of the stack
// writes a hit, a right click takes it back; the roll keeps two octaves, the stack folds and scrolls.

namespace daw::app
{

void Verification::addPileSteps()
{
    const auto canvas = [this] { return dynamic_cast<ui::CanvasPanel*>(panel("canvas")); };

    struct Kit
    {
        std::vector<domain::TrackId> tracks;
        domain::PatternId pattern{};
        domain::LaneId lane{};
        domain::PlacementId block{};
        std::string before;
        std::size_t depth{0};
    };
    auto kit = std::make_shared<Kit>();
    // Not a token: the rule holds « quel que soit le nombre d'instruments ».
    constexpr int channels = 24;
    constexpr int twoOctaves = 24;

    const auto notesOf = [this, kit](domain::TrackId track) -> std::vector<domain::Note>
    {
        const auto* pattern = state_.findPattern(kit->pattern);
        const auto* row = pattern != nullptr ? pattern->findClipForTrack(track) : nullptr;
        return row != nullptr ? row->notes : std::vector<domain::Note>{};
    };
    // The part of a channel's row of the stack that is on screen; empty when the stack scrolled past it.
    const auto rowOf = [kit](ui::CanvasPanel& view, domain::TrackId track)
    {
        const auto band = view.bandIn(kit->block, track);
        return band.has_value() ? band->getIntersection(view.timelineArea()) : juce::Rectangle<int>{};
    };
    // The first channel, from the top of the stack, whose row is in sight and is not the roll's.
    const auto firstShown = [kit, rowOf](ui::CanvasPanel& view) -> int
    {
        for (int index = 0; index < static_cast<int>(kit->tracks.size()); ++index)
        {
            const auto track = kit->tracks[static_cast<std::size_t>(index)];
            if (track != view.rollTrack() && !rowOf(view, track).isEmpty())
                return index;
        }
        return -1;
    };

    add("Pile : un pattern de batterie de 24 canaux, ouvert d'un double-clic sur son bloc — toutes ses "
        "rangées, aucun roll ; un clic pose un coup dans chacune, un clic droit le retire",
        [this, canvas, kit, notesOf]
        {
            press("SONG");
            kit->before = domain::json::write(state_.toValue());
            kit->depth = depth();
            kit->pattern = domain::PatternId::generate();
            kit->lane = domain::LaneId::generate();
            kit->block = domain::PlacementId::generate();
            // A kit, every channel a sampler. The sample of the rack's steps.
            const auto file = folder_.getChildFile("outils-sample.wav");
            if (!file.existsAsFile())
                return check(false, "le sample des pas du rack est dans le dossier de la passe");
            const auto sample = samples_.import(file);
            if (!sample.ok())
                return check(false, "le sample des canaux entre dans le projet");
            std::vector<std::unique_ptr<domain::Command>> commands;
            commands.push_back(std::make_unique<domain::CreatePattern>(kit->pattern, "Kit", 4.0, false));
            for (int index = 0; index < channels; ++index)
            {
                kit->tracks.push_back(domain::TrackId::generate());
                commands.push_back(std::make_unique<domain::AddTrack>(
                    kit->tracks.back(), "Kit " + std::to_string(index + 1), 0.0));
                commands.push_back(
                    std::make_unique<domain::SetTrackSample>(kit->tracks.back(), sample.value()));
                commands.push_back(std::make_unique<domain::AddPatternTrack>(
                    kit->pattern, domain::ClipId::generate(), kit->tracks.back()));
            }
            commands.push_back(std::make_unique<domain::CreateLane>(kit->lane, "Kit", 0));
            commands.push_back(
                std::make_unique<domain::PlacePattern>(kit->block, kit->pattern, 0.0, kit->lane));
            domain::GroupOptions group{};
            group.label = "pile : un pattern de 24 canaux";
            if (!bus_.executeGroup(std::move(commands), group).ok())
                return check(false, "le pattern de 24 canaux est fait");
            static_cast<void>(view_.showPage("canvas", true));
            settle();
            auto* view = canvas();
            if (view == nullptr)
                return check(false, "la toile");
            if (view->rollOpen())
                view->closeRoll();
            view->showWholeSong();
            settle();
            handDoubleClick(*view, view->pointFor(0, 1.0));
            settle();
            const auto grid = view->timelineArea();
            note("la grille fait " + std::to_string(grid.getWidth()) + " x " +
                 std::to_string(grid.getHeight()));
            check(!view->rollOpen(), "le bloc ouvert : aucun roll déplié");
            check(view->notesGrabbable(), "la toile est à l'échelle des notes");
            auto rows = 0;
            for (const auto track : kit->tracks)
                rows += view->bandIn(kit->block, track).has_value() ? 1 : 0;
            check(rows == channels, std::to_string(rows) + " rangées, une par canal");

            // A hit in each of the 24 rows, each brought into sight as a person scrolls to it.
            auto written = 0;
            auto erased = 0;
            for (const auto track : kit->tracks)
            {
                const auto* channel = state_.findTrack(track);
                const auto at = channel != nullptr
                                    ? noteInSight(*view, kit->block, track, 1.0, channel->channelPitch)
                                    : std::nullopt;
                if (!at.has_value())
                    continue;
                handClick(*view, *at);
                settle();
                written += notesOf(track).size() == 1 ? 1 : 0;
                handClick(*view, *at, juce::ModifierKeys{juce::ModifierKeys::rightButtonModifier});
                settle();
                erased += notesOf(track).empty() ? 1 : 0;
            }
            check(written == channels,
                  std::to_string(written) + " canaux sur 24 ont reçu leur coup d'un clic");
            check(erased == channels, std::to_string(erased) + " coups retirés d'un clic droit");
            check(!view->rollOpen(), "aucun roll ne s'est ouvert");
        });

    add("Pile : un double-clic dans la rangée d'un canal ouvre son roll — deux octaves, la pile repliée",
        [this, canvas, kit, notesOf]
        {
            auto* view = canvas();
            if (view == nullptr || view->rollOpen())
                return check(false, "la toile, sans roll");
            const auto track = kit->tracks[2];
            const auto* channel = state_.findTrack(track);
            const auto at = channel != nullptr
                                ? noteInSight(*view, kit->block, track, 1.0, channel->channelPitch)
                                : std::nullopt;
            if (!at.has_value())
                return check(false, "la rangée de « Kit 3 » est à l'écran");
            handDoubleClick(*view, *at);
            settle();
            check(view->rollOpen() && view->rollTrack() == track, "le roll de « Kit 3 » est déplié");
            check(notesOf(track).empty(), "le premier clic n'a rien laissé");
            const auto grid = view->timelineArea();
            const auto pitches = view->rollPitches();
            const auto rows = pitches.has_value() ? pitches->second - pitches->first + 1 : 0;
            check(rows >= twoOctaves,
                  "le roll montre " + std::to_string(rows) + " hauteurs, deux octaves au moins");
            check(view->lineHeight(0) <= grid.getHeight(),
                  "la ligne tient dans la toile (" + std::to_string(view->lineHeight(0)) + " px pour " +
                      std::to_string(grid.getHeight()) + ")");
            const auto shown = view->pileRowsShown();
            const auto hidden = view->pileRowsHidden();
            check(shown >= 1 && shown <= tokens_.integer("metric.canvas.stackShown") && hidden >= 1 &&
                      shown + hidden == channels - 1,
                  std::to_string(shown) + " rangées en vue, +" + std::to_string(hidden) + " comptées");
            check(!view->pileCounter().isEmpty() && grid.contains(view->pileCounter().getCentre()),
                  "le compteur de la pile est à l'écran");
        });

    add("Pile : un clic dans la rangée d'un autre canal pose un coup pour lui, un clic droit le retire",
        [this, canvas, kit, notesOf, rowOf, firstShown]
        {
            auto* view = canvas();
            if (view == nullptr || !view->rollOpen())
                return check(false, "le roll est déplié");
            const auto rolled = view->rollTrack();
            const auto index = firstShown(*view);
            if (index < 0)
                return check(false, "une rangée de la pile est à l'écran");
            const auto track = kit->tracks[static_cast<std::size_t>(index)];
            const auto* channel = state_.findTrack(track);
            const auto at = rowOf(*view, track).getCentre();
            const auto before = depth();
            handClick(*view, at);
            settle();
            const auto written = notesOf(track);
            check(written.size() == 1 && channel != nullptr && written.front().pitch == channel->channelPitch,
                  "un coup pour « Kit " + std::to_string(index + 1) + " », à la hauteur du canal (" +
                      std::to_string(written.size()) + " note)");
            check(depth() == before + 1, "une entrée d'historique");
            check(view->rollTrack() == rolled, "le roll n'a pas changé de canal");
            handClick(*view, at, juce::ModifierKeys{juce::ModifierKeys::rightButtonModifier});
            settle();
            check(notesOf(track).empty(), "le clic droit retire le coup");
            check(depth() == before + 2, "une entrée de plus");
            check(view->rollTrack() == rolled, "le roll n'a toujours pas changé de canal");
        });

    add("Pile : la molette la fait défiler jusqu'au dernier canal, où un clic écrit ; le compteur revient "
        "au début",
        [this, canvas, kit, notesOf, rowOf, firstShown]
        {
            auto* view = canvas();
            if (view == nullptr || !view->rollOpen())
                return check(false, "le roll est déplié");
            const auto first = firstShown(*view);
            const auto counter = view->pileCounter();
            if (first < 0 || counter.isEmpty())
                return check(false, "la pile repliée est à l'écran");
            const auto over = rowOf(*view, kit->tracks[static_cast<std::size_t>(first)]).getCentre();
            wheel(*view, over, -1.0f);
            settle();
            check(firstShown(*view) > first, "un cran de molette : la rangée suivante en tête");
            for (int notch = 0; notch < channels; ++notch)
                wheel(*view, over, -1.0f);
            settle();
            // The last channel that is not the roll's.
            auto last = kit->tracks.back();
            if (last == view->rollTrack())
                last = kit->tracks[kit->tracks.size() - 2];
            const auto row = rowOf(*view, last);
            if (row.isEmpty())
                return check(false, "au bout de la molette, la rangée du dernier canal est à l'écran");
            handClick(*view, row.getCentre());
            settle();
            check(notesOf(last).size() == 1, "un coup écrit pour le dernier canal");
            handClick(*view, view->pileCounter().getCentre());
            settle();
            check(firstShown(*view) == first, "un clic sur le compteur, au bout : les premières rangées");
            handClick(*view, view->pileCounter().getCentre());
            settle();
            check(firstShown(*view) > first, "un clic sur le compteur : les rangées suivantes");
        });

    add("Pile : un double-clic dans une rangée lui passe le roll, sans laisser de coup ; deux octaves encore "
        "; "
        "le projet rendu à l'octet",
        [this, canvas, kit, notesOf, rowOf, firstShown]
        {
            auto* view = canvas();
            if (view == nullptr || !view->rollOpen())
                return check(false, "le roll est déplié");
            const auto index = firstShown(*view);
            if (index < 0)
                return check(false, "une rangée de la pile est à l'écran");
            const auto track = kit->tracks[static_cast<std::size_t>(index)];
            const auto before = notesOf(track).size();
            handDoubleClick(*view, rowOf(*view, track).getCentre());
            settle();
            check(view->rollTrack() == track,
                  "le roll est passé à « Kit " + std::to_string(index + 1) + " »");
            check(notesOf(track).size() == before, "le premier clic n'a rien laissé");
            const auto pitches = view->rollPitches();
            const auto rows = pitches.has_value() ? pitches->second - pitches->first + 1 : 0;
            check(rows >= twoOctaves, "le roll montre " + std::to_string(rows) + " hauteurs");

            view->closeRoll();
            while (depth() > kit->depth && bus_.undo().ok())
            {
            }
            settle();
            check(domain::json::write(state_.toValue()) == kit->before, "le projet est rendu à l'octet");
        });
}

} // namespace daw::app
