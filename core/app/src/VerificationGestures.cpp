// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "LivePlay.h"
#include "NativeWindowFacts.h"
#include "Verification.h"
#include "daw/domain/commands/AddNote.h"
#include "daw/domain/commands/LaneCommands.h"
#include "daw/domain/commands/NoteCommands.h"
#include "daw/domain/commands/NoteEditCommands.h"
#include "daw/domain/commands/PatternCommands.h"
#include "daw/domain/commands/SampleCommands.h"
#include "daw/domain/commands/TempoCommands.h"
#include "daw/domain/commands/TrackCommands.h"
#include "daw/domain/commands/TransportCommands.h"
#include "daw/domain/project/PatternNames.h"
#include "daw/domain/serialization/Json.h"
#include "daw/ui/Icons.h"
#include "daw/ui/model/Inserts.h"
#include "daw/ui/model/NoteArrows.h"
#include "daw/ui/model/PatternEditing.h"
#include "daw/ui/model/PatternFit.h"
#include "daw/ui/model/RollScale.h"
#include "daw/ui/panels/CanvasPanel.h"
#include "daw/ui/panels/ChannelRackPanel.h"
#include "daw/ui/panels/CopilotPanel.h"
#include "daw/ui/panels/MixerPanel.h"
#include "daw/ui/panels/TransportPanel.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace daw::app
{

namespace
{

// The grid of the piano roll, a sixteenth: a step aside with Shift and an arrow.
constexpr double gridStep = 0.25;

// The scan codes, set 1, of Shift on the left, and of the right arrow (« extended »).
constexpr int scanLeftShift = 0x2A;
constexpr int scanRightArrow = 0x4D;
constexpr int scanUpArrow = 0x48;

// How long the octave of the game must stay put before it is read.
constexpr double settledMs = 300.0;

// As in Verification.cpp: the rank-th child of that type, in order.
template <typename Type>
Type* childOfType(juce::Component& root, int rank = 0)
{
    for (auto* child : root.getChildren())
    {
        if (auto* found = dynamic_cast<Type*>(child); found != nullptr)
        {
            if (rank == 0)
                return found;
            --rank;
        }
    }
    return nullptr;
}

} // namespace

// The gestures of the canvas a hand met first,
// played by the hand through the window: a click that trembles, a
// double-click, Ctrl+A, the keys of the unfolded piano roll. Each was red
// before its correction.
void Verification::addGestureSteps()
{
    const auto canvas = [this] { return dynamic_cast<ui::CanvasPanel*>(panel("canvas")); };

    struct Hand
    {
        domain::TrackId track{};
        domain::PatternId pattern{};
        domain::LaneId lane{};
        domain::PlacementId block{};
        std::string before;
        std::size_t depth{0};
        std::size_t patternsBefore{0};
        std::size_t depthBefore{0};
    };
    auto hand = std::make_shared<Hand>();

    const auto blocksOnLine = [this, hand]
    {
        return static_cast<std::size_t>(std::count_if(state_.arrangement().begin(),
                                                      state_.arrangement().end(),
                                                      [&hand](const domain::Placement& placement)
                                                      { return placement.laneId == hand->lane; }));
    };
    const auto rollNotes = [this, hand]
    {
        const auto* pattern = state_.findPattern(hand->pattern);
        const auto* row = pattern != nullptr ? pattern->findClipForTrack(hand->track) : nullptr;
        return row != nullptr ? row->notes : std::vector<domain::Note>{};
    };
    const auto notesOf = [rollNotes] { return rollNotes().size(); };
    // The room a note has in its pattern: the shortest of the rooms the blocks that show it
    // leave it, each to its own end if it has a length, else to the next block or audio clip on its
    // line (64 bars at most), counted in the pattern. The gaps are read here from the project; the
    // rule that picks the blocks and takes the shortest is the pure one, tested by itself.
    const auto patternRoom = [this](domain::PatternId id, double start)
    {
        std::vector<ui::noteArrows::Block> blocks;
        for (const auto* placement : state_.placementsOf(id))
        {
            auto next = placement->startBeats + 64.0 * static_cast<double>(state_.beatsPerBar());
            for (const auto& other : state_.arrangement())
                if (other.laneId == placement->laneId && other.startBeats > placement->startBeats)
                    next = std::min(next, other.startBeats);
            for (const auto& clip : state_.audioClips())
                if (clip.laneId == placement->laneId && clip.startBeats > placement->startBeats)
                    next = std::min(next, clip.startBeats);
            blocks.push_back({placement->offsetBeats, placement->lengthBeats, next - placement->startBeats});
        }
        return ui::noteArrows::shortestRoom(blocks, start);
    };

    const auto ctrl = [](int code) { return juce::KeyPress{code, juce::ModifierKeys::ctrlModifier, 0}; };

    add("Gestes : une ligne libre en haut, un pattern d'une mesure choisi ; la toile à l'échelle des blocs, "
        "sous la main",
        [this, canvas, hand]
        {
            if (clock_.isPlaying())
                static_cast<void>(bus_.execute(std::make_unique<domain::TransportStop>()));
            press("SONG");
            hand->before = domain::json::write(state_.toValue());
            hand->depth = depth();

            hand->track = domain::TrackId::generate();
            hand->pattern = domain::PatternId::generate();
            hand->lane = domain::LaneId::generate();
            std::vector<std::unique_ptr<domain::Command>> commands;
            commands.push_back(std::make_unique<domain::AddTrack>(hand->track, "Main", 0.0));
            commands.push_back(std::make_unique<domain::CreatePattern>(hand->pattern, "Main", 4.0, false));
            commands.push_back(std::make_unique<domain::AddPatternTrack>(
                hand->pattern, domain::ClipId::generate(), hand->track));
            commands.push_back(std::make_unique<domain::CreateLane>(hand->lane, "Main", 0));
            domain::GroupOptions group{};
            group.label = "gestes : une ligne et un pattern";
            check(bus_.executeGroup(std::move(commands), group).ok(), "la ligne et le pattern sont créés");
            selection_.selectPattern(hand->pattern);
            selection_.selectTrack(hand->track);
            static_cast<void>(view_.showPage("canvas", true));
            settle();

            auto* view = canvas();
            if (view == nullptr)
                return;
            view->showWholeSong();
            // Zoomed about the left edge: the song's start stays on screen
            // (about the centre, a long song of --verify pushed bar 3 out).
            const auto edge = view->timelineArea().getCentre().withX(view->timelineArea().getX() + 1);
            for (int notch = 0; notch < 200 && view->beatWidth() < 8.0 && !view->notesGrabbable(); ++notch)
                wheel(*view, edge, 0.1f, false, true);
            check(!view->notesGrabbable() && view->beatWidth() >= 4.0,
                  "à l'échelle des blocs, une mesure de " + std::to_string(view->beatWidth() * 4.0) + " px");
            const auto at = view->pointFor(0, 8.5);
            check(view->timelineArea().contains(at), "la ligne Main est à l'écran");
            check(underHand(*view, at) == view, "la main sur la ligne touche la toile, rien ne la couvre");
        });

    add("Gestes : un clic à la fin d'une mesure, la main qui tremble de trois pixels, pose un seul bloc",
        [this, canvas, hand, blocksOnLine]
        {
            auto* view = canvas();
            if (view == nullptr)
                return;
            const auto depthBefore = depth();
            const auto at = view->pointFor(0, 12.0) - juce::Point<int>{2, 0};
            handClick(*view, {at.x, view->pointFor(0, 8.5).y}, {}, {3, 0});
            settle();
            check(blocksOnLine() == 1, "un bloc posé, pas " + std::to_string(blocksOnLine()));
            check(depth() == depthBefore + 1, "une entrée d'historique");
            while (bus_.undoDepth() > depthBefore && bus_.undo().ok())
            {
            }
            settle();
            check(blocksOnLine() == 0, "Ctrl+Z le retire");
        });

    // A click in the empty, blocks chosen (as FL): the choice goes, nothing is
    // laid, the next click lays. A block a click laid is no choice: the click after it lays at once.
    add("Gestes : deux clics posent deux blocs ; choisis par Ctrl+A, un clic dans le vide les lâche sans "
        "rien "
        "poser ; le suivant pose",
        [this, canvas, blocksOnLine, ctrl]
        {
            auto* view = canvas();
            if (view == nullptr)
                return;
            const auto depthBefore = depth();
            const auto y = view->pointFor(0, 8.5).y;
            handClick(*view, {view->pointFor(0, 4.5).x, y});
            settle();
            handClick(*view, {view->pointFor(0, 16.5).x, y});
            settle();
            check(blocksOnLine() == 2,
                  "deux blocs posés de deux clics, pas " + std::to_string(blocksOnLine()));
            check(handKey(ctrl('a')) && !view->selected().empty(), "Ctrl+A les choisit");
            const auto chosen = depth();
            // Two places apart: two clicks at one place are a double-click.
            handClick(*view, {view->pointFor(0, 24.5).x, y});
            settle();
            check(view->selected().empty(), "le clic dans le vide a lâché les blocs choisis");
            check(blocksOnLine() == 2 && depth() == chosen, "et n'a rien posé");
            handClick(*view, {view->pointFor(0, 28.5).x, y});
            settle();
            check(blocksOnLine() == 3 && depth() == chosen + 1, "le clic suivant pose un bloc, une entrée");
            while (depth() > depthBefore && bus_.undo().ok())
                settle();
            check(blocksOnLine() == 0, "Ctrl+Z les retire");
        });

    // Maj + drag on a block (as FL): it stays, its copy goes where the hand lets
    // go, a new laying of the same pattern, one entry.
    add("Gestes : Maj + glisser un bloc le duplique : il reste, la copie est où la main la lâche, choisie, "
        "en "
        "une entrée ; Ctrl+Z la retire",
        [this, canvas, hand, blocksOnLine]
        {
            auto* view = canvas();
            if (view == nullptr)
                return;
            const auto original = domain::PlacementId::generate();
            check(
                bus_.execute(std::make_unique<domain::PlacePattern>(original, hand->pattern, 0.0, hand->lane))
                    .ok(),
                "un bloc au début de la ligne");
            settle();
            const auto depthBefore = depth();
            // Maj held all along: the copy goes by the beat.
            // From the middle of the block: its edges stretch it.
            drag(*view, view->pointFor(0, 2.0), view->pointFor(0, 11.0), false, false, true);
            settle();
            const auto* kept = state_.findPlacement(original);
            check(kept != nullptr && kept->startBeats == 0.0, "le bloc est resté au début");
            check(blocksOnLine() == 2, "deux blocs sur la ligne, pas " + std::to_string(blocksOnLine()));
            const domain::Placement* copy = nullptr;
            for (const auto& placement : state_.arrangement())
                if (placement.laneId == hand->lane && placement.id != original)
                    copy = &placement;
            check(copy != nullptr && copy->patternId == hand->pattern &&
                      std::abs(copy->startBeats - 9.0) < 1e-9,
                  "la copie, du même pattern, au temps 9 : " +
                      (copy != nullptr ? std::to_string(copy->startBeats) : std::string{"aucune"}));
            check(copy != nullptr && view->selected().size() == 1 &&
                      view->selected().front().id == copy->id.toString(),
                  "la copie est choisie");
            check(depth() == depthBefore + 1, "une entrée d'historique");
            static_cast<void>(bus_.undo());
            settle();
            check(blocksOnLine() == 1, "Ctrl+Z retire la copie");
            static_cast<void>(bus_.undo());
            settle();
        });

    add("Gestes : un double-clic dans le vide d'une ligne pose un bloc, puis l'ouvre, cadré sur lui",
        [this, canvas, blocksOnLine]
        {
            auto* view = canvas();
            if (view == nullptr)
                return;
            const auto width = view->beatWidth();
            const auto first = view->firstBeat();
            const auto lanePixel = view->firstLane();
            const auto depthBefore = depth();
            std::set<std::string> before;
            for (const auto& placement : state_.arrangement())
                before.insert(placement.id.toString());
            handDoubleClick(*view, view->pointFor(0, 22.0));
            settle();
            check(blocksOnLine() == 1, "un bloc posé, pas " + std::to_string(blocksOnLine()));
            check(depth() == depthBefore + 1, "une entrée d'historique : le bloc, rien d'autre");
            // The block just laid, not the latest of the song: under --verify other lines hold blocks further
            // on.
            const domain::Placement* laid = nullptr;
            for (const auto& placement : state_.arrangement())
                if (!before.contains(placement.id.toString()))
                    laid = &placement;
            check(view->rollOpen(), "le second clic, tombé sur le bloc posé, l'ouvre : le piano-roll déplié");
            check(laid != nullptr && view->firstBeat() <= laid->startBeats + 1e-9 &&
                      view->timelineArea().contains(
                          view->pointFor(0, laid->startBeats).withY(view->timelineArea().getCentreY())),
                  "le roll cadré sur le bloc : son début à l'écran, depuis le temps " +
                      std::to_string(view->firstBeat()));
            // Folding gives back the view of before.
            check(handKey(juce::KeyPress{juce::KeyPress::escapeKey}), "Échap est pris");
            settle();
            check(!view->rollOpen(), "Échap replie le roll");
            check(std::abs(view->beatWidth() - width) < 1e-9 && std::abs(view->firstBeat() - first) < 1e-9 &&
                      view->firstLane() == lanePixel,
                  "replié, la vue d'avant (zoom " + std::to_string(width) + " -> " +
                      std::to_string(view->beatWidth()) + " px par temps)");
            while (blocksOnLine() > 0 && bus_.undo().ok())
                settle();
        });

    add("Gestes : Ctrl+A choisit tous les blocs de la toile ; Ctrl+C les copie",
        [this, canvas, hand, ctrl]
        {
            auto* view = canvas();
            if (view == nullptr)
                return;
            hand->block = domain::PlacementId::generate();
            check(bus_.execute(std::make_unique<domain::PlacePattern>(
                                   hand->block, hand->pattern, 32.0, hand->lane))
                      .ok(),
                  "un bloc posé à la mesure 9");
            settle();
            // A click on the block: the focus is the canvas's, as after any click.
            handClick(*view, view->pointFor(0, 33.0));
            settle();
            const auto used = handKey(ctrl('a'));
            const auto all = state_.arrangement().size() + state_.audioClips().size();
            check(used, "Ctrl+A est pris");
            check(view->selected().size() == all,
                  "les " + std::to_string(all) + " blocs choisis, pas " +
                      std::to_string(view->selected().size()));
            check(handKey(ctrl('c')), "Ctrl+C est pris");
        });

    add("Gestes : Ctrl+X retire les blocs choisis, en une entrée d'historique ; Ctrl+Z les remet",
        [this, canvas, ctrl]
        {
            auto* view = canvas();
            if (view == nullptr)
                return;
            const auto blocks = state_.arrangement().size();
            const auto chosen = view->selected().size();
            check(chosen > 0, "des blocs choisis");
            const auto depth = bus_.undoDepth();
            check(handKey(ctrl('x')), "Ctrl+X est pris");
            settle();
            // Ctrl+A chose every block, the step before.
            check(state_.arrangement().empty(),
                  "les blocs choisis partis : " + std::to_string(state_.arrangement().size()) + " restent");
            check(bus_.undoDepth() == depth + 1, "une entrée d'historique");
            while (bus_.undoDepth() > depth && bus_.undo().ok())
            {
            }
            check(bus_.undoDepth() == depth, "Ctrl+Z : l'historique d'avant");
            settle();
            check(state_.arrangement().size() == blocks, "les blocs reviennent");
        });

    add("Gestes : le piano-roll déplié par un double-clic de la main ; un clic y écrit une note",
        [this, canvas, hand, notesOf]
        {
            auto* view = canvas();
            const auto* track = state_.findTrack(hand->track);
            if (view == nullptr || track == nullptr)
                return;
            view->frameBlock(hand->block);
            settle();
            const auto band = noteInSight(*view, hand->block, hand->track, 0.5, track->channelPitch);
            check(band.has_value(), "la bande de Main est à l'écran");
            if (!band.has_value())
                return;
            handDoubleClick(*view, *band);
            settle();
            check(view->rollOpen() && view->rollTrack() == hand->track, "le piano-roll de Main est déplié");
            const auto at = noteInSight(*view, hand->block, hand->track, 0.5, track->channelPitch);
            if (!at.has_value())
                return;
            handClick(*view, *at);
            settle();
            check(notesOf() == 1, "une note écrite");
            check(view->pickedNotes().size() == 1, "la note écrite est choisie");
        });

    // The keyboard glided over, as in FL: each key reached
    // plays, the one left stops; nothing is written.
    add("Gestes : la main glisse sur le clavier du piano-roll déplié, de touche en touche ; chacune joue, "
        "celle quittée s'arrête",
        [this, canvas, hand, notesOf]
        {
            auto* view = canvas();
            const auto* track = state_.findTrack(hand->track);
            if (view == nullptr || track == nullptr || live_ == nullptr)
                return check(false, "la toile, Main et le jeu");
            const auto pitch = track->channelPitch;
            const auto low = noteInSight(*view, hand->block, hand->track, 0.5, pitch);
            const auto high = noteInSight(*view, hand->block, hand->track, 0.5, pitch + 3);
            if (!low.has_value() || !high.has_value())
                return check(false, "quatre touches à l'écran");
            const auto before = live_->keysPlayed().size();
            const auto depth = bus_.undoDepth();
            handDrag(*view, {view->rollKeysX(), low->getY()}, {view->rollKeysX(), high->getY()});
            settle();
            const std::vector<std::pair<int, bool>> played{
                live_->keysPlayed().begin() + static_cast<std::ptrdiff_t>(before), live_->keysPlayed().end()};
            std::string said;
            for (const auto& [key, down] : played)
                said += std::to_string(key) + (down ? "↓ " : "↑ ");
            note("joué : " + said);
            check(!played.empty() && played.front() == std::pair{pitch, true}, "la première touche joue");
            check(!played.empty() && played.back() == std::pair{pitch + 3, false},
                  "la dernière s'arrête au relâché");
            bool paired = played.size() % 2 == 0;
            for (std::size_t index = 0; paired && index + 1 < played.size(); index += 2)
                paired = played[index].second && !played[index + 1].second &&
                         played[index].first == played[index + 1].first;
            check(paired, "chaque touche quittée s'arrête avant que la suivante joue");
            check(played.size() >= 8, "les quatre touches traversées jouent");
            check(bus_.undoDepth() == depth && notesOf() == 1, "rien d'écrit");
        });

    // D1, as FL: a double-click on a block opens its pattern, framed on its notes.
    add("Gestes : la vue loin, un double-clic de la main sur le bloc ouvre son pattern, le roll cadré sur sa "
        "note",
        [this, canvas, hand, notesOf]
        {
            auto* view = canvas();
            const auto* pattern = state_.findPattern(hand->pattern);
            const auto* row = pattern != nullptr ? pattern->findClipForTrack(hand->track) : nullptr;
            if (view == nullptr || row == nullptr || row->notes.empty())
                return check(false, "la toile et la note de Main");
            const auto written = row->notes.front().id;
            check(handKey(juce::KeyPress{juce::KeyPress::escapeKey}), "Échap est pris");
            settle();
            check(!view->rollOpen(), "Échap replie le roll");
            view->showWholeSong();
            settle();
            const auto block = view->blockArea(hand->block);
            check(!block.isEmpty(), "le bloc est à l'écran, le morceau entier montré");
            if (block.isEmpty())
                return;
            const auto depth = bus_.undoDepth();
            handDoubleClick(*view, block.getTopLeft().translated(block.getWidth() / 2, 3));
            settle();
            check(view->rollOpen() && view->rollTrack() == hand->track, "le piano-roll de Main est déplié");
            check(view->beatWidth() >= tokens_.integer("metric.canvas.rollBeatWidth") - 1e-6,
                  "au zoom du roll : " + std::to_string(view->beatWidth()) + " px par temps");
            const auto shown = view->noteBoundsIn(hand->block, written);
            check(shown.has_value() && view->timelineArea().contains(shown->getCentre()),
                  "sa note à l'écran sans défiler, depuis le temps " + std::to_string(view->firstBeat()));
            check(bus_.undoDepth() == depth && notesOf() == 1, "rien d'écrit ni de posé");
        });

    // The length a click writes, as FL: the last note
    // pressed gives its own.
    add("Gestes : une note d'un temps cliquée, puis un clic dans le vide : la note écrite dure un temps",
        [this, canvas, hand, notesOf]
        {
            auto* view = canvas();
            const auto* track = state_.findTrack(hand->track);
            const auto* pattern = state_.findPattern(hand->pattern);
            const auto* row = pattern != nullptr ? pattern->findClipForTrack(hand->track) : nullptr;
            if (view == nullptr || track == nullptr || row == nullptr || row->notes.size() != 1)
                return check(false, "Main et sa note");
            const auto depth = bus_.undoDepth();
            const auto first = row->notes.front();
            check(bus_.execute(std::make_unique<domain::ResizeNote>(row->id, first.id, 1.0)).ok(),
                  "la note dure un temps");
            const auto on = noteInSight(*view, hand->block, hand->track, first.startBeats + 0.1, first.pitch);
            const auto empty = noteInSight(*view, hand->block, hand->track, 2.5, first.pitch + 5);
            if (!on.has_value() || !empty.has_value())
                return check(false, "la note et une place vide à l'écran");
            snapshot("gestes-longueur-avant");
            handClick(*view, *on);
            settle();
            handClick(*view, *empty);
            settle();
            snapshot("gestes-longueur-apres");
            check(notesOf() == 2, "une note écrite");
            const auto* now = state_.findPattern(hand->pattern)->findClipForTrack(hand->track);
            double written = 0.0;
            for (const auto& note : now->notes)
                if (note.id != first.id)
                    written = note.lengthBeats;
            check(std::abs(written - 1.0) < 1e-9, "elle dure un temps : " + std::to_string(written));
            while (bus_.undoDepth() > depth && bus_.undo().ok())
                settle();
            check(notesOf() == 1, "rendu comme avant");
        });

    add("Gestes : dans le piano-roll déplié, la note glissée par la main change de temps et de hauteur, "
        "en une entrée d'historique",
        [this, canvas, hand, notesOf]
        {
            auto* view = canvas();
            const auto* track = state_.findTrack(hand->track);
            if (view == nullptr || track == nullptr)
                return;
            const auto pitch = track->channelPitch;
            // The arrival first: bringing it into sight may move the view, and
            // the note is taken where it is drawn after that.
            const auto to = noteInSight(*view, hand->block, hand->track, 1.5, pitch + 2);
            const auto from = noteInSight(*view, hand->block, hand->track, 0.5, pitch);
            check(from.has_value() && to.has_value(), "la note et sa place d'arrivée sont à l'écran");
            if (!from.has_value() || !to.has_value())
                return;
            const auto depth = bus_.undoDepth();
            handDrag(*view, *from, *to);
            settle();
            const auto* pattern = state_.findPattern(hand->pattern);
            const auto* row = pattern != nullptr ? pattern->findClipForTrack(hand->track) : nullptr;
            check(notesOf() == 1, "toujours une note, pas " + std::to_string(notesOf()));
            if (row == nullptr || row->notes.size() != 1)
                return;
            const auto& note = row->notes.front();
            check(note.pitch == pitch + 2,
                  "la note est montée de deux demi-tons : " + std::to_string(note.pitch));
            check(std::abs(note.startBeats - 1.5) < 0.3,
                  "la note a glissé d'un temps : elle commence au temps " + std::to_string(note.startBeats));
            check(bus_.undoDepth() == depth + 1, "un glisser, une entrée d'historique");
        });

    add("Gestes : dans le piano-roll déplié, Ctrl+B duplique la note choisie",
        [this, canvas, notesOf, ctrl]
        {
            auto* view = canvas();
            if (view == nullptr)
                return;
            check(handKey(ctrl('b')), "Ctrl+B est pris");
            settle();
            check(notesOf() == 2, "deux notes, pas " + std::to_string(notesOf()));
        });

    // The copy Ctrl+B made is a choice (as FL): a click in the empty lets it go and
    // writes nothing, the next one writes.
    add("Gestes : dans le piano-roll déplié, la copie de Ctrl+B choisie : un clic dans le vide la lâche sans "
        "rien écrire ; le suivant écrit",
        [this, canvas, hand, notesOf]
        {
            auto* view = canvas();
            const auto* track = state_.findTrack(hand->track);
            if (view == nullptr || track == nullptr)
                return check(false, "la toile et Main");
            check(view->pickedNotes().size() == 1, "la copie est choisie");
            const auto first = noteInSight(*view, hand->block, hand->track, 3.0, track->channelPitch + 7);
            const auto second = noteInSight(*view, hand->block, hand->track, 3.5, track->channelPitch + 9);
            if (!first.has_value() || !second.has_value())
                return check(false, "deux places vides à l'écran");
            const auto depthBefore = depth();
            handClick(*view, *first);
            settle();
            check(view->pickedNotes().empty(), "le clic a lâché la note choisie");
            check(notesOf() == 2 && depth() == depthBefore, "et n'a rien écrit");
            handClick(*view, *second);
            settle();
            check(notesOf() == 3 && depth() == depthBefore + 1, "le clic suivant écrit une note, une entrée");
            while (depth() > depthBefore && bus_.undo().ok())
                settle();
            check(notesOf() == 2, "Ctrl+Z la retire");
        });

    // Maj + drag on a note (as FL): it stays, its copy follows the hand, every field
    // kept, one entry; on picked notes, all of them.
    add("Gestes : dans le piano-roll déplié, Maj + glisser une note la duplique là où la main la lâche ; sur "
        "les notes choisies, toutes ; une entrée chacun",
        [this, canvas, hand, notesOf, rollNotes, ctrl]
        {
            auto* view = canvas();
            if (view == nullptr || notesOf() != 2)
                return check(false, "la toile et les deux notes de Main");
            auto notes = rollNotes();
            std::sort(notes.begin(),
                      notes.end(),
                      [](const domain::Note& a, const domain::Note& b)
                      { return a.startBeats < b.startBeats; });
            const auto grabbed = notes.front();
            // Taken in its body: the hand aims at the middle of the note's first step, away from the edge
            // that lengthens it.
            const auto at = grabbed.startBeats;
            const auto to = noteInSight(*view, hand->block, hand->track, at + 1.0, grabbed.pitch + 3);
            const auto from = noteInSight(*view, hand->block, hand->track, at, grabbed.pitch);
            if (!from.has_value() || !to.has_value())
                return check(false, "la note et sa place d'arrivée à l'écran");
            const auto depthBefore = depth();
            drag(*view, *from, *to, false, false, true);
            settle();
            check(notesOf() == 3, "trois notes, pas " + std::to_string(notesOf()));
            bool stayed = false;
            bool copied = false;
            for (const auto& note : rollNotes())
            {
                stayed = stayed || (note.id == grabbed.id && note.startBeats == grabbed.startBeats &&
                                    note.pitch == grabbed.pitch);
                copied =
                    copied || (note.id != grabbed.id && note.pitch == grabbed.pitch + 3 &&
                               std::abs(note.startBeats - grabbed.startBeats - 1.0) < 1e-9 &&
                               note.lengthBeats == grabbed.lengthBeats && note.velocity == grabbed.velocity);
            }
            check(stayed, "la note est restée à sa place");
            check(
                copied,
                "sa copie, même longueur et même vélocité, un temps plus loin et trois demi-tons plus haut");
            check(view->pickedNotes().size() == 1 && view->pickedNotes().front().note != grabbed.id,
                  "la copie est choisie");
            check(depth() == depthBefore + 1, "une entrée d'historique");
            static_cast<void>(bus_.undo());
            settle();
            check(notesOf() == 2, "Ctrl+Z la retire");

            // All the picked notes: Ctrl+A, then Maj + drag one of them.
            check(handKey(ctrl('a')) && view->pickedNotes().size() == 2, "Ctrl+A choisit les deux notes");
            const auto above = noteInSight(*view, hand->block, hand->track, at + 1.0, grabbed.pitch + 3);
            const auto again = noteInSight(*view, hand->block, hand->track, at, grabbed.pitch);
            if (!again.has_value() || !above.has_value())
                return check(false, "la note et sa place d'arrivée à l'écran, de nouveau");
            drag(*view, *again, *above, false, false, true);
            settle();
            check(notesOf() == 4, "les deux notes copiées : quatre notes, pas " + std::to_string(notesOf()));
            check(view->pickedNotes().size() == 2, "les deux copies choisies");
            check(depth() == depthBefore + 1, "une entrée d'historique");
            static_cast<void>(bus_.undo());
            settle();
            check(notesOf() == 2, "Ctrl+Z les retire");
        });

    // « Humaniser avec Proof »: Ctrl+H on the picked notes, one entry; « Avant » gives the
    // notes back, « Après » the trial again, « Refuser » the project to the byte; Ctrl+H, « Garder », one
    // entry.
    add("Gestes : Ctrl+H humanise les notes choisies, une entrée, dans les bornes ; « Avant », « Après », "
        "« Refuser » à l'octet ; « Garder » en une entrée",
        [this, canvas, hand, rollNotes, ctrl]
        {
            auto* view = canvas();
            if (view == nullptr || !view->rollOpen())
                return check(false, "le piano-roll est déplié");
            // The pattern, not the project: the trial puts the transport in PAT.
            const auto text = [this, hand]
            { return domain::json::write(state_.findPattern(hand->pattern)->toValue()); };
            const auto before = text();
            const auto notes = rollNotes();
            const auto depthBefore = depth();
            check(handKey(ctrl('a')) && view->pickedNotes().size() == notes.size(),
                  "Ctrl+A choisit les notes");
            check(handKey(ctrl('h')) && view->humanizing(), "Ctrl+H ouvre l'essai");
            settle();
            check(depth() == depthBefore + 1, "une entrée d'historique");
            const auto bps = state_.tempoAt(0.0) / 60.0;
            auto within = true;
            auto changed = false;
            for (const auto& now : rollNotes())
                for (const auto& was : notes)
                    if (now.id == was.id)
                    {
                        const auto ms = std::abs(now.startBeats - was.startBeats) / bps * 1000.0;
                        within = within && ms <= 20.0 + 1e-6 && std::abs(now.velocity - was.velocity) <= 12;
                        changed = changed || ms > 1e-6 || now.velocity != was.velocity;
                    }
            check(within, "20 ms et 12 de vélocité au plus");
            check(changed, "des notes ont bougé");
            const auto heard = text();
            // The narrow canvas of the checks, as a laptop's at 150 %: the roll's bar takes the header.
            const auto shown = view->humanizeFeelButton().getWidth() >= 60 &&
                               view->humanizeAmountButton().getWidth() >= 30 &&
                               view->humanizeToggleButton().getWidth() >= 60;
            check(shown,
                  "le rôle, l'ampleur, « Avant » sont à l'écran (" +
                      view->humanizeToggleButton().toString().toStdString() + ")");
            if (!shown)
            {
                // The trial refused, the transport back: the next steps start where they expect.
                static_cast<void>(handKey(juce::KeyPress{juce::KeyPress::escapeKey}));
                settle();
                if (clock_.isPlaying())
                    static_cast<void>(bus_.execute(std::make_unique<domain::TransportStop>()));
                press("SONG");
                return;
            }
            handClick(*view, view->humanizeToggleButton().getCentre());
            settle();
            check(text() == before, "« Avant » : les notes d'avant, à l'octet");
            handClick(*view, view->humanizeToggleButton().getCentre());
            settle();
            check(text() == heard, "« Après » : l'essai de nouveau");
            // The amount by a click and by the wheel, the role by its menu; rewritten,
            // one entry still.
            handClick(*view, view->humanizeAmountButton().getCentre());
            settle();
            const auto more = text();
            check(more != heard && depth() == depthBefore + 1, "un clic sur l'ampleur : rejoué, une entrée");
            wheel(*view, view->humanizeAmountButton().getCentre(), -0.5f);
            settle();
            const auto less = text();
            check(less != more && depth() == depthBefore + 1,
                  "la molette sur l'ampleur : rejoué, une entrée");
            parkPointer();
            handClick(*view, view->humanizeFeelButton().getCentre());
            settle();
            check(juce::Component::getCurrentlyModalComponent() != nullptr, "le menu des rôles est ouvert");
            chooseMenuItem("kick"); // tight, ±1.5 ms
            // The menu answers after it closes, a turn of the messages later.
            for (auto tries = 0; tries < 40 && text() == less; ++tries)
                juce::MessageManager::getInstance()->runDispatchLoopUntil(50);
            check(text() != less && depth() == depthBefore + 1,
                  "le rôle « kick » choisi : rejoué, une entrée");
            handClick(*view, view->humanizeRefuseButton().getCentre());
            settle();
            check(!view->humanizing() && text() == before && depth() == depthBefore,
                  "« Refuser » : le projet à l'octet, l'historique d'avant");
            check(handKey(ctrl('h')) && view->humanizing(), "Ctrl+H de nouveau");
            settle();
            handClick(*view, view->humanizeKeepButton().getCentre());
            settle();
            check(!view->humanizing() && depth() == depthBefore + 1, "« Garder » : une entrée");
            while (depth() > depthBefore && bus_.undo().ok())
                settle();
            check(text() == before, "Ctrl+Z la reprend, à l'octet");
            // Another entry during the trial closes it untouched: at « Avant », a
            // velocity set by the bus; the trial's entry is gone, the velocity stays.
            check(handKey(ctrl('a')) && handKey(ctrl('h')) && view->humanizing(),
                  "Ctrl+H une troisième fois");
            settle();
            handClick(*view, view->humanizeToggleButton().getCentre());
            settle();
            const auto picked = view->pickedNotes().front();
            check(bus_.execute(std::make_unique<domain::SetNoteVelocity>(picked.clip, picked.note, 33)).ok(),
                  "une vélocité changée par le bus pendant l'essai");
            settle();
            check(!view->humanizing(), "une autre entrée ferme l'essai");
            check(depth() == depthBefore + 1, "l'autre entrée seule dans l'historique");
            while (depth() > depthBefore && bus_.undo().ok())
                settle();
            check(text() == before, "Ctrl+Z la reprend, à l'octet, l'essai ne revient pas");
            // (docs/gestes.md): a right click on a note removes it, one entry.
            if (const auto all = rollNotes(); !all.empty())
            {
                const auto& first = all.front();
                const auto at =
                    noteInSight(*view, hand->block, hand->track, first.startBeats + 0.05, first.pitch);
                if (at.has_value())
                    handClick(*view, *at, juce::ModifierKeys{juce::ModifierKeys::rightButtonModifier});
                settle();
                check(rollNotes().size() + 1 == all.size() && depth() == depthBefore + 1,
                      "un clic droit sur une note la retire, une entrée");
                static_cast<void>(bus_.undo());
                settle();
                check(text() == before, "Ctrl+Z la remet");
            }
            if (clock_.isPlaying())
                static_cast<void>(bus_.execute(std::make_unique<domain::TransportStop>()));
            press("SONG");
            settle();
        });

    // The piano roll at the height of the canvas, on the 128 pitches by the
    // wheel, its keys sounding.
    add("Piano-roll : ouvert sur les notes du canal ; la molette en fait défiler les hauteurs",
        [this, canvas, hand]
        {
            auto* view = canvas();
            const auto* track = state_.findTrack(hand->track);
            if (view == nullptr || track == nullptr)
                return;
            const auto shown = view->rollPitches();
            check(shown.has_value(), "le piano-roll est déplié");
            if (!shown.has_value())
                return;
            note("hauteurs " + std::to_string(shown->first) + " à " + std::to_string(shown->second));
            check(shown->first <= track->channelPitch && track->channelPitch <= shown->second,
                  "la hauteur des notes est montrée");
            const auto key = view->rollKey(track->channelPitch);
            check(key.has_value(), "sa touche est à l'écran");
            if (!key.has_value())
                return;
            wheel(*view, *key + juce::Point<int>{view->getWidth() / 2, 0}, 0.5f);
            settle();
            const auto up = view->rollPitches();
            check(up.has_value() && up->second > shown->second &&
                      up->second - up->first == shown->second - shown->first,
                  "la molette monte les hauteurs : " +
                      (up.has_value() ? std::to_string(up->second) : std::string{"-"}));
            wheel(*view, *key + juce::Point<int>{view->getWidth() / 2, 0}, -0.5f);
            settle();
            check(view->rollPitches() == shown, "et les redescend");
        });

    add("Piano-roll : une touche tenue par la main sonne, relâchée se tait",
        [this, canvas, hand]
        {
            auto* view = canvas();
            const auto* track = state_.findTrack(hand->track);
            if (view == nullptr || track == nullptr || router_ == nullptr)
                return;
            const auto key = view->rollKey(track->channelPitch);
            check(key.has_value(), "la touche est à l'écran");
            if (!key.has_value())
                return;
            const auto before = router_->held();
            handMove(*view, *key);
            handMove(*view, *key, juce::ModifierKeys{juce::ModifierKeys::leftButtonModifier});
            check(router_->held() == before + 1, "la touche tenue joue une note");
            handMove(*view, *key);
            check(router_->held() == before, "relâchée, elle se tait");
        });

    // « Ajouter un canal » leaves the unfolded roll: its 20 px
    // go to the rows, and the roll's « Canal » menu offers the channel outside the
    // pattern.
    add("Piano-roll : déplié, pas de « Ajouter un canal » ; le menu « Canal » offre le canal hors du pattern",
        [this, canvas, hand]
        {
            auto* view = canvas();
            const auto* track = state_.findTrack(hand->track);
            if (view == nullptr || track == nullptr || !view->rollOpen())
                return check(false, "le piano-roll est déplié");
            // The pattern holds every channel of the project: one is made, for
            // the band to have something to offer, and taken back after.
            const auto depth = bus_.undoDepth();
            const auto pad = domain::TrackId::generate();
            static_cast<void>(bus_.execute(std::make_unique<domain::AddTrack>(pad, "Pad", 0.0)));
            settle();
            check(!view->addBandIn(hand->block).has_value(), "aucune bande « Ajouter un canal » sur le roll");
            const auto channels = view->rollChannels();
            check(std::find(channels.begin(), channels.end(), pad) != channels.end(),
                  "le canal hors du pattern est au menu « Canal »");
            while (bus_.undoDepth() > depth && bus_.undo().ok())
            {
            }
            settle();
            check(bus_.undoDepth() == depth, "le canal de l'étape est repris");
        });

    // The roll's « Canal » menu: the chevron after the
    // channel's name, in the row of tools; the channel chosen becomes the roll's;
    // « + Ajouter un canal au pattern… » puts one in the pattern. A channel « Pad »
    // is made for it (the pattern of these steps holds one), and taken back after.
    // These steps are here, not only in --verify-captures: they are gestures.
    struct Canal
    {
        domain::TrackId pad{};
        std::size_t depth{0};
        std::string before;
    };
    auto canal = std::make_shared<Canal>();
    const auto openChannelMenu = [this, canvas]
    {
        auto* view = canvas();
        const auto chevron = view != nullptr ? view->channelButtonBounds() : std::nullopt;
        check(chevron.has_value() && !chevron->isEmpty(), "le chevron du nom du canal est à l'écran");
        if (chevron.has_value())
        {
            parkPointer();
            handClick(*view, chevron->getCentre());
        }
    };
    const auto modalOpen = [] { return juce::Component::getCurrentlyModalComponent() != nullptr; };
    // The channel's item in the menu « Canal », by its name; empty when the menu does not list it.
    const auto channelItem = [this, canvas](domain::TrackId track)
    {
        auto* view = canvas();
        const auto* named = state_.findTrack(track);
        if (view == nullptr || named == nullptr)
            return juce::String{};
        const auto channels = view->rollChannels();
        return std::find(channels.begin(), channels.end(), track) == channels.end()
                   ? juce::String{}
                   : juce::String::fromUTF8(named->name.c_str());
    };

    add(
        "Piano-roll : le chevron du nom du canal ouvre le menu « Canal » (un canal « Pad » est fait)",
        [this, canvas, canal, openChannelMenu]
        {
            auto* view = canvas();
            if (view == nullptr || !view->rollOpen())
                return check(false, "le piano-roll est déplié");
            canal->depth = bus_.undoDepth();
            canal->before = domain::json::write(state_.toValue());
            canal->pad = domain::TrackId::generate();
            static_cast<void>(bus_.execute(std::make_unique<domain::AddTrack>(canal->pad, "Pad", 0.0)));
            settle();
            openChannelMenu();
        },
        modalOpen);

    // FL's menu: every channel of the rack, Main ticked (it has notes), Pad not; Pad
    // chosen takes the roll, its row opened by its first note only.
    add(
        "Piano-roll : le menu de FL liste tous les canaux du rack, Main coché, Pad non ; « Pad » choisi : le "
        "roll passe à Pad, sa barre et ses rangées à l'écran",
        [this, canvas, canal, hand, channelItem]
        {
            auto* view = canvas();
            if (view == nullptr)
                return;
            check(view->rollChannels().size() == state_.tracks().size(),
                  "les " + std::to_string(state_.tracks().size()) + " canaux du rack, pas " +
                      std::to_string(view->rollChannels().size()));
            check(view->rollChannelPlays(hand->track) && !view->rollChannelPlays(canal->pad),
                  "Main coché, Pad non");
            const auto item = channelItem(canal->pad);
            check(item.isNotEmpty(), "Pad est au menu");
            if (item.isNotEmpty())
                chooseMenuItem(item);
        },
        [canvas, canal]
        {
            auto* view = canvas();
            return view != nullptr && view->rollTrack() == canal->pad;
        });

    add("Piano-roll : sur Pad, la barre et les rangées de son roll sont à l'écran ensemble",
        [this, canvas]
        {
            auto* view = canvas();
            if (view == nullptr)
                return check(false, "la toile");
            settle();
            const auto chevron = view->channelButtonBounds();
            check(chevron.has_value() && !chevron->isEmpty() && view->getLocalBounds().contains(*chevron),
                  "la barre n'est pas vide, elle est à l'écran");
            const auto shown = view->rollPitches();
            const auto row =
                shown.has_value() ? view->rollKey((shown->first + shown->second) / 2) : std::nullopt;
            check(row.has_value(), "des rangées de Pad sont à l'écran");
        });

    add("Piano-roll : le chevron, une troisième fois", openChannelMenu, modalOpen);

    add(
        "Piano-roll : « Main » rechoisi : le roll revient à son canal",
        [this, hand, channelItem]
        {
            const auto item = channelItem(hand->track);
            check(item.isNotEmpty(), "Main est au menu");
            if (item.isNotEmpty())
                chooseMenuItem(item);
        },
        [canvas, hand]
        {
            auto* view = canvas();
            return view != nullptr && view->rollTrack() == hand->track;
        });

    add("Piano-roll : le canal « Pad » est repris, le projet rendu à l'octet, le roll sur Main",
        [this, canvas, canal, hand]
        {
            // The set-up did not happen: nothing to give back, and not the whole history.
            if (canal->before.empty())
                return check(false, "la mise en place du canal a eu lieu");
            while (bus_.undoDepth() > canal->depth && bus_.undo().ok())
            {
            }
            settle();
            check(bus_.undoDepth() == canal->depth, "l'historique est rendu");
            check(domain::json::write(state_.toValue()) == canal->before, "le projet est rendu à l'octet");
            auto* view = canvas();
            check(view != nullptr && view->rollOpen() && view->rollTrack() == hand->track,
                  "le piano-roll reste déplié sur Main");
        });

    // The « Canal » menu does not block the message thread: what it was opened on
    // can change before an item is chosen. A line put above
    // the roll's while it is open, the roll goes to the channel on the same line,
    // by its identifier, not to the line that took its rank.
    struct Moved
    {
        domain::TrackId pad{};
        domain::LaneId above{};
        std::size_t depth{0};
        std::string before;
        juce::String item;  // Pad's name in the menu « Canal », kept after Pad is undone
        bool placed{false}; // the Pad is in the pattern: the step that removes it may run
    };
    auto moved = std::make_shared<Moved>();
    // A channel « Pad » that the pattern holds, in one entry: the menu lists those. True when it is
    // done: a step that then undoes it must not run without it.
    const auto padInPattern = [this, hand](domain::TrackId pad)
    {
        std::vector<std::unique_ptr<domain::Command>> commands;
        commands.push_back(std::make_unique<domain::AddTrack>(pad, "Pad", 0.0));
        commands.push_back(
            std::make_unique<domain::AddPatternTrack>(hand->pattern, domain::ClipId::generate(), pad));
        domain::GroupOptions group{};
        group.label = "un canal Pad dans le pattern";
        const auto done = bus_.executeGroup(std::move(commands), group).ok();
        check(done, "un canal Pad dans le pattern");
        return done;
    };

    add(
        "Piano-roll : un canal « Pad » fait dans le pattern, le menu « Canal » ouvert",
        [this, canvas, moved, openChannelMenu, padInPattern]
        {
            auto* view = canvas();
            if (view == nullptr || !view->rollOpen())
                return check(false, "le piano-roll est déplié");
            moved->depth = bus_.undoDepth();
            moved->before = domain::json::write(state_.toValue());
            moved->pad = domain::TrackId::generate();
            padInPattern(moved->pad);
            settle();
            openChannelMenu();
        },
        modalOpen);

    add(
        "Piano-roll : une ligne neuve au rang 0 pendant que le menu est ouvert, « Pad » choisi : le roll "
        "est sur la même ligne",
        [this, canvas, moved, channelItem]
        {
            auto* view = canvas();
            if (view == nullptr)
                return check(false, "la toile");
            moved->above = domain::LaneId::generate();
            check(bus_.execute(std::make_unique<domain::CreateLane>(moved->above, "Dessus", 0)).ok(),
                  "une ligne au rang 0");
            settle();
            moved->item = channelItem(moved->pad);
            check(moved->item.isNotEmpty(), "Pad est au menu");
            if (moved->item.isNotEmpty())
                chooseMenuItem(moved->item);
        },
        [canvas, moved]
        {
            auto* view = canvas();
            return view != nullptr && view->rollTrack() == moved->pad;
        });

    add(
        "Piano-roll : le roll est sur la ligne de Main, pas sur celle qui a pris son rang ; le chevron",
        [this, canvas, moved, hand, openChannelMenu]
        {
            auto* view = canvas();
            if (view == nullptr)
                return check(false, "la toile");
            check(view->rollLane() == hand->lane, "la ligne du roll est celle de Main, par son identifiant");
            check(view->rollLane() != moved->above, "ce n'est pas la ligne neuve");
            openChannelMenu();
        },
        modalOpen);

    add(
        "Piano-roll : « Main » rechoisi : le roll revient à Main, la ligne neuve et Pad sont repris",
        [this, hand, channelItem]
        {
            const auto item = channelItem(hand->track);
            check(item.isNotEmpty(), "Main est au menu");
            if (item.isNotEmpty())
                chooseMenuItem(item);
        },
        [canvas, hand]
        {
            auto* view = canvas();
            return view != nullptr && view->rollTrack() == hand->track;
        });

    add(
        "Piano-roll : le projet rendu à l'octet, le roll sur Main ; un canal « Pad » fait, le menu ouvert",
        [this, canvas, moved, hand, openChannelMenu, channelItem, padInPattern]
        {
            auto* view = canvas();
            check(view != nullptr && view->rollOpen() && view->rollTrack() == hand->track,
                  "le roll est sur Main");
            if (moved->before.empty())
                return check(false, "la mise en place a eu lieu");
            while (bus_.undoDepth() > moved->depth && bus_.undo().ok())
            {
            }
            settle();
            check(domain::json::write(state_.toValue()) == moved->before, "le projet est rendu à l'octet");
            moved->depth = bus_.undoDepth();
            moved->before = domain::json::write(state_.toValue());
            moved->pad = domain::TrackId::generate();
            moved->placed = padInPattern(moved->pad);
            settle();
            moved->item = channelItem(moved->pad);
            check(moved->item.isNotEmpty(), "Pad est au menu");
            openChannelMenu();
        },
        modalOpen);

    add(
        "Piano-roll : « Pad » retiré pendant que le menu est ouvert, puis choisi : rien ne s'ouvre",
        [this, moved]
        {
            // Without its set-up the step fails and undoes nothing: the Ctrl+Z is the gesture tried,
            // not a way to take back what an earlier step left. The menu is closed so that the
            // steps after it do not wait on it.
            if (!moved->placed || moved->item.isEmpty() || bus_.undoDepth() <= moved->depth)
            {
                juce::PopupMenu::dismissAllActiveMenus();
                return check(false, "la mise en place a eu lieu : « Pad » est dans le pattern et au menu");
            }
            check(bus_.undo().ok(), "Pad est retiré");
            settle();
            check(state_.findTrack(moved->pad) == nullptr, "Pad n'existe plus");
            chooseMenuItem(moved->item);
        },
        [] { return juce::Component::getCurrentlyModalComponent() == nullptr; });

    add("Piano-roll : le roll est resté sur Main, aucun canal absent n'a été ouvert",
        [this, canvas, moved, hand]
        {
            settle();
            auto* view = canvas();
            check(view != nullptr && view->rollOpen() && view->rollTrack() == hand->track,
                  "le roll est sur Main, un canal qui existe");
            check(bus_.undoDepth() == moved->depth, "l'historique est rendu");
            check(domain::json::write(state_.toValue()) == moved->before, "le projet est rendu à l'octet");
        });

    // The stack: the line's other channels, a strip each beside the unfolded roll; a click
    // on one passes it the roll. And point 6: another line, a strip too. A « Pad » with a note in the
    // pattern, a line « Autre » under it; taken back at the end.
    struct Stack
    {
        domain::TrackId pad{};
        domain::LaneId other{};
        std::size_t depth{0};
        int padPitch{60};
        double padBeats{2.0};
    };
    auto stack = std::make_shared<Stack>();
    // A click in a strip writes a hit: the double-click passes the
    // roll.
    add("Piano-roll : la pile — Pad, avec une note, est un liseré de 18 px ; un double-clic dessus lui passe "
        "le roll, un double-clic sur celui de Main le rend, sans rien écrire ; une autre ligne fait 18 px",
        [this, canvas, hand, stack, padInPattern]
        {
            auto* view = canvas();
            if (view == nullptr || !view->rollOpen() || view->rollTrack() != hand->track)
                return check(false, "le roll est déplié sur Main");
            stack->depth = depth();
            stack->pad = domain::TrackId::generate();
            if (!padInPattern(stack->pad))
                return;
            const auto* pattern = state_.findPattern(hand->pattern);
            const auto* row = pattern != nullptr ? pattern->findClipForTrack(stack->pad) : nullptr;
            if (row == nullptr)
                return check(false, "la rangée de Pad");
            // FL's menu ticks a channel by its notes, not by its row.
            check(!view->rollChannelPlays(stack->pad), "Pad, une rangée sans note, n'est pas coché au menu");
            domain::Note note{};
            note.id = domain::NoteId::generate();
            note.pitch = stack->padPitch;
            note.startBeats = stack->padBeats;
            note.lengthBeats = 0.5;
            check(bus_.execute(std::make_unique<domain::AddNote>(row->id, note)).ok(), "une note de Pad");
            check(view->rollChannelPlays(stack->pad), "Pad, avec une note, est coché au menu");
            stack->other = domain::LaneId::generate();
            check(bus_.execute(std::make_unique<domain::CreateLane>(stack->other, "Autre", 1)).ok(),
                  "une ligne « Autre » sous Main");
            settle();
            // The size chosen, not the token: a token changed must turn this red.
            constexpr int strip = 18;
            check(view->lineHeight(1) == strip,
                  "la ligne « Autre » fait " + std::to_string(view->lineHeight(1)) + " px, pas " +
                      std::to_string(strip));
            const auto padBand = view->bandIn(hand->block, stack->pad);
            check(padBand.has_value() && padBand->getHeight() == strip,
                  "le liseré de Pad fait " + std::to_string(padBand.has_value() ? padBand->getHeight() : 0) +
                      " px");
            // The strip spans its block, which the roll's zoom may carry past the edges: the hand aims at
            // the part on screen.
            const auto padSeen =
                padBand.has_value() ? padBand->getIntersection(view->timelineArea()) : juce::Rectangle<int>{};
            if (padSeen.isEmpty())
                return check(
                    false,
                    "le liseré de Pad est à l'écran (" +
                        (padBand.has_value() ? padBand->toString().toStdString() : std::string{"aucun"}) +
                        ", grille " + view->timelineArea().toString().toStdString() + ")");
            const auto written = depth();
            handDoubleClick(*view, padSeen.getCentre());
            settle();
            check(view->rollTrack() == stack->pad, "un double-clic sur le liseré passe le roll à Pad");
            const auto mainBand = view->bandIn(hand->block, hand->track);
            check(mainBand.has_value() && mainBand->getHeight() == strip, "Main est devenu un liseré");
            const auto mainSeen = mainBand.has_value() ? mainBand->getIntersection(view->timelineArea())
                                                       : juce::Rectangle<int>{};
            if (mainSeen.isEmpty())
                return check(false, "le liseré de Main est à l'écran");
            handDoubleClick(*view, mainSeen.getCentre());
            settle();
            check(view->rollTrack() == hand->track, "un double-clic sur le liseré de Main le lui rend");
            check(depth() == written, "les deux double-clics n'ont rien écrit");
        });

    // The wheel over the channel's name, as FL: the next channel with notes in the pattern.
    add("Piano-roll : la molette sur le nom du canal passe à Pad, qui a une note, puis revient à Main",
        [this, canvas, hand, stack]
        {
            auto* view = canvas();
            const auto name = view != nullptr ? view->channelButtonBounds() : std::nullopt;
            if (!name.has_value() || name->isEmpty())
                return check(false, "le nom du canal du roll est à l'écran");
            wheel(*view, name->getCentre(), -1.0f);
            settle();
            check(view->rollTrack() == stack->pad, "un cran : Pad");
            wheel(*view, name->getCentre(), -1.0f);
            settle();
            check(view->rollTrack() == hand->track, "un second : Main");
        });

    // FL's ghosts (Alt+V): the note of Pad drawn in outline in Main's roll, then not.
    add("Piano-roll : Alt+V cache la note de Pad en fantôme sous le roll de Main, un second Alt+V la rend",
        [this, canvas, hand, stack]
        {
            auto* view = canvas();
            const auto at =
                view != nullptr
                    ? view->notePointIn(hand->block, hand->track, stack->padBeats - 0.125, stack->padPitch)
                    : std::nullopt;
            if (!at.has_value() || !view->timelineArea().contains(*at))
                return check(false, "la place de la note de Pad est à l'écran dans le roll de Main");
            // Around the left edge of the outline: a few pixels each way.
            const auto around = juce::Rectangle<int>{at->x - 4, at->y - 4, 9, 9};
            const auto shot = [view, around] { return view->createComponentSnapshot(around, false, 1.0f); };
            const auto differ = [](const juce::Image& a, const juce::Image& b)
            {
                auto count = 0;
                for (auto y = 0; y < a.getHeight(); ++y)
                    for (auto x = 0; x < a.getWidth(); ++x)
                        count += a.getPixelAt(x, y) != b.getPixelAt(x, y) ? 1 : 0;
                return count;
            };
            const auto shown = shot();
            check(handKey(juce::KeyPress{'v', juce::ModifierKeys::altModifier, 0}), "Alt+V est pris");
            settle();
            const auto hidden = shot();
            check(differ(shown, hidden) > 0, "la note de Pad n'est plus dessinée sous le roll de Main");
            check(handKey(juce::KeyPress{'v', juce::ModifierKeys::altModifier, 0}), "un second Alt+V");
            settle();
            check(differ(shown, shot()) == 0, "elle est de nouveau dessinée");
            while (depth() > stack->depth && bus_.undo().ok())
                settle();
            check(depth() == stack->depth && state_.findTrack(stack->pad) == nullptr,
                  "Pad et la ligne « Autre » repris");
        });

    // The line of the transport at every width: a filet between two groups
    // is drawn only when something stands to its right; a window too narrow for
    // the next group used to leave one at the end of the line.
    add("Transport : à chaque largeur de la ligne, chaque filet a un contrôle ou les compteurs à sa droite",
        [this]
        {
            auto* transport = dynamic_cast<ui::TransportPanel*>(panel("transport"));
            if (transport == nullptr)
                return check(false, "le transport");
            const auto width = transport->getWidth();
            const auto height = transport->getHeight();
            auto orphans = 0;
            auto widest = 0;
            auto seen = 0;
            for (auto at = width; at >= 240; at -= 4)
            {
                transport->setSize(at, height);
                seen += static_cast<int>(transport->filets().size());
                for (std::size_t index = 0; index < transport->filets().size(); ++index)
                {
                    const auto x = transport->filets()[index];
                    // The first filet stands before the counters, drawn by the panel.
                    auto right = index == 0 && transport->tempoArea().getX() > x;
                    for (const auto* child : transport->getChildren())
                        right = right || (child->isVisible() && child->getX() >= x);
                    if (!right)
                    {
                        ++orphans;
                        widest = std::max(widest, at);
                    }
                }
            }
            transport->setSize(width, height);
            check(seen > 0, "des filets sont posés : " + std::to_string(seen));
            check(orphans == 0,
                  std::to_string(orphans) + " filets sans rien à leur droite, dès la largeur " +
                      std::to_string(widest));
        });

    // The menu « … » at the end of the line of the transport:
    // undo, redo, the computer's keyboard, its velocity and the count-in,
    // then what does not fit. The line is set to the window's minimum width, the hand opens
    // « … », « Métronome » is in it, « + Pattern » too once the line is narrower, and
    // « Métronome » chosen from it does what its button does.
    struct Narrow
    {
        int width{0};
        int height{0};
        bool metronome{false};
    };
    auto narrow = std::make_shared<Narrow>();
    const auto transportOf = [this] { return dynamic_cast<ui::TransportPanel*>(panel("transport")); };

    add(
        "Transport : « … » est toujours au bout de la ligne, Annuler, Rétablir, le clavier de l'ordinateur, "
        "sa vélocité et le décompte y sont ; à la largeur minimale, « Métronome » y passe, la main l'ouvre ; "
        "« + Pattern » plus étroit",
        [this, narrow, transportOf]
        {
            auto* transport = transportOf();
            if (transport == nullptr || live_ == nullptr)
                return check(false, "le transport et le jeu en direct");
            narrow->width = transport->getWidth();
            narrow->height = transport->getHeight();
            narrow->metronome = live_->metronome();
            // The velocity's item says the current value: « Vélocité : 100 vél. », a prefix.
            const auto has = [](const std::vector<std::string>& list, const char* wanted)
            {
                return std::any_of(list.begin(),
                                   list.end(),
                                   [wanted](const std::string& label)
                                   { return label.rfind(wanted, 0) == 0; });
            };
            const auto wide = transport->moreBounds();
            // Since the « ? », the click may go to « … » at the window's width; undo and redo
            // stay.
            check(transport->undoOnLine() && !wide.isEmpty() && transport->getLocalBounds().contains(wide),
                  "à la largeur de la fenêtre, Annuler et Rétablir sur la ligne, « … » à son bout");
            auto labels = transport->moreLabels();
            for (const auto* wanted :
                 {"Annuler", "Rétablir", "Clavier de l'ordinateur", "Vélocité : ", "Décompte"})
                check(has(labels, wanted), std::string{"« "} + wanted + " » est au menu");
            note(has(labels, "Métronome") ? "à cette largeur, « Métronome » est dans « … »"
                                          : "à cette largeur, « Métronome » est sur la ligne");
            const auto minimum = tokens_.integer("window.minimum.width");
            transport->setSize(minimum, narrow->height);
            check(!transport->lineComplete(),
                  "à la largeur minimale, des contrôles sont retirés de la ligne");
            const auto more = transport->moreBounds();
            check(!more.isEmpty() && transport->getLocalBounds().contains(more),
                  "« … » est au bout de la ligne, dans le panneau");
            labels = transport->moreLabels();
            check(has(labels, "Métronome"), "« Métronome » est au menu");
            const auto velocity =
                std::find_if(labels.begin(),
                             labels.end(),
                             [](const std::string& label) { return label.rfind("Vélocité", 0) == 0; });
            check(velocity != labels.end() && velocity->find("vél.") != std::string::npos &&
                      std::any_of(
                          velocity->begin(), velocity->end(), [](char c) { return c >= '0' && c <= '9'; }),
                  "la vélocité courante est dite dans l'article : « " +
                      (velocity != labels.end() ? *velocity : std::string{"-"}) + " »");
            // Narrower, « + Pattern » leaves the line too, and is in the menu.
            auto seen = 0;
            for (auto width = minimum; width >= minimum / 2 && seen == 0; width -= 4)
            {
                transport->setSize(width, narrow->height);
                if (has(transport->moreLabels(), "+ Pattern"))
                    seen = width;
            }
            check(seen > 0,
                  "« + Pattern » est au menu quand la ligne est plus étroite : " + std::to_string(seen));
            transport->setSize(minimum, narrow->height);
            if (!more.isEmpty())
            {
                parkPointer();
                handClick(*transport, more.getCentre());
            }
        },
        modalOpen);

    add(
        "Transport : « Métronome » choisi dans « … » : le clic du métronome change, comme avec son bouton",
        [this, narrow, transportOf]
        {
            auto* transport = transportOf();
            if (transport == nullptr || live_ == nullptr)
                return check(false, "le transport et le jeu en direct");
            const auto position = transport->morePosition("Métronome");
            check(position > 0, "« Métronome » est au menu");
            if (position > 0)
                chooseMenuItem(juce::String::fromUTF8(u8"Métronome"));
            else
                juce::PopupMenu::dismissAllActiveMenus(); // the steps after it are not played under a menu
        },
        [this, narrow] { return live_ != nullptr && live_->metronome() != narrow->metronome; },
        3000.0);

    add("Transport : la ligne rendue à sa largeur, Annuler et Rétablir de nouveau sur elle, le clic comme "
        "avant",
        [this, narrow, transportOf]
        {
            auto* transport = transportOf();
            if (transport == nullptr || live_ == nullptr)
                return check(false, "le transport et le jeu en direct");
            juce::PopupMenu::dismissAllActiveMenus();
            live_->setMetronome(narrow->metronome);
            if (narrow->width > 0)
                transport->setSize(narrow->width, narrow->height);
            check(transport->undoOnLine() && !transport->moreBounds().isEmpty(),
                  "Annuler et Rétablir de nouveau sur la ligne, « … » reste au bout");
            check(live_->metronome() == narrow->metronome, "le clic est rendu");
        });

    // Undo and redo left the line for « … »: chosen there, they do what
    // Ctrl+Z and Ctrl+Y do. A signature changed by the step is what they act on.
    struct Undoing
    {
        domain::TimeSignature before;
        domain::TimeSignature changed;
        std::size_t depth{0};
    };
    auto undoing = std::make_shared<Undoing>();
    const auto openMore = [this, transportOf]
    {
        auto* transport = transportOf();
        if (transport == nullptr)
            return check(false, "le transport");
        parkPointer();
        handClick(*transport, transport->moreBounds().getCentre());
    };
    add(
        "Transport : la main ouvre « … », la mesure vient d'être changée",
        [this, undoing, openMore]
        {
            juce::PopupMenu::dismissAllActiveMenus();
            undoing->before = state_.timeSignature();
            undoing->changed = undoing->before;
            undoing->changed.numerator = undoing->before.numerator == 3 ? 5 : 3;
            check(bus_.execute(std::make_unique<domain::SetTimeSignature>(undoing->changed)).ok(),
                  "la mesure passe à " + std::to_string(undoing->changed.numerator) + " temps");
            undoing->depth = bus_.undoDepth();
            openMore();
        },
        modalOpen);
    add(
        "Transport : « Annuler » choisi dans « … » rend la mesure d'avant, comme Ctrl+Z",
        [this, transportOf]
        {
            auto* transport = transportOf();
            const auto position = transport != nullptr ? transport->morePosition("Annuler") : 0;
            check(position > 0, "« Annuler » est au menu, actif");
            if (position > 0)
                chooseMenuItem("Annuler");
            else
                juce::PopupMenu::dismissAllActiveMenus();
        },
        [this, undoing] { return state_.timeSignature().numerator == undoing->before.numerator; },
        3000.0);
    add(
        "Transport : la main rouvre « … » après Annuler",
        [this, undoing, openMore]
        {
            check(bus_.undoDepth() + 1 == undoing->depth, "une entrée d'historique défaite");
            openMore();
        },
        modalOpen);
    add(
        "Transport : « Rétablir » choisi dans « … » refait la mesure changée, comme Ctrl+Y",
        [this, transportOf]
        {
            auto* transport = transportOf();
            const auto position = transport != nullptr ? transport->morePosition("Rétablir") : 0;
            check(position > 0, "« Rétablir » est au menu, actif");
            if (position > 0)
                chooseMenuItem(juce::String::fromUTF8(u8"Rétablir"));
            else
                juce::PopupMenu::dismissAllActiveMenus();
        },
        [this, undoing] { return state_.timeSignature().numerator == undoing->changed.numerator; },
        3000.0);
    add("Transport : la mesure d'avant rendue",
        [this, undoing]
        {
            juce::PopupMenu::dismissAllActiveMenus();
            check(bus_.undoDepth() == undoing->depth, "l'entrée refaite");
            while (bus_.undoDepth() >= undoing->depth && bus_.undo().ok())
            {
            }
            check(state_.timeSignature().numerator == undoing->before.numerator, "la mesure d'avant");
        });

    // The position in bars or in time: a click on it switches, kept on the machine.
    auto inSeconds = std::make_shared<bool>(false);
    add(
        "Transport : un clic sur la position la dit en temps (minutes, secondes, millièmes)",
        [this, transportOf, inSeconds]
        {
            auto* transport = transportOf();
            if (transport == nullptr || positionReadout_ == nullptr)
                return check(false, "le transport et le réglage de la position");
            *inSeconds = positionReadout_->inSeconds();
            if (*inSeconds)
                positionReadout_->setInSeconds(false);
            transport->repaint();
            parkPointer();
            handClick(*transport, transport->positionArea().getCentre());
        },
        [this, transportOf]
        {
            auto* transport = transportOf();
            return transport != nullptr && positionReadout_ != nullptr && positionReadout_->inSeconds() &&
                   transport->positionShown().containsChar(':');
        },
        3000.0);
    add(
        "Transport : un second clic la rend en mesures",
        [this, transportOf]
        {
            auto* transport = transportOf();
            if (transport == nullptr || positionReadout_ == nullptr)
                return check(false, "le transport et le réglage de la position");
            note("en temps : « " + transport->positionShown().toStdString() + " »");
            const auto shown = transport->positionShown();
            check(shown.matchesWildcard("*:??.???", false), "la forme m:ss.mmm");
            handClick(*transport, transport->positionArea().getCentre());
        },
        [this, transportOf]
        {
            auto* transport = transportOf();
            return transport != nullptr && positionReadout_ != nullptr && !positionReadout_->inSeconds() &&
                   !transport->positionShown().containsChar(':');
        },
        3000.0);
    add("Transport : le réglage de la position rendu",
        [this, transportOf, inSeconds]
        {
            auto* transport = transportOf();
            if (transport == nullptr || positionReadout_ == nullptr)
                return check(false, "le transport et le réglage de la position");
            note("en mesures : « " + transport->positionShown().toStdString() + " »");
            positionReadout_->setInSeconds(*inSeconds);
            transport->repaint();
        });

    // The scale the roll lights. The « Gamme » menu
    // opened by the hand, its items chosen by position: the Direction's, none,
    // then the twenty-four from « do majeur ».
    auto scaleDepth = std::make_shared<std::size_t>(0);
    const auto openScaleMenu = [this, canvas, scaleDepth]
    {
        *scaleDepth = bus_.undoDepth();
        auto* view = canvas();
        const auto button = view != nullptr ? view->scaleButtonBounds() : std::nullopt;
        check(button.has_value(), "le bouton « Gamme » est à l'écran");
        if (button.has_value())
        {
            parkPointer();
            handClick(*view, button->getCentre());
        }
    };
    add("Piano-roll : « Gamme » ouvert par la main", openScaleMenu, modalOpen);

    add(
        "Piano-roll : « ré mineur » choisi au menu, gardé pour la machine",
        [this]
        {
            chooseMenuItem(juce::String::fromUTF8(
                ui::rollScale::keyLabel(domain::generation::Key{2, domain::generation::Mode::minor})
                    .c_str()));
        },
        [this, canvas]
        {
            auto* view = canvas();
            return view != nullptr && view->scaleChoice().kind == ui::rollScale::Choice::Kind::custom &&
                   view->scaleChoice().key == domain::generation::Key{2, domain::generation::Mode::minor};
        });

    add("Piano-roll : le réglage de la machine vaut « 2:minor », et le projet n'a pas bougé",
        [this, scaleDepth]
        {
            check(rollScale_ != nullptr && rollScale_->choice() == "2:minor",
                  "ce que la machine a gardé : « " + (rollScale_ != nullptr ? rollScale_->choice() : "-") +
                      " »");
            check(bus_.undoDepth() == *scaleDepth, "aucune entrée d'historique");
        });

    // The roll unfolded, then zoomed out until the notes cannot be grabbed:
    // it stays unfolded, but it is no longer drawn, and what only
    // the drawn roll shows must go with it. Read on the drawing, not on a flag:
    // the name of a black key under the pointer, and the rows out of the scale.
    struct Zoomed
    {
        double beatWidth{0.0};
        int litAtRest{0};
    };
    auto zoomed = std::make_shared<Zoomed>();
    // How many pointer positions down the roll's keyboard have a black key lit.
    const auto litDown = [this, canvas]
    {
        auto* view = canvas();
        auto lit = 0;
        const auto column = view->rollKeysX();
        const auto area = view->timelineArea();
        for (auto y = area.getY(); y < area.getBottom(); y += 3)
        {
            handMove(*view, {column, y});
            lit += view->litBlackKey().has_value() ? 1 : 0;
        }
        handMove(*view, {area.getCentreX(), area.getCentreY()});
        return lit;
    };

    add("Piano-roll : le pointeur sur le clavier du roll déplié nomme les touches noires",
        [this, canvas, zoomed, litDown]
        {
            auto* view = canvas();
            if (view == nullptr || !view->rollOpen() || !view->notesGrabbable())
                return check(false, "le piano-roll est déplié, à l'échelle des notes");
            zoomed->beatWidth = view->beatWidth();
            zoomed->litAtRest = litDown();
            check(zoomed->litAtRest > 0,
                  "le pointeur le long du clavier allume des touches noires : " +
                      std::to_string(zoomed->litAtRest));
        });

    add("Piano-roll : dézoomé jusqu'aux blocs, le roll reste déplié mais le pointeur ne nomme aucune touche",
        [this, canvas, litDown]
        {
            auto* view = canvas();
            if (view == nullptr)
                return check(false, "la toile");
            for (auto step = 0; step < 200 && view->notesGrabbable(); ++step)
                view->zoomAround(view->timelineArea().getCentre(), 0.97);
            settle();
            check(!view->notesGrabbable(), "les notes ne se saisissent plus à cette échelle");
            check(view->rollOpen(), "le roll est toujours déplié (rien ne l'a replié)");
            check(litDown() == 0, "aucune touche noire nommée, le roll n'étant plus dessiné");
        });

    add("Piano-roll : dézoomé, les rangées hors gamme ne sont pas assombries dans le bloc",
        [this, canvas, hand]
        {
            auto* view = canvas();
            if (view == nullptr || view->notesGrabbable() || !view->rollOpen())
                return check(false, "le roll est déplié, les notes hors de portée");
            // The scale of the machine against none, read on the picture: the pixels of the grid
            // that differ, sampled over the timeline, every seventh.
            const auto chosen = view->scaleChoice();
            const auto differing = [this, view, &chosen]
            {
                ui::rollScale::Choice none;
                none.kind = ui::rollScale::Choice::Kind::none;
                view->chooseScale(none);
                settle();
                const auto without = view->createComponentSnapshot(view->getLocalBounds(), true, 1.0f);
                view->chooseScale(chosen);
                settle();
                const auto with = view->createComponentSnapshot(view->getLocalBounds(), true, 1.0f);
                const auto area = view->timelineArea();
                auto count = 0;
                for (auto y = area.getY(); y < area.getBottom(); y += 7)
                    for (auto x = area.getX(); x < area.getRight(); x += 7)
                        count += with.getPixelAt(x, y) != without.getPixelAt(x, y) ? 1 : 0;
                return count;
            };
            // Nothing may differ with the roll not drawn.
            const auto zoomedOut = differing();
            check(zoomedOut == 0,
                  "la gamme choisie ne change aucun pixel de la grille : " + std::to_string(zoomedOut));
            // The positive control: at the notes' scale the same reading does see the scale, or
            // the zero above would prove nothing. The next step frames the block again anyway.
            view->frameBlock(hand->block);
            settle();
            check(view->notesGrabbable(), "le zoom rendu au bloc, à l'échelle des notes");
            const auto zoomedIn = differing();
            check(zoomedIn > 0,
                  "à l'échelle des notes la même lecture voit la gamme : " + std::to_string(zoomedIn) +
                      " pixels qui changent");
        });

    add("Piano-roll : le zoom rendu au bloc, le roll de nouveau à l'échelle des notes",
        [this, canvas, hand, zoomed]
        {
            auto* view = canvas();
            if (view == nullptr)
                return check(false, "la toile");
            view->frameBlock(hand->block);
            settle();
            check(view->notesGrabbable() && view->rollOpen(), "à l'échelle des notes, le roll déplié");
            note("échelle de départ " + std::to_string(zoomed->beatWidth) + ", rendue " +
                 std::to_string(view->beatWidth()));
        });

    // The other channels' notes of the pattern, in outline under the roll's own
    // notes: drawn while the roll is shown, not once the zoom
    // has left the notes behind. Read on the drawing: a note added to a channel that
    // the pattern already holds changes nothing in the roll channel's band, where its
    // outline would be drawn, at the same pitch as one of the channel's own notes and
    // at a time where it has none.
    struct Ghost
    {
        std::size_t depth{0};
        std::string before;
        domain::ClipId padRow{};
        domain::Note padNote{};
    };
    auto ghost = std::make_shared<Ghost>();

    add("Piano-roll : dézoomé, la note d'un autre canal n'a pas de contour fantôme dans la bande du roll",
        [this, canvas, hand, ghost, rollNotes]
        {
            auto* view = canvas();
            const auto* pattern = state_.findPattern(hand->pattern);
            const auto notes = rollNotes();
            if (view == nullptr || pattern == nullptr || notes.empty() || !view->rollOpen() ||
                !view->notesGrabbable())
                return check(false, "le piano-roll est déplié, le pattern a une note");
            ghost->depth = bus_.undoDepth();
            ghost->before = domain::json::write(state_.toValue());

            // A channel « Pad » in the pattern, with one note far from the others: its band
            // is there before the note under test, and the layout does not move with it.
            const auto pad = domain::TrackId::generate();
            ghost->padRow = domain::ClipId::generate();
            const auto main = notes.front();
            domain::Note far{};
            far.id = domain::NoteId::generate();
            far.pitch = main.pitch;
            far.startBeats = 0.0;
            far.lengthBeats = 0.25;
            std::vector<std::unique_ptr<domain::Command>> commands;
            commands.push_back(std::make_unique<domain::AddTrack>(pad, "Pad", 0.0));
            commands.push_back(std::make_unique<domain::AddPatternTrack>(hand->pattern, ghost->padRow, pad));
            commands.push_back(std::make_unique<domain::AddNote>(ghost->padRow, far));
            domain::GroupOptions group{};
            group.label = "un canal Pad, une note";
            check(bus_.executeGroup(std::move(commands), group).ok(), "un canal Pad dans le pattern");
            settle();

            // The note under test: the pitch of one of the channel's notes, at a time
            // where the channel has none at that pitch, inside the pattern.
            auto free = -1.0;
            for (auto start = 0.5; start + 0.5 <= pattern->lengthBeats && free < 0.0; start += 0.25)
            {
                const auto clash = std::any_of(notes.begin(),
                                               notes.end(),
                                               [&](const domain::Note& own)
                                               {
                                                   return own.pitch == main.pitch &&
                                                          own.startBeats < start + 0.5 &&
                                                          own.startBeats + own.lengthBeats > start;
                                               });
                if (!clash)
                    free = start;
            }
            check(free >= 0.0, "un temps libre au pitch de la note de la bande");
            if (free < 0.0)
                return;
            ghost->padNote.id = domain::NoteId::generate();
            ghost->padNote.pitch = main.pitch;
            ghost->padNote.startBeats = free;
            ghost->padNote.lengthBeats = 0.5;

            for (auto step = 0; step < 200 && view->notesGrabbable(); ++step)
                view->zoomAround(view->timelineArea().getCentre(), 0.97);
            settle();
            check(!view->notesGrabbable() && view->rollOpen(), "dézoomé, le roll toujours déplié");
            const auto without = view->createComponentSnapshot(view->getLocalBounds(), true, 1.0f);
            check(bus_.execute(std::make_unique<domain::AddNote>(ghost->padRow, ghost->padNote)).ok(),
                  "la note du Pad, au pitch de la bande");
            settle();
            const auto with = view->createComponentSnapshot(view->getLocalBounds(), true, 1.0f);

            // Where the outline would be: the row of the channel's note at that pitch, the
            // columns of the Pad's note; the Pad's own band is elsewhere.
            const auto row = view->noteBoundsIn(hand->block, main.id);
            const auto padBounds = view->noteBoundsIn(hand->block, ghost->padNote.id);
            check(row.has_value() && padBounds.has_value(), "les deux notes sont dessinées");
            if (!row.has_value() || !padBounds.has_value())
                return;
            const auto box =
                juce::Rectangle<int>{padBounds->getX(), row->getY(), padBounds->getWidth(), row->getHeight()}
                    .getIntersection(view->timelineArea())
                    .getIntersection(with.getBounds());
            // The positive control: the Pad's note, in its own band, does change pixels between the
            // two pictures. The bounds above only say where it is, not that it is drawn.
            const auto padBox =
                padBounds->getIntersection(view->timelineArea()).getIntersection(with.getBounds());
            auto padChanged = 0;
            for (auto y = padBox.getY(); y < padBox.getBottom(); ++y)
                for (auto x = padBox.getX(); x < padBox.getRight(); ++x)
                    padChanged += with.getPixelAt(x, y) != without.getPixelAt(x, y) ? 1 : 0;
            check(padChanged > 0,
                  "la note du Pad est dessinée : des pixels changent dans sa bande, " +
                      std::to_string(padChanged) + " sur " +
                      std::to_string(padBox.getWidth() * padBox.getHeight()));
            check(!box.isEmpty() && !padBounds->intersects(box),
                  "la case de l'outline est à l'écran, hors du Pad");
            auto differing = 0;
            for (auto y = box.getY(); y < box.getBottom(); ++y)
                for (auto x = box.getX(); x < box.getRight(); ++x)
                    differing += with.getPixelAt(x, y) != without.getPixelAt(x, y) ? 1 : 0;
            check(differing == 0,
                  "aucun pixel ne change dans la bande du roll : " + std::to_string(differing) + " sur " +
                      std::to_string(box.getWidth() * box.getHeight()));
        });

    add("Piano-roll : le canal « Pad » repris, le zoom rendu au bloc, le roll de nouveau à l'échelle des "
        "notes",
        [this, canvas, hand, ghost]
        {
            auto* view = canvas();
            if (view == nullptr)
                return check(false, "la toile");
            if (ghost->before.empty())
                return check(false, "la mise en place a eu lieu");
            while (bus_.undoDepth() > ghost->depth && bus_.undo().ok())
            {
            }
            settle();
            check(domain::json::write(state_.toValue()) == ghost->before, "le projet est rendu à l'octet");
            view->frameBlock(hand->block);
            settle();
            check(view->notesGrabbable() && view->rollOpen(), "à l'échelle des notes, le roll déplié");
        });

    // A note picked, then the zoom left the notes behind: the choice stays, the drawing follows
    // notesGrabbable like the rest of the roll: in
    // the roll's style (the accent fill, a thick darker edge) at the notes' scale, plain fill of the
    // note's colour once the band is not a roll any more. Read on the picture, at a pixel just
    // inside the note's left edge, the same pixel before and after.
    add("Piano-roll : une note choisie, dézoomé : le choix reste, son dessin n'a plus le style du roll",
        [this, canvas, hand, rollNotes]
        {
            auto* view = canvas();
            const auto notes = rollNotes();
            if (view == nullptr || notes.empty() || !view->rollOpen() || !view->notesGrabbable())
                return check(false, "le piano-roll est déplié, à l'échelle des notes, le pattern a une note");
            // Read on the note's edge: filled alike, only the roll's has one.
            const auto plain = tokens_.colour("color.note.selected");
            const auto chosen = notes.front();

            const auto aim = noteInSight(
                *view, hand->block, hand->track, chosen.startBeats + gridStep / 8.0, chosen.pitch);
            check(aim.has_value(), "la note est à l'écran");
            if (!aim.has_value())
                return;
            handClick(*view, *aim);
            settle();
            parkPointer();
            check(view->pickedNotes().size() == 1 && view->pickedNotes().front().note == chosen.id,
                  "la note est choisie, seule");

            // On the note's middle row: a pixel of its edge (the first may be a line drawn over any
            // note), and one inside it.
            const auto pixelsOf =
                [this, view, hand, &chosen]() -> std::optional<std::pair<juce::Colour, juce::Colour>>
            {
                const auto rect = view->noteBoundsIn(hand->block, chosen.id);
                if (!rect.has_value() || rect->getWidth() < 2)
                    return std::nullopt;
                const auto inset = std::min(tokens_.integer("metric.canvas.noteSelectedStroke") + 1,
                                            std::max(1, rect->getWidth() / 2));
                const auto image = view->createComponentSnapshot(view->getLocalBounds(), true, 1.0f);
                return std::pair{image.getPixelAt(rect->getX() + 1, rect->getCentreY()),
                                 image.getPixelAt(rect->getX() + inset, rect->getCentreY())};
            };

            // The positive control: at the notes' scale the edge is the roll's, so that the reading
            // below can tell the two drawings apart.
            const auto before = pixelsOf();
            check(before.has_value() && before->first != plain && before->second == plain,
                  "à l'échelle des notes, la note choisie est au style du roll (son bord)");

            for (auto step = 0; step < 200 && view->notesGrabbable(); ++step)
                view->zoomAround(view->timelineArea().getCentre(), 0.97);
            settle();
            parkPointer();
            check(!view->notesGrabbable() && view->rollOpen(), "dézoomé, le roll toujours déplié");
            check(view->pickedNotes().size() == 1 && view->pickedNotes().front().note == chosen.id,
                  "le choix est resté");
            const auto after = pixelsOf();
            check(after.has_value() && after->first == plain && after->second == plain,
                  "dézoomé, la note choisie est pleine, de la couleur des notes choisies, sans ce bord");

            view->frameBlock(hand->block);
            settle();
            check(view->notesGrabbable() && view->rollOpen(),
                  "le zoom rendu au bloc, le roll à l'échelle des notes");
        });

    // What a state read would not prove: the rows really are drawn darker out of
    // the scale, and so are their white keys. B4 is a white key out of ré
    // mineur, A4 one in it: compared with nothing lit.
    add("Piano-roll : les rangées hors gamme sont assombries, celles de la gamme gardées, leurs touches "
        "aussi",
        [this, canvas, hand]
        {
            auto* view = canvas();
            if (view == nullptr || !view->rollOpen())
                return check(false, "le piano-roll est déplié");
            // A white key out of ré mineur (a si) and one in it (do, ré, mi, fa, sol or la),
            // whose middle is inside the grid. The roll is held to its minimum of 12 rows
            // the last row can be cut by the canvas (a musician scrolls). A key missing from the window, the
            // wheel scrolls the pitches until both are there.
            const auto find =
                [view](std::optional<juce::Point<int>>& out, std::optional<juce::Point<int>>& in)
            {
                out.reset();
                in.reset();
                const auto window = view->rollPitches();
                for (auto pitch = window.has_value() ? window->second : 0;
                     window.has_value() && pitch >= window->first;
                     --pitch)
                {
                    const auto degree = pitch % 12;
                    if (!out.has_value() && degree == 11)
                        out = view->rollKey(pitch);
                    if (!in.has_value() && (degree == 0 || degree == 2 || degree == 4 || degree == 5 ||
                                            degree == 7 || degree == 9))
                        in = view->rollKey(pitch);
                }
            };
            std::optional<juce::Point<int>> out;
            std::optional<juce::Point<int>> in;
            find(out, in);
            auto notches = 0;
            for (const auto delta : {0.1f, -0.1f})
            {
                for (auto step = 0; step < 24 && !(out.has_value() && in.has_value()); ++step)
                {
                    wheel(*view, view->timelineArea().getCentre(), delta);
                    ++notches;
                    find(out, in);
                }
            }
            if (notches > 0)
                note("la molette a fait défiler les hauteurs de " + std::to_string(notches) + " crans");
            const auto shown = view->rollPitches();
            if (shown.has_value())
            {
                // Which rows of the window the canvas really shows: the lowest is cut
                // when the roll, held to its minimum of 12, is taller than the canvas.
                auto lowest = shown->second + 1;
                auto highest = shown->first - 1;
                for (auto pitch = shown->first; pitch <= shown->second; ++pitch)
                {
                    if (view->rollKey(pitch).has_value())
                    {
                        lowest = std::min(lowest, pitch);
                        highest = std::max(highest, pitch);
                    }
                }
                note("fenêtre de " + std::to_string(shown->second - shown->first + 1) +
                     " rangées, rangées vues " + std::to_string(lowest) + " à " + std::to_string(highest) +
                     ", place pour " + std::to_string(view->rollRoomRows()) +
                     " rangées avant le minimum de douze");
            }
            if (shown.has_value())
                note("hauteurs " + std::to_string(shown->first) + " à " + std::to_string(shown->second) +
                     (out.has_value() ? " ; un si en y=" + std::to_string(out->y) : " ; pas de si") +
                     (in.has_value() ? " ; une touche de la gamme en y=" + std::to_string(in->y)
                                     : " ; pas de touche de la gamme"));
            check(out.has_value() && in.has_value(), "un si et une touche de la gamme sont à l'écran");
            if (!out.has_value() || !in.has_value())
                return;
            const auto shoot = [view](const ui::rollScale::Choice& choice)
            {
                view->chooseScale(choice);
                return view->createComponentSnapshot(view->getLocalBounds(), true, 1.0f);
            };
            const auto chosen = view->scaleChoice();
            ui::rollScale::Choice none;
            none.kind = ui::rollScale::Choice::Kind::none;
            const auto without = shoot(none);
            settle();
            const auto with = shoot(chosen);
            settle();
            // A column where the row out of the scale got darker and the row in it did not.
            auto darkened = false;
            for (auto x = in->x + 30; x < view->getWidth() - 40 && !darkened; x += 23)
                darkened = with.getPixelAt(x, out->y).getBrightness() <
                               without.getPixelAt(x, out->y).getBrightness() &&
                           with.getPixelAt(x, in->y) == without.getPixelAt(x, in->y);
            check(darkened, "la rangée d'un si est assombrie, celle d'une touche de la gamme ne l'est pas");
            // The keyboard says it as the grid does (no more dots): the white key of a
            // si veiled as its row, a key of the scale not.
            check(with.getPixelAt(out->x, out->y).getBrightness() <
                      without.getPixelAt(out->x, out->y).getBrightness(),
                  "la touche d'un si est voilée");
            check(with.getPixelAt(in->x, in->y) == without.getPixelAt(in->x, in->y),
                  "une touche de la gamme ne l'est pas");
            // A note on a row out of the scale keeps its colour: it is the one to be
            // seen. The scale is chosen to leave the first note's pitch out of it
            // (the semitone above a major's tonic is out of it).
            const auto* pattern = state_.findPattern(hand->pattern);
            const auto* clip = pattern != nullptr ? pattern->findClipForTrack(hand->track) : nullptr;
            check(clip != nullptr && !clip->notes.empty(), "le pattern a des notes");
            if (clip == nullptr || clip->notes.empty())
                return;
            const auto& note = clip->notes.front();
            ui::rollScale::Choice major;
            major.kind = ui::rollScale::Choice::Kind::custom;
            major.key =
                domain::generation::Key{((note.pitch - 1) % 12 + 12) % 12, domain::generation::Mode::major};
            // In its first step (noteInSight aims at the middle of the step at a beat): its
            // middle plus half a step was the line at the end of a one-step note.
            const auto at = noteInSight(*view, hand->block, hand->track, note.startBeats, note.pitch);
            check(at.has_value(), "la première note est à l'écran");
            if (!at.has_value())
                return;
            const auto plain = shoot(none);
            settle();
            const auto lit = shoot(major);
            settle();
            check(lit.getPixelAt(at->x, at->y) == plain.getPixelAt(at->x, at->y),
                  "la note hors gamme garde sa couleur");
            auto rowDarker = false;
            for (auto x = at->x + 40; x < view->getWidth() - 40 && !rowDarker; x += 23)
                rowDarker =
                    lit.getPixelAt(x, at->y).getBrightness() < plain.getPixelAt(x, at->y).getBrightness();
            check(rowDarker, "et sa rangée est assombrie à côté d'elle");
            view->chooseScale(chosen);
            settle();
        });

    // Ctrl + wheel over the keyboard: the rows taller, the pitch under the
    // pointer kept under it, the time's zoom untouched; then as they were.
    add("Piano-roll : Ctrl + molette sur le clavier, des rangées plus hautes puis rendues, la note sous la "
        "souris gardée",
        [this, canvas]
        {
            auto* view = canvas();
            const auto shown = view != nullptr ? view->rollPitches() : std::nullopt;
            if (!shown.has_value())
                return check(false, "le piano-roll est déplié");
            const auto pitch = (shown->first + shown->second) / 2;
            const auto key = view->rollKey(pitch);
            check(key.has_value(), "une touche du milieu est à l'écran");
            if (!key.has_value())
                return;
            const auto row = view->rollRowHeight();
            const auto beat = view->beatWidth();
            for (auto notch = 0; notch < 4; ++notch)
                wheel(*view, *key, 0.234375f, false, true);
            settle();
            check(view->rollRowHeight() == row + 4,
                  "quatre crans, quatre unités de plus : " + std::to_string(row) + " puis " +
                      std::to_string(view->rollRowHeight()));
            check(suiteSetting_ && suiteSetting_("roll.row") == std::to_string(row + 4),
                  "la machine garde la hauteur");
            const auto after = view->rollKey(pitch);
            check(after.has_value() && std::abs(after->y - key->y) < view->rollRowHeight(),
                  "la touche est restée sous la souris" +
                      (after.has_value()
                           ? " : y " + std::to_string(key->y) + " puis " + std::to_string(after->y)
                           : std::string{}));
            check(std::abs(view->beatWidth() - beat) < 1e-6, "le zoom du temps n'a pas bougé");
            for (auto notch = 0; notch < 4; ++notch)
                wheel(*view, *key, -0.234375f, false, true);
            settle();
            check(view->rollRowHeight() == row, "quatre crans en arrière, la hauteur d'avant");

            // A touchpad's small movements add up to a notch.
            for (auto movement = 0; movement < 4; ++movement)
                wheel(*view, *key, 0.05f, false, true);
            settle();
            check(view->rollRowHeight() == row, "quatre petits mouvements font moins d'un cran");
            for (auto movement = 0; movement < 5; ++movement)
                wheel(*view, *key, 0.05f, false, true);
            settle();
            check(view->rollRowHeight() == row + 1, "neuf petits mouvements, un cran : une unité");
            wheel(*view, *key, -0.234375f, false, true);
            settle();
            check(view->rollRowHeight() == row, "un cran en arrière, la hauteur d'avant");
        });

    // The velocities pulled by their top edge: taller, the roll's rows fewer, kept by the
    // machine; then as they were.
    add("Piano-roll : la vélocité tirée par son bord haut, plus haute puis rendue, gardée sur la machine",
        [this, canvas]
        {
            auto* view = canvas();
            const auto edge = view != nullptr ? view->velocityEdge() : std::nullopt;
            const auto shown = view != nullptr ? view->rollPitches() : std::nullopt;
            if (!edge.has_value() || !shown.has_value())
                return check(false, "le bord haut de la vélocité est à l'écran");
            const auto height = view->rollVelocityHeight();
            const auto rows = std::abs(shown->second - shown->first) + 1;
            const auto pull = 3 * view->rollRowHeight();
            handDrag(*view, edge->getCentre(), edge->getCentre().translated(0, -pull));
            settle();
            const auto taller = view->rollVelocityHeight();
            check(taller > height,
                  "plus haute : " + std::to_string(height) + " puis " + std::to_string(taller));
            const auto fewer = view->rollPitches();
            // Down to two octaves (an octave before): there the rows tighten, the count stays.
            check(fewer.has_value() && (rows <= 24 || std::abs(fewer->second - fewer->first) + 1 < rows),
                  "le roll a moins de rangées, ou ses deux octaves : " + std::to_string(rows) + " avant");
            check(suiteSetting_ && suiteSetting_("roll.velocity") == std::to_string(taller),
                  "la machine garde la hauteur");
            const auto back = view->velocityEdge();
            check(back.has_value(), "le bord est toujours à l'écran");
            if (back.has_value())
                handDrag(*view, back->getCentre(), back->getCentre().translated(0, taller - height));
            settle();
            check(view->rollVelocityHeight() == height, "tirée vers le bas, la hauteur d'avant");
        });

    // Zoomed out of the notes, the roll kept: the song's column of names comes
    // back, the keyboard's when zoomed in again.
    add("Piano-roll : dézoomé hors des notes, la colonne des noms revient ; rezoomé, celle du clavier",
        [this, canvas]
        {
            auto* view = canvas();
            const auto parts = view != nullptr ? view->rollParts() : std::nullopt;
            if (!parts.has_value() || !view->notesGrabbable())
                return check(false, "le piano-roll est déplié");
            const auto keys = view->laneColumnWidth();
            check(keys == tokens_.integer("metric.canvas.rollKeys"), "la colonne est celle du clavier");
            const auto beat = view->beatWidth();
            const auto at = parts->rows.getCentre();
            auto notches = 0;
            for (; notches < 80 && view->notesGrabbable(); ++notches)
                wheel(*view, at, -0.1f, false, true);
            settle();
            check(view->rollOpen() && !view->notesGrabbable(),
                  "dézoomé en " + std::to_string(notches) + " crans, le piano-roll gardé, replié");
            check(view->laneColumnWidth() == tokens_.integer("metric.playlist.headerWidth"),
                  "la colonne des noms de la toile du morceau : " + std::to_string(view->laneColumnWidth()));
            view->zoomAround(at, beat / view->beatWidth()); // the wheel's zoom, back at once
            settle();
            check(view->notesGrabbable() && view->laneColumnWidth() == keys,
                  "rezoomé, le piano-roll et la colonne du clavier");
        });

    add("Piano-roll : « Gamme » de nouveau", openScaleMenu, modalOpen);

    add(
        "Piano-roll : « Aucune » choisi au menu",
        [this] { chooseMenuItem("Aucune"); },
        [this, canvas]
        {
            auto* view = canvas();
            return view != nullptr && view->scaleChoice().kind == ui::rollScale::Choice::Kind::none;
        });

    add("Piano-roll : « Gamme » une troisième fois", openScaleMenu, modalOpen);

    add(
        "Piano-roll : la tonalité de la Direction rendue, comme au départ",
        [this] { chooseMenuItem(juce::String::fromUTF8(u8"Tonalité de la Direction ("), true); },
        [this, canvas]
        {
            auto* view = canvas();
            return view != nullptr && view->scaleChoice().kind == ui::rollScale::Choice::Kind::direction;
        });

    add("Piano-roll : la machine a gardé la tonalité de la Direction",
        [this]
        { check(rollScale_ != nullptr && rollScale_->choice().empty(), "plus de gamme choisie à la main"); });

    add("Gestes : dans le piano-roll déplié, Ctrl+A choisit ses notes, Ctrl+C les copie, Ctrl+V les colle "
        "sous la main",
        [this, canvas, hand, notesOf, ctrl]
        {
            auto* view = canvas();
            const auto* track = state_.findTrack(hand->track);
            if (view == nullptr || track == nullptr)
                return;
            check(handKey(ctrl('a')), "Ctrl+A est pris");
            check(view->pickedNotes().size() == 2,
                  "les deux notes choisies, pas " + std::to_string(view->pickedNotes().size()));
            check(handKey(ctrl('c')), "Ctrl+C est pris");
            const auto at = noteInSight(*view, hand->block, hand->track, 2.0, track->channelPitch + 3);
            if (!at.has_value())
                return;
            handMove(*view, *at);
            check(handKey(ctrl('v')), "Ctrl+V est pris");
            settle();
            check(notesOf() == 4, "quatre notes, pas " + std::to_string(notesOf()));
        });

    add("Gestes : dans le piano-roll déplié, les notes choisies glissées ensemble par la main, en une entrée "
        "d'historique",
        [this, canvas, hand, notesOf, ctrl]
        {
            auto* view = canvas();
            if (view == nullptr)
                return;
            const auto* pattern = state_.findPattern(hand->pattern);
            const auto* row = pattern != nullptr ? pattern->findClipForTrack(hand->track) : nullptr;
            if (row == nullptr || row->notes.size() < 2)
                return;
            const auto before = row->notes;
            const auto first = *std::min_element(before.begin(),
                                                 before.end(),
                                                 [](const domain::Note& a, const domain::Note& b)
                                                 { return a.startBeats < b.startBeats; });
            check(handKey(ctrl('a')), "Ctrl+A est pris");
            // Taken at its start, as the step of one note does: its right end
            // is the grip that lengthens it.
            const auto to =
                noteInSight(*view, hand->block, hand->track, first.startBeats + 0.5, first.pitch + 1);
            const auto from = noteInSight(*view, hand->block, hand->track, first.startBeats, first.pitch);
            check(from.has_value() && to.has_value(),
                  "la première note et sa place d'arrivée sont à l'écran");
            if (!from.has_value() || !to.has_value())
                return;
            const auto depth = bus_.undoDepth();
            handDrag(*view, *from, *to);
            settle();
            check(notesOf() == before.size(),
                  "toujours " + std::to_string(before.size()) + " notes, pas " + std::to_string(notesOf()));
            const auto* again = state_.findPattern(hand->pattern);
            const auto* after = again != nullptr ? again->findClipForTrack(hand->track) : nullptr;
            if (after == nullptr)
                return;
            std::size_t moved = 0;
            for (const auto& was : before)
            {
                const auto now = std::find_if(after->notes.begin(),
                                              after->notes.end(),
                                              [&was](const domain::Note& n) { return n.id == was.id; });
                if (now != after->notes.end() && now->pitch == was.pitch + 1 &&
                    std::abs(now->startBeats - (was.startBeats + 0.5)) < 0.1)
                    ++moved;
            }
            check(moved == before.size(),
                  "les " + std::to_string(before.size()) +
                      " notes ont glissé d'un demi-temps et d'un demi-ton, " + std::to_string(moved) +
                      " seulement");
            check(bus_.undoDepth() == depth + 1, "un glisser, une entrée d'historique");
            // One Ctrl+Z puts them all back: the steps after find them where they were.
            while (bus_.undoDepth() > depth && bus_.undo().ok())
            {
            }
            check(bus_.undoDepth() == depth, "Ctrl+Z annule le glisser : l'historique d'avant");
            settle();
            const auto* undone = state_.findPattern(hand->pattern);
            const auto* back = undone != nullptr ? undone->findClipForTrack(hand->track) : nullptr;
            check(back != nullptr && back->notes == before, "les notes reviennent à leur place");
        });

    // Shift and the arrows on the picked notes, as
    // FL's; the arrows alone, up and down, kept. Played by the hand through the
    // window, each one entry; a step aside refused for all when one would leave.
    const auto movedBy = [](const std::vector<domain::Note>& before,
                            const std::vector<domain::Note>& after,
                            double beats,
                            int semitones)
    {
        std::size_t moved = 0;
        for (const auto& was : before)
        {
            const auto now = std::find_if(
                after.begin(), after.end(), [&was](const domain::Note& n) { return n.id == was.id; });
            if (now != after.end() && now->pitch == was.pitch + semitones &&
                std::abs(now->startBeats - (was.startBeats + beats)) < 1e-9 &&
                now->lengthBeats == was.lengthBeats)
                ++moved;
        }
        return moved;
    };
    const auto shifted = [](int code) { return juce::KeyPress{code, juce::ModifierKeys::shiftModifier, 0}; };

    add("Gestes : dans le piano-roll déplié, Maj + flèche droite décale les notes choisies d'un pas, Maj + "
        "flèche gauche les ramène, une entrée chacune ; la flèche droite seule n'y touche pas",
        [this, canvas, rollNotes, movedBy, shifted, ctrl]
        {
            auto* view = canvas();
            if (view == nullptr)
                return;
            check(handKey(ctrl('a')), "Ctrl+A est pris");
            const auto before = rollNotes();
            check(before.size() >= 2 && view->pickedNotes().size() == before.size(),
                  "toutes les notes choisies : " + std::to_string(view->pickedNotes().size()) + " sur " +
                      std::to_string(before.size()));
            const auto bytes = domain::json::write(state_.toValue());
            const auto depth = bus_.undoDepth();

            check(handKey(shifted(juce::KeyPress::rightKey)), "Maj + flèche droite est prise");
            settle();
            const auto right = movedBy(before, rollNotes(), gridStep, 0);
            check(right == before.size(),
                  "chaque note un pas plus tard, à sa hauteur : " + std::to_string(right) + " sur " +
                      std::to_string(before.size()));
            check(bus_.undoDepth() == depth + 1, "une entrée d'historique");

            check(handKey(shifted(juce::KeyPress::leftKey)), "Maj + flèche gauche est prise");
            settle();
            check(movedBy(before, rollNotes(), 0.0, 0) == before.size(), "Maj + flèche gauche les ramène");
            check(bus_.undoDepth() == depth + 2, "une entrée de plus");

            static_cast<void>(handKey(juce::KeyPress{juce::KeyPress::rightKey}));
            settle();
            check(movedBy(before, rollNotes(), 0.0, 0) == before.size() && bus_.undoDepth() == depth + 2,
                  "la flèche droite seule : aucune note n'a bougé, aucune entrée");

            for (int entry = 0; entry < 2 + 4 && bus_.undoDepth() > depth; ++entry)
                key(ctrl('z'));
            settle();
            check(domain::json::write(state_.toValue()) == bytes, "deux Ctrl+Z : le projet à l'octet");
        });

    add("Gestes : dans le piano-roll déplié, Maj + flèche haut monte les notes choisies d'un demi-ton, la "
        "flèche haut seule aussi (gardée), Maj + flèche bas les redescend ; une entrée chacune",
        [this, canvas, rollNotes, movedBy, shifted, ctrl]
        {
            auto* view = canvas();
            if (view == nullptr)
                return;
            check(handKey(ctrl('a')), "Ctrl+A est pris");
            const auto before = rollNotes();
            const auto bytes = domain::json::write(state_.toValue());
            const auto depth = bus_.undoDepth();

            check(handKey(shifted(juce::KeyPress::upKey)), "Maj + flèche haut est prise");
            settle();
            check(movedBy(before, rollNotes(), 0.0, 1) == before.size(),
                  "Maj + flèche haut : chaque note un demi-ton plus haut, à sa place");
            check(handKey(juce::KeyPress{juce::KeyPress::upKey}), "la flèche haut seule est prise");
            settle();
            check(movedBy(before, rollNotes(), 0.0, 2) == before.size(),
                  "la flèche haut seule : un demi-ton de plus, comme avant");
            check(bus_.undoDepth() == depth + 2, "deux entrées d'historique");

            for (int press = 0; press < 2; ++press)
                check(handKey(shifted(juce::KeyPress::downKey)), "Maj + flèche bas est prise");
            settle();
            check(movedBy(before, rollNotes(), 0.0, 0) == before.size(),
                  "deux Maj + flèche bas les redescendent");
            check(bus_.undoDepth() == depth + 4, "quatre entrées en tout");

            for (int entry = 0; entry < 4 + 4 && bus_.undoDepth() > depth; ++entry)
                key(ctrl('z'));
            settle();
            check(domain::json::write(state_.toValue()) == bytes, "quatre Ctrl+Z : le projet à l'octet");
        });

    add("Gestes : dans le piano-roll déplié, Maj + flèche gauche jusqu'au début du pattern ; une de plus : "
        "aucune note ne bouge, pas même celles qui le pourraient, aucune entrée",
        [this, canvas, rollNotes, movedBy, shifted, ctrl]
        {
            auto* view = canvas();
            if (view == nullptr)
                return;
            check(handKey(ctrl('a')), "Ctrl+A est pris");
            const auto before = rollNotes();
            if (before.size() < 2)
                return check(false, "deux notes au moins");
            const auto bytes = domain::json::write(state_.toValue());
            const auto depth = bus_.undoDepth();
            auto first = before.front().startBeats;
            auto last = before.front().startBeats;
            for (const auto& note : before)
            {
                first = std::min(first, note.startBeats);
                last = std::max(last, note.startBeats);
            }
            check(last > first, "des notes à des temps différents : la première retient les autres");
            const auto steps = static_cast<int>(std::floor(first / gridStep + 1e-9));
            for (int press = 0; press < steps; ++press)
                static_cast<void>(handKey(shifted(juce::KeyPress::leftKey)));
            settle();
            check(bus_.undoDepth() == depth + static_cast<std::size_t>(steps),
                  std::to_string(steps) + " pas vers le début, autant d'entrées");
            const auto atStart = rollNotes();
            check(movedBy(before, atStart, -gridStep * steps, 0) == before.size(),
                  "toutes décalées ensemble, la première au début du pattern");

            check(handKey(shifted(juce::KeyPress::leftKey)), "Maj + flèche gauche est prise");
            settle();
            check(movedBy(atStart, rollNotes(), 0.0, 0) == atStart.size(),
                  "une de plus : aucune note n'a bougé, pas même celles qui le pourraient");
            check(bus_.undoDepth() == depth + static_cast<std::size_t>(steps), "aucune entrée");

            for (int entry = 0; entry < steps + 4 && bus_.undoDepth() > depth; ++entry)
                key(ctrl('z'));
            settle();
            check(domain::json::write(state_.toValue()) == bytes, "le projet à l'octet");
        });

    // The bound of a step aside to the right, said
    // in docs/gestes.md: notes pushed past the end
    // of their pattern, the pattern follows them in the same entry; at the next
    // block on the line, one more step moves nothing. The last note lasts a beat:
    // a bound that grew with the pattern would let it creep past the next block.
    add("Gestes : dans le piano-roll déplié, Maj + flèche droite pousse les notes au-delà de la fin du "
        "pattern, "
        "qui les suit dans la même entrée ; au bloc suivant, une de plus ne bouge rien",
        [this, canvas, hand, rollNotes, movedBy, shifted, ctrl, patternRoom]
        {
            auto* view = canvas();
            const auto* block = state_.findPlacement(hand->block);
            const auto* pattern = state_.findPattern(hand->pattern);
            const auto* row = pattern != nullptr ? pattern->findClipForTrack(hand->track) : nullptr;
            const auto* track = state_.findTrack(hand->track);
            if (view == nullptr || block == nullptr || row == nullptr || track == nullptr)
                return check(false, "le bloc, son pattern et son canal");
            const auto bytes = domain::json::write(state_.toValue());
            const auto depth = bus_.undoDepth();
            const auto blockStart = block->startBeats;
            const auto lane = block->laneId;

            // Prepared by the bus, one entry: a block of the same pattern two bars on,
            // and a note of a beat that starts after every other one, its last note;
            // the pattern ends where it ends, as a hand would have left it.
            auto latest = 0.0;
            for (const auto& note : row->notes)
                latest = std::max(latest, note.startBeats);
            domain::Note last{};
            last.id = domain::NoteId::generate();
            last.pitch = track->channelPitch;
            last.startBeats = latest + gridStep;
            last.lengthBeats = 1.0;
            auto end =
                std::max(static_cast<double>(state_.beatsPerBar()), last.startBeats + last.lengthBeats);
            for (const auto& note : row->notes)
                end = std::max(end, note.startBeats + note.lengthBeats);
            std::vector<std::unique_ptr<domain::Command>> preparing;
            preparing.push_back(
                std::make_unique<domain::PlacePattern>(domain::PlacementId::generate(),
                                                       hand->pattern,
                                                       blockStart + 2.0 * state_.beatsPerBar(),
                                                       lane));
            preparing.push_back(std::make_unique<domain::AddNote>(row->id, last));
            preparing.push_back(std::make_unique<domain::SetPatternLength>(hand->pattern, end));
            domain::GroupOptions group{};
            group.label = "préparer la borne des flèches";
            check(bus_.executeGroup(std::move(preparing), group).ok(),
                  "un bloc deux mesures plus loin, une note d'un temps après toutes les autres");
            settle();

            check(handKey(ctrl('a')), "Ctrl+A est pris");
            const auto before = rollNotes();
            auto lastStart = 0.0;
            for (const auto& note : before)
                lastStart = std::max(lastStart, note.startBeats);
            check(std::abs(lastStart - last.startBeats) < 1e-9, "la note d'un temps est la dernière");
            // The group stops where the first of its notes reaches its pattern's room, the
            // shortest of its blocks': Ctrl+A picks the notes of the line's other patterns
            // too, each in the room of its own pattern.
            auto steps = std::numeric_limits<int>::max();
            for (const auto& one : view->pickedNotes())
            {
                const auto* clip = state_.findClip(one.clip);
                const auto* laid = state_.findPlacement(one.placement);
                if (clip == nullptr || laid == nullptr)
                    continue;
                for (const auto& note : clip->notes)
                    if (note.id == one.note)
                        steps = std::min(
                            steps,
                            static_cast<int>(std::floor(
                                (patternRoom(laid->patternId, note.startBeats) - gridStep - note.startBeats) /
                                    gridStep +
                                1e-9)));
            }
            check(steps > 1 && steps < std::numeric_limits<int>::max(),
                  "le groupe a de la place, et une limite : " + std::to_string(steps) + " pas");
            // No note picked, no bound: two billion presses froze the window.
            if (steps == std::numeric_limits<int>::max())
                steps = 0;
            const auto* preparedPattern = state_.findPattern(hand->pattern);
            const auto lengthBefore = preparedPattern != nullptr ? preparedPattern->lengthBeats : 0.0;
            const auto prepared = bus_.undoDepth();

            check(handKey(shifted(juce::KeyPress::rightKey)), "Maj + flèche droite est prise");
            settle();
            const auto* grown = state_.findPattern(hand->pattern);
            check(grown != nullptr && std::abs(grown->lengthBeats - (lengthBefore + gridStep)) < 1e-9,
                  "la fin du pattern suit sa dernière note : " +
                      std::to_string(grown != nullptr ? grown->lengthBeats : 0.0) + " temps");
            check(bus_.undoDepth() == prepared + 1, "dans la même entrée");

            for (int press = 1; press < steps; ++press)
                static_cast<void>(handKey(shifted(juce::KeyPress::rightKey)));
            settle();
            check(bus_.undoDepth() == prepared + static_cast<std::size_t>(steps),
                  std::to_string(steps) + " pas jusqu'au bloc suivant, autant d'entrées");
            const auto atBound = rollNotes();
            check(movedBy(before, atBound, gridStep * steps, 0) == before.size(),
                  "toutes décalées ensemble, la dernière un pas avant le bloc suivant");

            check(handKey(shifted(juce::KeyPress::rightKey)), "Maj + flèche droite est prise");
            settle();
            check(movedBy(atBound, rollNotes(), 0.0, 0) == atBound.size(),
                  "au bloc suivant, une de plus : aucune note n'a bougé");
            check(bus_.undoDepth() == prepared + static_cast<std::size_t>(steps), "aucune entrée");

            for (int entry = 0; entry < steps + 4 && bus_.undoDepth() > depth; ++entry)
                key(ctrl('z'));
            settle();
            check(domain::json::write(state_.toValue()) == bytes, "le projet à l'octet");
        });

    // Back to the view a step found: the time by Shift + wheel, the pitches by the wheel.
    const auto restoreView =
        [this](ui::CanvasPanel& view, double firstBeat, const std::optional<std::pair<int, int>>& pitches)
    {
        for (int notch = 0; notch < 400; ++notch)
        {
            const auto now = view.firstBeat();
            if (std::abs(now - firstBeat) < 1e-6)
                break;
            wheel(view, view.timelineArea().getCentre(), now > firstBeat ? 0.1f : -0.1f, true);
            if ((view.firstBeat() - firstBeat) * (now - firstBeat) <= 0.0)
                break;
        }
        for (int notch = 0; pitches.has_value() && notch < 128; ++notch)
        {
            const auto now = view.rollPitches();
            if (!now.has_value() || now->first == pitches->first)
                break;
            const auto key = view.rollKey((now->first + now->second) / 2);
            if (!key.has_value())
                break;
            wheel(view,
                  *key + juce::Point<int>{view.getWidth() / 2, 0},
                  now->first > pitches->first ? -0.1f : 0.1f);
            const auto after = view.rollPitches();
            if (!after.has_value() || (after->first - pitches->first) * (now->first - pitches->first) <= 0)
                break;
        }
    };

    // The same bound on the right half of a cut block:
    // it starts inside its pattern and has no length of its own, as
    // a cut leaves it. The last note, clicked in that half, goes up to the next
    // block on the line, counted in the pattern, and no further.
    add("Gestes : sur la moitié droite d'un bloc coupé, la note cliquée va jusqu'à la limite des blocs qui "
        "la montrent, la moitié gauche ne la limite pas ; une Maj + flèche droite de plus ne la bouge pas",
        [this, canvas, hand, rollNotes, shifted, restoreView, patternRoom]
        {
            auto* view = canvas();
            const auto* pattern = state_.findPattern(hand->pattern);
            const auto* row = pattern != nullptr ? pattern->findClipForTrack(hand->track) : nullptr;
            const auto* track = state_.findTrack(hand->track);
            const auto* block = state_.findPlacement(hand->block);
            if (view == nullptr || row == nullptr || track == nullptr || block == nullptr)
                return check(false, "le pattern, son canal et son bloc");
            const auto bytes = domain::json::write(state_.toValue());
            const auto depth = bus_.undoDepth();
            const auto lane = block->laneId;
            const auto bar = static_cast<double>(state_.beatsPerBar());
            // The view as the step finds it: the steps after it pick and drag through
            // the blocks in sight (Ctrl+A picks through the first one).
            const auto firstBeat = view->firstBeat();
            const auto pitches = view->rollPitches();

            // Prepared by the bus, one entry, past every block of the line: a block
            // cut two beats in (its left half with a length, its right half from
            // there and without one, as a cut leaves them), a block three bars
            // after the cut, and a note of a beat after every other one.
            auto lineEnd = 0.0;
            for (const auto& other : state_.arrangement())
                if (other.laneId == lane)
                    lineEnd = std::max(lineEnd, other.startBeats + state_.playedLength(other));
            const auto at = std::ceil(lineEnd / bar + 1.0) * bar;
            const auto cut = 2.0;
            const auto gap = 3.0 * bar;
            auto latest = 0.0;
            for (const auto& note : row->notes)
                latest = std::max(latest, note.startBeats);
            domain::Note last{};
            last.id = domain::NoteId::generate();
            last.pitch = track->channelPitch;
            last.startBeats = latest + gridStep;
            last.lengthBeats = 1.0;
            auto end = std::max(bar, last.startBeats + last.lengthBeats);
            for (const auto& note : row->notes)
                end = std::max(end, note.startBeats + note.lengthBeats);
            const auto right = domain::PlacementId::generate();
            std::vector<std::unique_ptr<domain::Command>> preparing;
            preparing.push_back(std::make_unique<domain::PlacePattern>(
                domain::PlacementId::generate(), hand->pattern, at, lane, 0.0, std::optional<double>{cut}));
            preparing.push_back(
                std::make_unique<domain::PlacePattern>(right, hand->pattern, at + cut, lane, cut));
            preparing.push_back(std::make_unique<domain::PlacePattern>(
                domain::PlacementId::generate(), hand->pattern, at + cut + gap, lane));
            preparing.push_back(std::make_unique<domain::AddNote>(row->id, last));
            preparing.push_back(std::make_unique<domain::SetPatternLength>(hand->pattern, end));
            domain::GroupOptions group{};
            group.label = "préparer un bloc coupé";
            check(
                bus_.executeGroup(std::move(preparing), group).ok(),
                "un bloc coupé, un bloc trois mesures après la coupe, une note d'un temps après les autres");
            settle();
            const auto prepared = bus_.undoDepth();

            // The note clicked where the right half draws it: it alone is picked.
            const auto aim = noteInSight(*view, right, hand->track, last.startBeats + gridStep, last.pitch);
            check(aim.has_value(), "la note d'un temps est à l'écran dans la moitié droite");
            if (!aim.has_value())
            {
                // What the step prepared goes back before it leaves.
                while (bus_.undoDepth() > depth && bus_.undo().ok())
                    settle();
                return;
            }
            handClick(*view, *aim);
            settle();
            const auto& picked = view->pickedNotes();
            check(picked.size() == 1 && picked.front().note == last.id && picked.front().placement == right,
                  "elle seule est choisie, dans la moitié droite");

            // The note's room is the shortest among the blocks that show it: the left half of
            // the cut does not show a note after the cut, so it does not limit it; the others of the
            // pattern's blocks that show it do. The room is read here, by the pure rule, from the
            // project, and the note goes to a step before it: past the end of the left half.
            const auto room = patternRoom(hand->pattern, last.startBeats);
            check(
                room > cut + gridStep,
                "la moitié gauche ne limite pas la note, qui peut aller au-delà de la coupe : la place est " +
                    std::to_string(room) + " pour la coupe à " + std::to_string(cut));
            const auto bound = room - gridStep;
            const auto steps = static_cast<int>(std::floor((bound - last.startBeats) / gridStep + 1e-9));
            const auto startOf = [&rollNotes, &last]
            {
                for (const auto& note : rollNotes())
                    if (note.id == last.id)
                        return note.startBeats;
                return -1.0;
            };
            for (int press = 0; press < steps; ++press)
                static_cast<void>(handKey(shifted(juce::KeyPress::rightKey)));
            settle();
            check(bus_.undoDepth() == prepared + static_cast<std::size_t>(steps),
                  std::to_string(steps) + " pas jusqu'à la fin de sa moitié, autant d'entrées");
            check(std::abs(startOf() - bound) < 1e-9,
                  "la note un pas avant la limite : au temps " + std::to_string(startOf()) +
                      " du pattern, pour " + std::to_string(bound));

            check(handKey(shifted(juce::KeyPress::rightKey)), "Maj + flèche droite est prise");
            settle();
            check(std::abs(startOf() - bound) < 1e-9 &&
                      bus_.undoDepth() == prepared + static_cast<std::size_t>(steps),
                  "à la limite, une de plus : la note ne bouge pas, aucune entrée");

            while (bus_.undoDepth() > depth && bus_.undo().ok())
            {
            }
            settle();
            check(domain::json::write(state_.toValue()) == bytes, "le projet à l'octet");

            restoreView(*view, firstBeat, pitches);
            note("la vue rendue : premier temps " + std::to_string(view->firstBeat()) + " pour " +
                 std::to_string(firstBeat));
        });

    // And on the left half of a cut: it has a
    // length of its own, so it ends where the cut is, not at the next block. Its
    // right half is gone (as a block whose right edge was pulled in), and the next
    // block is three bars on: a bound taken from the next block would let the note
    // go far past the cut. A note of the pattern clicked in that half goes up to a
    // step before the cut, and no further.
    add("Gestes : sur la moitié gauche d'un bloc coupé dont la droite est partie, la note cliquée va "
        "jusqu'à la coupe ; une Maj + flèche droite de plus ne la bouge pas",
        [this, canvas, hand, rollNotes, shifted, ctrl, restoreView]
        {
            auto* view = canvas();
            const auto* pattern = state_.findPattern(hand->pattern);
            const auto* row = pattern != nullptr ? pattern->findClipForTrack(hand->track) : nullptr;
            const auto* track = state_.findTrack(hand->track);
            const auto* block = state_.findPlacement(hand->block);
            if (view == nullptr || row == nullptr || track == nullptr || block == nullptr)
                return check(false, "le pattern, son canal et son bloc");
            const auto bytes = domain::json::write(state_.toValue());
            const auto depth = bus_.undoDepth();
            const auto lane = block->laneId;
            const auto bar = static_cast<double>(state_.beatsPerBar());
            const auto firstBeat = view->firstBeat();
            const auto pitches = view->rollPitches();

            // Prepared by the bus, one entry, past every block of the line: the left half
            // of a block cut two beats in (a length of its own), a block three bars after
            // the cut (it must not be the bound), and a note of a beat inside the left
            // half, a few semitones off the others.
            auto lineEnd = 0.0;
            for (const auto& other : state_.arrangement())
                if (other.laneId == lane)
                    lineEnd = std::max(lineEnd, other.startBeats + state_.playedLength(other));
            const auto at = std::ceil(lineEnd / bar + 1.0) * bar;
            const auto cut = 2.0;
            domain::Note inside{};
            inside.id = domain::NoteId::generate();
            inside.pitch = track->channelPitch + 3;
            inside.startBeats = 0.5;
            inside.lengthBeats = 1.0;
            const auto left = domain::PlacementId::generate();
            std::vector<std::unique_ptr<domain::Command>> preparing;
            preparing.push_back(std::make_unique<domain::PlacePattern>(
                left, hand->pattern, at, lane, 0.0, std::optional<double>{cut}));
            preparing.push_back(std::make_unique<domain::PlacePattern>(
                domain::PlacementId::generate(), hand->pattern, at + cut + 3.0 * bar, lane));
            preparing.push_back(std::make_unique<domain::AddNote>(row->id, inside));
            domain::GroupOptions group{};
            group.label = "préparer la moitié gauche d'un bloc coupé";
            check(bus_.executeGroup(std::move(preparing), group).ok(),
                  "une moitié gauche, un bloc trois mesures après la coupe, une note d'un temps dedans");
            settle();
            const auto prepared = bus_.undoDepth();

            const auto aim =
                noteInSight(*view, left, hand->track, inside.startBeats + gridStep, inside.pitch);
            check(aim.has_value(), "la note est à l'écran dans la moitié gauche");
            if (!aim.has_value())
            {
                // What the step prepared goes back before it leaves.
                while (bus_.undoDepth() > depth && bus_.undo().ok())
                    settle();
                return;
            }
            handClick(*view, *aim);
            settle();
            const auto& picked = view->pickedNotes();
            check(picked.size() == 1 && picked.front().note == inside.id && picked.front().placement == left,
                  "elle seule est choisie, dans la moitié gauche");

            // In the pattern, the left half ends at the cut: a step before it is the bound.
            const auto bound = cut - gridStep;
            const auto steps = static_cast<int>(std::floor((bound - inside.startBeats) / gridStep + 1e-9));
            const auto startOf = [&rollNotes, &inside]
            {
                for (const auto& note : rollNotes())
                    if (note.id == inside.id)
                        return note.startBeats;
                return -1.0;
            };
            for (int press = 0; press < steps; ++press)
                static_cast<void>(handKey(shifted(juce::KeyPress::rightKey)));
            settle();
            check(bus_.undoDepth() == prepared + static_cast<std::size_t>(steps),
                  std::to_string(steps) + " pas jusqu'à la coupe, autant d'entrées");
            check(std::abs(startOf() - bound) < 1e-9,
                  "la note un pas avant la coupe : au temps " + std::to_string(startOf()) +
                      " du pattern, pour " + std::to_string(bound));

            check(handKey(shifted(juce::KeyPress::rightKey)), "Maj + flèche droite est prise");
            settle();
            check(std::abs(startOf() - bound) < 1e-9 &&
                      bus_.undoDepth() == prepared + static_cast<std::size_t>(steps),
                  "à la coupe, une de plus : la note ne bouge pas, aucune entrée");

            for (int entry = 0; entry < steps + 4 && bus_.undoDepth() > depth; ++entry)
                key(ctrl('z'));
            settle();
            check(domain::json::write(state_.toValue()) == bytes, "le projet à l'octet");
            restoreView(*view, firstBeat, pitches);
        });

    // One limit for a note: the mouse's drag
    // takes the one of Shift + right, which does not grow from one gesture to the next, and a
    // pattern laid several times has the shortest of its blocks', whichever block the note was
    // picked through. A limit held by the pattern's own length would let a note creep: it
    // follows the note, and the next gesture finds more room.
    add("Gestes : le glisser d'une note à la souris s'arrête au bloc suivant, deux fois de suite",
        [this, canvas, hand, rollNotes, restoreView, patternRoom]
        {
            auto* view = canvas();
            const auto* pattern = state_.findPattern(hand->pattern);
            const auto* row = pattern != nullptr ? pattern->findClipForTrack(hand->track) : nullptr;
            const auto* track = state_.findTrack(hand->track);
            const auto lane = state_.laneIndex(hand->lane);
            if (view == nullptr || row == nullptr || track == nullptr || !lane)
                return check(false, "le pattern, son canal et sa ligne");
            const auto bytes = domain::json::write(state_.toValue());
            const auto depth = bus_.undoDepth();
            const auto bar = static_cast<double>(state_.beatsPerBar());
            const auto firstBeat = view->firstBeat();
            const auto pitches = view->rollPitches();

            // Prepared by the bus, one entry, past every block of the line: a block of the
            // pattern, whole (a block with a length of its own has a room that does not move),
            // another of it two bars on, and a note of a beat after every other, a few semitones
            // off them.
            auto lineEnd = 0.0;
            for (const auto& other : state_.arrangement())
                if (other.laneId == hand->lane)
                    lineEnd = std::max(lineEnd, other.startBeats + state_.playedLength(other));
            const auto blockStart = std::ceil(lineEnd / bar + 1.0) * bar;
            const auto whole = domain::PlacementId::generate();
            auto latest = 0.0;
            for (const auto& other : row->notes)
                latest = std::max(latest, other.startBeats);
            domain::Note last{};
            last.id = domain::NoteId::generate();
            last.pitch = track->channelPitch + 3;
            last.startBeats = latest + gridStep;
            last.lengthBeats = 1.0;
            auto end = std::max(bar, last.startBeats + last.lengthBeats);
            for (const auto& other : row->notes)
                end = std::max(end, other.startBeats + other.lengthBeats);
            std::vector<std::unique_ptr<domain::Command>> preparing;
            preparing.push_back(
                std::make_unique<domain::PlacePattern>(whole, hand->pattern, blockStart, hand->lane));
            preparing.push_back(std::make_unique<domain::PlacePattern>(
                domain::PlacementId::generate(), hand->pattern, blockStart + 2.0 * bar, hand->lane));
            preparing.push_back(std::make_unique<domain::AddNote>(row->id, last));
            preparing.push_back(std::make_unique<domain::SetPatternLength>(hand->pattern, end));
            domain::GroupOptions group{};
            group.label = "préparer le glisser jusqu'au bloc suivant";
            check(bus_.executeGroup(std::move(preparing), group).ok(),
                  "un bloc entier, un autre deux mesures plus loin, une note");
            settle();

            // The pattern's room, as the rule says; the note stops a step before it.
            const auto room = patternRoom(hand->pattern, last.startBeats);
            const auto next = blockStart + room;
            const auto bound = room - gridStep;
            const auto startOf = [&rollNotes, &last]
            {
                for (const auto& note : rollNotes())
                    if (note.id == last.id)
                        return note.startBeats;
                return -1.0;
            };
            const auto dragTo = [this, view, hand, whole, &last, &lane](double beats) -> bool
            {
                auto now = last;
                for (const auto& note :
                     state_.findPattern(hand->pattern)->findClipForTrack(hand->track)->notes)
                    if (note.id == last.id)
                        now = note;
                const auto at =
                    noteInSight(*view, whole, hand->track, now.startBeats + gridStep / 8.0, now.pitch);
                if (!at.has_value())
                    return false;
                handDrag(*view, *at, {view->pointFor(static_cast<int>(lane.value()), beats).x, at->y});
                settle();
                return true;
            };

            // The hand takes the note and pulls it far past the next block; again, further.
            check(dragTo(next + 1.0), "la note est à l'écran, la main la tire au-delà du bloc suivant");
            check(std::abs(startOf() - bound) < 1e-9,
                  "elle s'arrête un pas avant le bloc suivant : au temps " + std::to_string(startOf()) +
                      " du pattern, pour " + std::to_string(bound));
            check(dragTo(next + 2.0), "la main la tire de nouveau, plus loin");
            check(std::abs(startOf() - bound) < 1e-9,
                  "elle n'a pas avancé : la limite n'a pas grandi avec la note : " +
                      std::to_string(startOf()));

            while (bus_.undoDepth() > depth && bus_.undo().ok())
            {
            }
            settle();
            check(domain::json::write(state_.toValue()) == bytes, "le projet à l'octet");
            restoreView(*view, firstBeat, pitches);
        });

    add("Gestes : un pattern posé deux fois refuse la même note par l'un ou l'autre bloc",
        [this, canvas, hand, rollNotes, shifted, restoreView]
        {
            auto* view = canvas();
            const auto* pattern = state_.findPattern(hand->pattern);
            const auto* row = pattern != nullptr ? pattern->findClipForTrack(hand->track) : nullptr;
            const auto* track = state_.findTrack(hand->track);
            const auto* block = state_.findPlacement(hand->block);
            if (view == nullptr || row == nullptr || track == nullptr || block == nullptr)
                return check(false, "le pattern, son canal et son bloc");
            const auto bytes = domain::json::write(state_.toValue());
            const auto depth = bus_.undoDepth();
            const auto lane = block->laneId;
            const auto bar = static_cast<double>(state_.beatsPerBar());
            const auto firstBeat = view->firstBeat();
            const auto pitches = view->rollPitches();
            const auto length = pattern->lengthBeats;

            // Prepared by the bus, one entry, past every block of the line: the pattern laid
            // twice, side by side, and a note of half a beat inside it, near its end, a few
            // semitones off the others. The first block's room is the pattern's length, the
            // second's all the line: the pattern's room is the shortest, the first's.
            auto lineEnd = 0.0;
            for (const auto& other : state_.arrangement())
                if (other.laneId == lane)
                    lineEnd = std::max(lineEnd, other.startBeats + state_.playedLength(other));
            const auto at = std::ceil(lineEnd / bar + 1.0) * bar;
            domain::Note last{};
            last.id = domain::NoteId::generate();
            last.pitch = track->channelPitch + 3;
            last.startBeats = length - 1.0;
            last.lengthBeats = 0.5;
            // Another note, clicked first: a note already picked keeps the block it was picked
            // through, and the click on it would not say which block asks.
            domain::Note other{};
            other.id = domain::NoteId::generate();
            other.pitch = track->channelPitch + 5;
            other.startBeats = 0.0;
            other.lengthBeats = 0.5;
            const auto first = domain::PlacementId::generate();
            const auto second = domain::PlacementId::generate();
            std::vector<std::unique_ptr<domain::Command>> preparing;
            preparing.push_back(std::make_unique<domain::PlacePattern>(first, hand->pattern, at, lane));
            preparing.push_back(
                std::make_unique<domain::PlacePattern>(second, hand->pattern, at + length, lane));
            preparing.push_back(std::make_unique<domain::AddNote>(row->id, last));
            preparing.push_back(std::make_unique<domain::AddNote>(row->id, other));
            domain::GroupOptions group{};
            group.label = "préparer un pattern posé deux fois";
            check(bus_.executeGroup(std::move(preparing), group).ok(),
                  "le pattern posé deux fois, côte à côte, une note près de sa fin");
            settle();
            const auto prepared = bus_.undoDepth();

            const auto bound = length - gridStep;
            const auto steps = static_cast<int>(std::floor((bound - last.startBeats) / gridStep + 1e-9));
            const auto startOf = [&rollNotes, &last]
            {
                for (const auto& note : rollNotes())
                    if (note.id == last.id)
                        return note.startBeats;
                return -1.0;
            };

            // The note picked through each block in turn: as far as the first block's room, no further.
            for (const auto& through : {second, first})
            {
                const auto elsewhere =
                    noteInSight(*view, through, hand->track, other.startBeats + gridStep, other.pitch);
                if (elsewhere.has_value())
                    handClick(*view, *elsewhere);
                settle();
                const auto aim =
                    noteInSight(*view, through, hand->track, last.startBeats + gridStep, last.pitch);
                check(aim.has_value(), "la note est à l'écran, dans le bloc choisi");
                if (!aim.has_value())
                    break;
                handClick(*view, *aim);
                settle();
                const auto& picked = view->pickedNotes();
                check(picked.size() == 1 && picked.front().note == last.id &&
                          picked.front().placement == through,
                      "elle seule est choisie, par ce bloc");
                for (int press = 0; press < steps; ++press)
                    static_cast<void>(handKey(shifted(juce::KeyPress::rightKey)));
                settle();
                check(std::abs(startOf() - bound) < 1e-9 &&
                          bus_.undoDepth() == prepared + static_cast<std::size_t>(steps),
                      std::to_string(steps) + " pas, un pas avant la fin du premier bloc : au temps " +
                          std::to_string(startOf()) + " pour " + std::to_string(bound));
                check(handKey(shifted(juce::KeyPress::rightKey)), "Maj + flèche droite est prise");
                settle();
                check(std::abs(startOf() - bound) < 1e-9 &&
                          bus_.undoDepth() == prepared + static_cast<std::size_t>(steps),
                      "une de plus : la note ne bouge pas, par l'un comme par l'autre bloc");
                // Back to where it was, for the other block.
                while (bus_.undoDepth() > prepared && bus_.undo().ok())
                {
                }
                settle();
            }

            while (bus_.undoDepth() > depth && bus_.undo().ok())
            {
            }
            settle();
            check(domain::json::write(state_.toValue()) == bytes, "le projet à l'octet");
            restoreView(*view, firstBeat, pitches);
        });

    // A note already past its limit: a pattern laid twice side by side, a
    // note written in the second block past the end of the first, which shows it too. The
    // drag does not take it back to the limit: it refuses to go further, and to the left it moves.
    add("Gestes : une note déjà au-delà de la limite d'un bloc qui la montre n'est pas ramenée par le "
        "glisser",
        [this, canvas, hand, rollNotes, restoreView]
        {
            auto* view = canvas();
            const auto* pattern = state_.findPattern(hand->pattern);
            const auto* row = pattern != nullptr ? pattern->findClipForTrack(hand->track) : nullptr;
            const auto* track = state_.findTrack(hand->track);
            const auto* block = state_.findPlacement(hand->block);
            const auto lane = state_.laneIndex(hand->lane);
            if (view == nullptr || row == nullptr || track == nullptr || block == nullptr || !lane)
                return check(false, "le pattern, son canal, son bloc et sa ligne");
            const auto bytes = domain::json::write(state_.toValue());
            const auto depth = bus_.undoDepth();
            const auto bar = static_cast<double>(state_.beatsPerBar());
            const auto length = pattern->lengthBeats;
            const auto firstBeat = view->firstBeat();
            const auto pitches = view->rollPitches();

            // Prepared by the bus, one entry, past every block of the line: the pattern laid twice, side
            // by side, and a note in the second block past the end of the first, which the pattern then
            // follows. The first block's room is its length, the note is past it.
            auto lineEnd = 0.0;
            for (const auto& other : state_.arrangement())
                if (other.laneId == hand->lane)
                    lineEnd = std::max(lineEnd, other.startBeats + state_.playedLength(other));
            const auto at = std::ceil(lineEnd / bar + 1.0) * bar;
            domain::Note beyond{};
            beyond.id = domain::NoteId::generate();
            beyond.pitch = track->channelPitch + 3;
            beyond.startBeats = length + 1.0;
            beyond.lengthBeats = 0.5;
            const auto first = domain::PlacementId::generate();
            const auto second = domain::PlacementId::generate();
            std::vector<std::unique_ptr<domain::Command>> preparing;
            preparing.push_back(std::make_unique<domain::PlacePattern>(first, hand->pattern, at, hand->lane));
            preparing.push_back(
                std::make_unique<domain::PlacePattern>(second, hand->pattern, at + length, hand->lane));
            preparing.push_back(std::make_unique<domain::AddNote>(row->id, beyond));
            preparing.push_back(std::make_unique<domain::SetPatternLength>(
                hand->pattern, beyond.startBeats + beyond.lengthBeats));
            domain::GroupOptions group{};
            group.label = "préparer une note au-delà de la limite";
            check(bus_.executeGroup(std::move(preparing), group).ok(),
                  "le pattern posé deux fois, une note du second bloc au-delà de la fin du premier");
            settle();

            const auto startOf = [&rollNotes, &beyond]
            {
                for (const auto& note : rollNotes())
                    if (note.id == beyond.id)
                        return note.startBeats;
                return -1.0;
            };
            // The hand takes the note a fraction of a step from its start (its right end is the
            // resize grip) and pulls it by a quarter of a beat.
            const auto pull = [this, view, hand, second, &beyond, &lane, &startOf](double quarters) -> bool
            {
                const auto from =
                    noteInSight(*view, second, hand->track, startOf() + gridStep / 8.0, beyond.pitch);
                if (!from.has_value())
                    return false;
                const auto beat = static_cast<int>(lane.value());
                const auto quarter = (view->pointFor(beat, 1.0).x - view->pointFor(beat, 0.0).x) / 4;
                handDrag(*view, *from, {from->x + static_cast<int>(quarters) * quarter, from->y});
                settle();
                return true;
            };

            const auto before = startOf();
            check(pull(1.0), "la main prend la note, au-delà de la limite, et la tire vers la droite");
            check(std::abs(startOf() - before) < 1e-9,
                  "elle n'est pas ramenée ni avancée : au temps " + std::to_string(startOf()) + " pour " +
                      std::to_string(before));
            check(pull(-2.0), "la main la tire vers la gauche");
            check(startOf() < before - 1e-9,
                  "vers la gauche elle bouge : au temps " + std::to_string(startOf()) + " pour " +
                      std::to_string(before));

            while (bus_.undoDepth() > depth && bus_.undo().ok())
            {
            }
            settle();
            check(domain::json::write(state_.toValue()) == bytes, "le projet à l'octet");
            restoreView(*view, firstBeat, pitches);
        });

    // A group with a note already past its limit:
    // the pattern laid twice side by side, a note inside the first block's room and one written in
    // the second block past its end. Picked together, Shift + right and the drag move the group, the
    // note past follows and the gap is kept, until the note inside reaches its limit; with only the
    // note past picked, nothing goes to the right.
    const auto groupStep = [this, canvas, hand, rollNotes, shifted, restoreView](int mode)
    {
        {
            auto* view = canvas();
            const auto* pattern = state_.findPattern(hand->pattern);
            const auto* row = pattern != nullptr ? pattern->findClipForTrack(hand->track) : nullptr;
            const auto* track = state_.findTrack(hand->track);
            const auto* block = state_.findPlacement(hand->block);
            const auto lane = state_.laneIndex(hand->lane);
            if (view == nullptr || row == nullptr || track == nullptr || block == nullptr || !lane)
                return check(false, "le pattern, son canal, son bloc et sa ligne");
            const auto bytes = domain::json::write(state_.toValue());
            const auto depth = bus_.undoDepth();
            const auto lineId = block->laneId;
            const auto bar = static_cast<double>(state_.beatsPerBar());
            const auto length = pattern->lengthBeats;
            const auto firstBeat = view->firstBeat();
            const auto pitches = view->rollPitches();

            // Prepared by the bus, one entry, past every block of the line.
            auto lineEnd = 0.0;
            for (const auto& other : state_.arrangement())
                if (other.laneId == lineId)
                    lineEnd = std::max(lineEnd, other.startBeats + state_.playedLength(other));
            const auto at = std::ceil(lineEnd / bar + 1.0) * bar;
            domain::Note inside{};
            inside.id = domain::NoteId::generate();
            inside.pitch = track->channelPitch + 3;
            inside.startBeats = length - 1.0;
            inside.lengthBeats = 0.5;
            domain::Note beyond{};
            beyond.id = domain::NoteId::generate();
            beyond.pitch = track->channelPitch + 5;
            beyond.startBeats = length + 1.0;
            beyond.lengthBeats = 0.5;
            const auto first = domain::PlacementId::generate();
            const auto second = domain::PlacementId::generate();
            std::vector<std::unique_ptr<domain::Command>> preparing;
            preparing.push_back(std::make_unique<domain::PlacePattern>(first, hand->pattern, at, lineId));
            preparing.push_back(
                std::make_unique<domain::PlacePattern>(second, hand->pattern, at + length, lineId));
            preparing.push_back(std::make_unique<domain::AddNote>(row->id, inside));
            preparing.push_back(std::make_unique<domain::AddNote>(row->id, beyond));
            preparing.push_back(std::make_unique<domain::SetPatternLength>(
                hand->pattern, beyond.startBeats + beyond.lengthBeats));
            domain::GroupOptions group{};
            group.label = "préparer un groupe avec une note au-delà";
            check(bus_.executeGroup(std::move(preparing), group).ok(),
                  "le pattern posé deux fois, une note dedans, une au-delà de la fin du premier bloc");
            settle();
            const auto prepared = bus_.undoDepth();

            const auto startOf = [&rollNotes](const domain::Note& note)
            {
                for (const auto& one : rollNotes())
                    if (one.id == note.id)
                        return one.startBeats;
                return -1.0;
            };
            const auto pick = [this, view, hand, second, &startOf](const domain::Note& note, bool add) -> bool
            {
                const auto aim =
                    noteInSight(*view, second, hand->track, startOf(note) + gridStep / 8.0, note.pitch);
                if (!aim.has_value())
                    return false;
                // Ctrl + click: the canvas reads the modifiers of the event itself (drag builds it, as
                // the hand's cannot carry Ctrl); a click is a drag of no length.
                if (add)
                    drag(*view, *aim, *aim, true);
                else
                    handClick(*view, *aim);
                settle();
                return true;
            };
            const auto reach =
                length - gridStep - inside.startBeats; // the room of the first block: its length
            const auto steps = static_cast<int>(std::floor(reach / gridStep + 1e-9));
            const auto gap = beyond.startBeats - inside.startBeats;

            // Shift + right: the group goes, the note past follows, the gap kept, to the limit.
            if (mode == 0)
            {
                check(pick(inside, false) && pick(beyond, true),
                      "les deux notes sont à l'écran, choisies ensemble");
                check(view->pickedNotes().size() == 2,
                      "deux notes choisies : " + std::to_string(view->pickedNotes().size()));
                for (int press = 0; press < steps; ++press)
                    static_cast<void>(handKey(shifted(juce::KeyPress::rightKey)));
                settle();
                check(std::abs(startOf(inside) - (length - gridStep)) < 1e-9 &&
                          std::abs(startOf(beyond) - startOf(inside) - gap) < 1e-9 &&
                          bus_.undoDepth() == prepared + static_cast<std::size_t>(steps),
                      std::to_string(steps) + " pas : la note du dedans à sa limite (" +
                          std::to_string(startOf(inside)) +
                          "), celle d'au-delà derrière elle, l'écart gardé (" +
                          std::to_string(startOf(beyond) - startOf(inside)) + ")");
                check(handKey(shifted(juce::KeyPress::rightKey)), "Maj + flèche droite est prise");
                settle();
                check(std::abs(startOf(inside) - (length - gridStep)) < 1e-9 &&
                          bus_.undoDepth() == prepared + static_cast<std::size_t>(steps),
                      "à la limite, une de plus : le groupe ne bouge pas, aucune entrée");

                // The note past alone: nothing goes to the right.
                const auto movedTo = startOf(beyond);
                check(pick(beyond, false), "la note d'au-delà, seule");
                check(handKey(shifted(juce::KeyPress::rightKey)), "Maj + flèche droite est prise");
                settle();
                check(std::abs(startOf(beyond) - movedTo) < 1e-9 &&
                          bus_.undoDepth() == prepared + static_cast<std::size_t>(steps),
                      "toutes au-delà : rien ne bouge vers la droite, aucune entrée");
            }

            // The drag, by the note inside (1) or by the note past (2, the hand takes the one already
            // beyond its limit): pulled two beats to the right, the group stops where the note inside
            // reaches its limit and the one past goes with it, not taken back.
            if (mode != 0)
            {
                check(pick(inside, false) && pick(beyond, true),
                      "les deux notes sont à l'écran, choisies ensemble");
                check(view->pickedNotes().size() == 2,
                      "deux notes choisies : " + std::to_string(view->pickedNotes().size()));
                const auto b = static_cast<int>(lane.value());
                const auto beat = view->pointFor(b, 1.0).x - view->pointFor(b, 0.0).x;
                const auto& taken = mode == 2 ? beyond : inside;
                const auto grab =
                    noteInSight(*view, second, hand->track, startOf(taken) + gridStep / 8.0, taken.pitch);
                check(grab.has_value(),
                      mode == 2 ? "la note d'au-delà est à l'écran" : "la note du dedans est à l'écran");
                if (grab.has_value())
                {
                    handDrag(*view, *grab, {grab->x + 2 * beat, grab->y});
                    settle();
                }
                check(std::abs(startOf(inside) - (length - gridStep)) < 1e-9 &&
                          std::abs(startOf(beyond) - startOf(inside) - gap) < 1e-9,
                      "tiré, le groupe va à la limite de la note du dedans (" +
                          std::to_string(startOf(inside)) +
                          "), celle d'au-delà derrière elle, l'écart gardé (" +
                          std::to_string(startOf(beyond) - startOf(inside)) + ")");
            }

            while (bus_.undoDepth() > depth && bus_.undo().ok())
            {
            }
            settle();
            check(domain::json::write(state_.toValue()) == bytes, "le projet à l'octet");
            restoreView(*view, firstBeat, pitches);
        }
    };

    add("Gestes : un groupe dont une note est déjà au-delà de sa limite : Maj + flèche droite la fait "
        "suivre, "
        "jusqu'à la limite de la note du dedans ; la note d'au-delà seule ne bouge pas",
        [groupStep] { groupStep(0); });
    add("Gestes : le même groupe tiré à la main : la note d'au-delà suit, l'écart gardé",
        [groupStep] { groupStep(1); });
    add("Gestes : le même groupe tiré à la main par la note d'au-delà : le groupe avance jusqu'à la limite "
        "de "
        "celle du dedans",
        [groupStep] { groupStep(2); });

    // Ctrl+A on a block cut in two,
    // then Shift + right. A note written in the last sixteenth of the left half, before the cut, is already
    // past its limit (the half ends at the cut, a step takes it out): it follows. The note inside the
    // left half decides how far, and the one of the right half goes along, the gap kept. One more:
    // nothing moves.
    add("Gestes : Ctrl+A sur un bloc coupé, puis Maj + flèche droite : le groupe avance jusqu'à la limite de "
        "la note du dedans, celle déjà au-delà suit, une de plus ne bouge rien",
        [this, canvas, hand, rollNotes, shifted, ctrl, restoreView, patternRoom]
        {
            auto* view = canvas();
            const auto* pattern = state_.findPattern(hand->pattern);
            const auto* row = pattern != nullptr ? pattern->findClipForTrack(hand->track) : nullptr;
            const auto* track = state_.findTrack(hand->track);
            const auto* block = state_.findPlacement(hand->block);
            if (view == nullptr || row == nullptr || track == nullptr || block == nullptr)
                return check(false, "le pattern, son canal et son bloc");
            const auto bytes = domain::json::write(state_.toValue());
            const auto depth = bus_.undoDepth();
            const auto lane = block->laneId;
            const auto bar = static_cast<double>(state_.beatsPerBar());
            const auto firstBeat = view->firstBeat();
            const auto pitches = view->rollPitches();

            // Prepared by the bus, one entry, past every block of the line: a block cut two beats in
            // (left half with a length, right half from the cut), a block three bars on, and three
            // notes: one inside the left half, one in its last sixteenth (past its limit), one in the
            // right half.
            auto lineEnd = 0.0;
            for (const auto& other : state_.arrangement())
                if (other.laneId == lane)
                    lineEnd = std::max(lineEnd, other.startBeats + state_.playedLength(other));
            const auto at = std::ceil(lineEnd / bar + 1.0) * bar;
            const auto cut = 2.0;
            domain::Note inside{};
            inside.id = domain::NoteId::generate();
            inside.pitch = track->channelPitch + 3;
            inside.startBeats = 0.5;
            inside.lengthBeats = 0.25;
            domain::Note beyond{};
            beyond.id = domain::NoteId::generate();
            beyond.pitch = track->channelPitch + 5;
            beyond.startBeats = cut - gridStep / 2.0;
            beyond.lengthBeats = gridStep / 2.0;
            domain::Note right{};
            right.id = domain::NoteId::generate();
            right.pitch = track->channelPitch + 7;
            right.startBeats = cut + 1.0;
            right.lengthBeats = 0.5;
            auto end = std::max(bar, right.startBeats + right.lengthBeats);
            for (const auto& note : row->notes)
                end = std::max(end, note.startBeats + note.lengthBeats);
            std::vector<std::unique_ptr<domain::Command>> preparing;
            preparing.push_back(std::make_unique<domain::PlacePattern>(
                domain::PlacementId::generate(), hand->pattern, at, lane, 0.0, std::optional<double>{cut}));
            preparing.push_back(std::make_unique<domain::PlacePattern>(
                domain::PlacementId::generate(), hand->pattern, at + cut, lane, cut));
            preparing.push_back(std::make_unique<domain::PlacePattern>(
                domain::PlacementId::generate(), hand->pattern, at + cut + 3.0 * bar, lane));
            preparing.push_back(std::make_unique<domain::AddNote>(row->id, inside));
            preparing.push_back(std::make_unique<domain::AddNote>(row->id, beyond));
            preparing.push_back(std::make_unique<domain::AddNote>(row->id, right));
            preparing.push_back(std::make_unique<domain::SetPatternLength>(hand->pattern, end));
            domain::GroupOptions group{};
            group.label = "préparer un bloc coupé et trois notes";
            check(bus_.executeGroup(std::move(preparing), group).ok(),
                  "un bloc coupé, un bloc trois mesures après la coupe, trois notes");
            settle();
            const auto prepared = bus_.undoDepth();

            check(handKey(ctrl('a')), "Ctrl+A est pris");
            const auto before = rollNotes();
            // Each picked note has the room of its own pattern: the ones already past it follow, the
            // others give the number of steps, the least of them.
            auto steps = std::numeric_limits<int>::max();
            auto following = 0;
            for (const auto& one : view->pickedNotes())
            {
                const auto* clip = state_.findClip(one.clip);
                const auto* laid = state_.findPlacement(one.placement);
                if (clip == nullptr || laid == nullptr)
                    continue;
                for (const auto& note : clip->notes)
                    if (note.id == one.note)
                    {
                        const auto left =
                            patternRoom(laid->patternId, note.startBeats) - gridStep - note.startBeats;
                        if (left < -1e-9)
                            ++following;
                        else
                            steps = std::min(steps, static_cast<int>(std::floor(left / gridStep + 1e-9)));
                    }
            }
            check(following >= 1,
                  "la note du dernier seizième de la moitié gauche est déjà au-delà de sa limite : " +
                      std::to_string(following) + " au-delà");
            check(steps >= 1 && steps < std::numeric_limits<int>::max(),
                  "le groupe a de la place, et une limite : " + std::to_string(steps) + " pas");
            // No note picked, no bound: two billion presses froze the window.
            if (steps == std::numeric_limits<int>::max())
                steps = 0;
            const auto startIn = [](const std::vector<domain::Note>& notes, const domain::Note& note)
            {
                for (const auto& one : notes)
                    if (one.id == note.id)
                        return one.startBeats;
                return -1.0;
            };

            for (int press = 0; press < steps; ++press)
                static_cast<void>(handKey(shifted(juce::KeyPress::rightKey)));
            settle();
            const auto atBound = rollNotes();
            check(bus_.undoDepth() == prepared + static_cast<std::size_t>(steps),
                  std::to_string(steps) + " pas, autant d'entrées");
            auto together = 0;
            for (const auto& note : before)
                if (std::abs(startIn(atBound, note) - (note.startBeats + gridStep * steps)) < 1e-9)
                    ++together;
            check(together == static_cast<int>(before.size()),
                  "toutes les notes du pattern avancent ensemble, celle d'au-delà et celle de la moitié "
                  "droite avec : " +
                      std::to_string(together) + " sur " + std::to_string(before.size()));
            check(std::abs(startIn(atBound, beyond) - startIn(atBound, inside) -
                           (beyond.startBeats - inside.startBeats)) < 1e-9,
                  "l'écart entre la note du dedans et celle d'au-delà est gardé");

            check(handKey(shifted(juce::KeyPress::rightKey)), "Maj + flèche droite est prise");
            settle();
            const auto still = rollNotes();
            auto unmoved = 0;
            for (const auto& note : atBound)
                if (std::abs(startIn(still, note) - note.startBeats) < 1e-9)
                    ++unmoved;
            check(unmoved == static_cast<int>(atBound.size()) &&
                      bus_.undoDepth() == prepared + static_cast<std::size_t>(steps),
                  "à la limite, une de plus : aucune note ne bouge, aucune entrée");

            for (int entry = 0; entry < steps + 4 && bus_.undoDepth() > depth; ++entry)
                key(ctrl('z'));
            settle();
            check(domain::json::write(state_.toValue()) == bytes, "le projet à l'octet");
            restoreView(*view, firstBeat, pitches);
        });

    // While the computer's keyboard plays a track, the right arrow alone is its
    // octave's, and with Shift it is left to the notes. The keyboard's half by
    // real keys through Windows, read by Raw Input on the keyboard's thread, in
    // one go: Shift + right, then right alone, then up; the octave one up, not
    // two. The canvas's half by the hand through the window, and by the real keys
    // too. JUCE read the modifiers by GetAsyncKeyState, the state of now, when it
    // handled a key: an injected batch had let go of Shift by then (measured:
    // GetKeyState(VK_SHIFT) -127, GetAsyncKeyState 0), and the
    // notes did not move. (docs/correctifs/juce-modificateurs.patch, applied
    // to JUCE at configuration) reads them by GetKeyState in doKeyDown, doKeyUp
    // and doKeyChar: the state of the message queue as it was when the key was
    // posted. Shift is no longer lost on the way; the note below says it if it
    // is. Each run says what reached the canvas.
    struct RealArrows
    {
        std::vector<domain::Note> before;
        std::string bytes;
        std::size_t depth{0};
        int octave{0};
        bool sent{false};
        int seen{0};        // the octave last seen while waiting
        double seenAt{0.0}; // when it was last seen to change
    };
    auto real = std::make_shared<RealArrows>();

    add(
        "Gestes : en jouant au clavier, de vraies touches par Windows, la toile au premier plan : Maj + "
        "flèche "
        "droite, puis la flèche droite seule",
        [this, canvas, rollNotes, real, ctrl]
        {
            auto* view = canvas();
            real->sent = false;
            if (view == nullptr || live_ == nullptr)
                return check(false, "la toile et le jeu en direct");
            check(handKey(ctrl('a')), "Ctrl+A est pris");
            real->before = rollNotes();
            real->bytes = domain::json::write(state_.toValue());
            real->depth = bus_.undoDepth();
            live_->setKeyboardPlaying(true);
            check(live_->keyboardPlaying(), "le clavier de l'ordinateur joue");
            real->octave = live_->keys().octave();
            // Where Windows sends a key: the window in front, to its focused component.
            if (auto* peer = view->getPeer(); peer != nullptr && !windowInFront(*view))
                peer->toFront(true);
            view->grabKeyboardFocus();
            const auto front = windowInFront(*view);
            check(front, "la fenêtre de la toile est au premier plan");
            if (!front)
                return;
            // Last, the up arrow alone: no note and no octave for the keyboard, a
            // semitone for the picked notes if a real key reaches the canvas at all.
            real->seen = real->octave;
            real->seenAt = juce::Time::getMillisecondCounterHiRes();
            real->sent = pressReal({{scanLeftShift, false, true},
                                    {scanRightArrow, true, true},
                                    {scanRightArrow, true, false},
                                    {scanLeftShift, false, false},
                                    {scanRightArrow, true, true},
                                    {scanRightArrow, true, false},
                                    {scanUpArrow, true, true},
                                    {scanUpArrow, true, false}});
            check(real->sent, "Windows a pris les huit touches");
        },
        // The octave read once it no longer moves: a second right arrow taken as the
        // octave's must not be missed between the two.
        [this, real]
        {
            if (!real->sent || live_ == nullptr)
                return true;
            const auto now = juce::Time::getMillisecondCounterHiRes();
            if (live_->keys().octave() != real->seen)
            {
                real->seen = live_->keys().octave();
                real->seenAt = now;
            }
            return real->seen != real->octave && now - real->seenAt > settledMs;
        },
        3000.0);

    add("Gestes : la vraie Maj + flèche droite a laissé l'octave du jeu, la flèche droite seule l'a montée "
        "d'une ; tout rendu",
        [this, rollNotes, movedBy, real, ctrl]
        {
            if (!real->sent || live_ == nullptr)
                return check(false, "les touches sont parties");
            check(live_->keys().octave() == real->octave + 1,
                  "l'octave du jeu, une de plus et pas deux : " + std::to_string(live_->keys().octave()) +
                      " pour " + std::to_string(real->octave));
            // What reached the canvas: Shift + right moves the notes a step, up alone
            // raises them a semitone.
            const auto now = rollNotes();
            const auto count = real->before.size();
            if (movedBy(real->before, now, gridStep, 1) == count)
                note("la toile a reçu les vraies touches, Maj comprise : un pas de côté, un demi-ton");
            else if (movedBy(real->before, now, 0.0, 1) == count)
                note("la toile a reçu les vraies touches, mais Maj + flèche droite n'y a rien décalé : Maj "
                     "perdue en route");
            else if (movedBy(real->before, now, 0.0, 0) == count)
                note("aucune vraie touche n'a atteint la toile : ni Maj + flèche droite, ni la flèche haut");
            else
                note("la toile a reçu les vraies touches autrement : " +
                     std::to_string(bus_.undoDepth() - real->depth) + " entrées");
            live_->keys().setOctave(real->octave);
            for (int entry = 0; entry < 4 && bus_.undoDepth() > real->depth; ++entry)
                key(ctrl('z'));
            settle();
            check(domain::json::write(state_.toValue()) == real->bytes, "le projet à l'octet");
        });

    add("Gestes : en jouant au clavier, Maj + flèche droite par la main décale les notes d'un pas, en une "
        "entrée ; la flèche droite seule n'y touche pas",
        [this, canvas, rollNotes, movedBy, shifted, ctrl]
        {
            auto* view = canvas();
            if (view == nullptr || live_ == nullptr)
                return check(false, "la toile et le jeu en direct");
            check(live_->keyboardPlaying(), "le clavier de l'ordinateur joue toujours");
            check(handKey(ctrl('a')), "Ctrl+A est pris");
            const auto before = rollNotes();
            const auto bytes = domain::json::write(state_.toValue());
            const auto depth = bus_.undoDepth();

            check(handKey(shifted(juce::KeyPress::rightKey)), "Maj + flèche droite est prise");
            settle();
            const auto moved = movedBy(before, rollNotes(), gridStep, 0);
            check(moved == before.size(),
                  "chaque note un pas plus tard : " + std::to_string(moved) + " sur " +
                      std::to_string(before.size()));
            check(bus_.undoDepth() == depth + 1, "une entrée d'historique");
            const auto after = rollNotes();
            static_cast<void>(handKey(juce::KeyPress{juce::KeyPress::rightKey}));
            settle();
            check(movedBy(after, rollNotes(), 0.0, 0) == after.size() && bus_.undoDepth() == depth + 1,
                  "la flèche droite seule : aucune note n'a bougé, aucune entrée");

            live_->setKeyboardPlaying(false);
            for (int entry = 0; entry < 1 + 4 && bus_.undoDepth() > depth; ++entry)
                key(ctrl('z'));
            settle();
            check(domain::json::write(state_.toValue()) == bytes, "Ctrl+Z : le projet à l'octet");
        });

    // The hand on the edge of the note that ends last, the note under it at
    // every step, past the end of its pattern and of its block, which catch up only at the lift. Read in
    // the picture, not in the project: the project had the length all along, the drawing cut it.
    const auto stretchFollowsHand =
        [this, hand, ctrl](ui::CanvasPanel& view, const std::string& what, bool group)
    {
        const auto* pattern = state_.findPattern(hand->pattern);
        const auto* row = pattern != nullptr ? pattern->findClipForTrack(hand->track) : nullptr;
        if (row == nullptr || row->notes.empty())
            return check(false, "Main et ses notes");
        const auto grabbed =
            *std::max_element(row->notes.begin(),
                              row->notes.end(),
                              [](const domain::Note& a, const domain::Note& b)
                              { return a.startBeats + a.lengthBeats < b.startBeats + b.lengthBeats; });
        const auto end = grabbed.startBeats + grabbed.lengthBeats;
        const auto past = std::max(end, pattern->lengthBeats);
        const auto point = [&view, &grabbed, hand](double beats)
        { return view.notePointIn(hand->block, hand->track, beats, grabbed.pitch); };

        const auto sight = noteInSight(view, hand->block, hand->track, past + 2.0, grabbed.pitch);
        if (!sight.has_value())
            return check(false, what + " : la place d'arrivée est à l'écran");
        if (group)
            check(handKey(ctrl('a')), "Ctrl+A est pris");
        else if (!view.pickedNotes().empty())
            handClick(view, *sight); // a click in the void lets go of the notes, and writes nothing
        settle();
        check(group || view.pickedNotes().empty(), what + " : aucune note choisie avant d'en prendre une");

        const auto bytes = domain::json::write(state_.toValue());
        const auto depth = bus_.undoDepth();
        const auto bounds = view.noteBoundsIn(hand->block, grabbed.id);
        const auto body = point(end - gridStep);
        if (!bounds.has_value() || !body.has_value() || !view.timelineArea().contains(*body))
            return check(false, what + " : la note est à l'écran");

        const auto grip = juce::Point<int>{bounds->getRight() - 2, bounds->getCentreY()};
        const auto held = juce::ModifierKeys{juce::ModifierKeys::leftButtonModifier};
        handMove(view, grip);
        handMove(view, grip, held);
        auto last = grip;
        for (const auto target : {end + 2.0 * gridStep, past + 1.0, past + 2.0, past + 1.0})
        {
            const auto reach = point(target - gridStep);
            const auto beyond = point(target + gridStep);
            if (!reach.has_value() || !beyond.has_value())
                return check(false, what + " : la main est sur la bande");
            handMove(view, *reach, held);
            settle();
            last = *reach;
            const auto picture = view.createComponentSnapshot(view.getLocalBounds(), false, 1.0f);
            const auto drawn = picture.getPixelAt(body->x, body->y);
            const auto named = what + ", main au temps " + std::to_string(target);
            check(picture.getPixelAt(reach->x, reach->y) == drawn, named + " : la note arrive sous la main");
            check(picture.getPixelAt(beyond->x, beyond->y) != drawn, named + " : la note s'arrête là");
        }
        handMove(view, last);
        settle();

        const auto* after = state_.findPattern(hand->pattern);
        const auto* written = after != nullptr ? after->findClipForTrack(hand->track) : nullptr;
        check(written != nullptr &&
                  std::any_of(written->notes.begin(),
                              written->notes.end(),
                              [&grabbed, past](const domain::Note& note) {
                                  return note.id == grabbed.id &&
                                         std::abs(note.startBeats + note.lengthBeats - (past + 1.0)) < 1e-9;
                              }),
              what + " : au lâcher, la longueur montrée est écrite");
        check(after != nullptr && after->lengthBeats >= past + 1.0 - 1e-9,
              what + " : le pattern l'a rattrapée");
        check(bus_.undoDepth() == depth + 1, what + " : un glisser, une entrée d'historique");
        while (bus_.undoDepth() > depth && bus_.undo().ok())
            settle();
        check(domain::json::write(state_.toValue()) == bytes, what + " : défaite, le projet à l'octet");
        check(handKey(ctrl('a')), "Ctrl+A est pris"); // the steps after find their notes chosen
    };

    // The edge of one picked note stretches them all by as
    // much; shrinking stops where the shortest would fall under a sixteenth.
    add("Gestes : dans le piano-roll déplié, le bord d'une des notes choisies les allonge toutes d'autant, "
        "en "
        "une entrée ; raccourcies, jamais sous un seizième",
        [this, canvas, hand, ctrl]
        {
            auto* view = canvas();
            const auto* pattern = state_.findPattern(hand->pattern);
            const auto* row = pattern != nullptr ? pattern->findClipForTrack(hand->track) : nullptr;
            if (view == nullptr || row == nullptr || row->notes.size() < 2)
                return check(false, "Main et ses notes");
            const auto before = row->notes;
            // The note that ends last: no other note of its pitch covers its
            // edge (Ctrl+B laid one over another).
            const auto grabbed =
                *std::max_element(before.begin(),
                                  before.end(),
                                  [](const domain::Note& a, const domain::Note& b)
                                  { return a.startBeats + a.lengthBeats < b.startBeats + b.lengthBeats; });
            const auto lengths = [this, hand]
            {
                std::map<std::string, double> found;
                const auto* now = state_.findPattern(hand->pattern);
                if (const auto* clip = now != nullptr ? now->findClipForTrack(hand->track) : nullptr;
                    clip != nullptr)
                    for (const auto& note : clip->notes)
                        found[note.id.toString()] = note.lengthBeats;
                return found;
            };
            // The hand on the right end of that note, then a beat further
            // (the arrival brought into sight first).
            const auto stretchTo = [this, view, hand, grabbed](double end)
            {
                const auto to = noteInSight(*view, hand->block, hand->track, end - 0.25, grabbed.pitch);
                const auto bounds = view->noteBoundsIn(hand->block, grabbed.id);
                if (!to.has_value() || !bounds.has_value())
                    return false;
                handDrag(*view, juce::Point<int>{bounds->getRight() - 2, bounds->getCentreY()}, *to);
                settle();
                return true;
            };
            check(handKey(ctrl('a')), "Ctrl+A est pris");
            const auto depth = bus_.undoDepth();
            check(stretchTo(grabbed.startBeats + grabbed.lengthBeats + 1.0),
                  "la note et sa place sont à l'écran");
            auto now = lengths();
            std::size_t longer = 0;
            for (const auto& was : before)
                if (std::abs(now[was.id.toString()] - (was.lengthBeats + 1.0)) < 1e-9)
                    ++longer;
            check(longer == before.size(),
                  "les " + std::to_string(before.size()) + " notes allongées d'un temps, " +
                      std::to_string(longer) + " seulement");
            check(bus_.undoDepth() == depth + 1, "un glisser, une entrée d'historique");

            // Back to the note's first sixteenth: the shortest stops at a
            // sixteenth, the others by as much.
            check(handKey(ctrl('a')), "Ctrl+A est pris");
            check(stretchTo(grabbed.startBeats + 0.25), "la note est à l'écran");
            now = lengths();
            auto shortest = 1e9;
            for (const auto& [id, length] : now)
                shortest = std::min(shortest, length);
            const auto shift = now[grabbed.id.toString()] - grabbed.lengthBeats;
            std::size_t even = 0;
            for (const auto& was : before)
                if (std::abs(now[was.id.toString()] - was.lengthBeats - shift) < 1e-9)
                    ++even;
            check(std::abs(shortest - 0.25) < 1e-9,
                  "la plus courte dure un seizième : " + std::to_string(shortest));
            check(even == before.size(), "toutes raccourcies d'autant");
            check(bus_.undoDepth() == depth + 2, "une entrée de plus");
            while (bus_.undoDepth() > depth && bus_.undo().ok())
                settle();
            const auto* undone = state_.findPattern(hand->pattern);
            const auto* back = undone != nullptr ? undone->findClipForTrack(hand->track) : nullptr;
            check(back != nullptr && back->notes == before, "Ctrl+Z, Ctrl+Z : les notes comme avant");
            // The block framed again, as the steps after find it.
            view->frameBlock(hand->block);
            settle();
        });

    // The grip of the rows' height, read on the screen: a note is taller where it was
    // the empty row, the note in the middle stays there, the machine keeps what was chosen.
    const auto gripTallens = [this, hand](ui::CanvasPanel& view, const std::string& what)
    {
        const auto grip = view.rowGripBounds();
        const auto shown = view.rollPitches();
        const auto* pattern = state_.findPattern(hand->pattern);
        const auto* row = pattern != nullptr ? pattern->findClipForTrack(hand->track) : nullptr;
        if (!grip.has_value() || !shown.has_value() || row == nullptr || row->notes.empty())
            return check(false, what + " : la poignée au bout de la règle, et des notes à lire");
        const auto& tokens = ui::Tokens::builtIn();
        const auto pull = tokens.integer("metric.canvas.rollGripDrag");
        const auto at = grip->getCentre();
        check(grip->getBottom() <= view.ruler().getBottom() && !view.ruler().contains(grip->getTopRight()),
              what + " : au bout de la règle, au-dessus de la barre");

        handMove(view, at);
        settle();
        check(view.getMouseCursor() == ui::iconCursor(tokens, ui::Icon::resizeUpDown, {8.0f, 8.0f}),
              what + " : au survol, le curseur haut-bas de Proof");

        const auto start = view.rollRowHeight();
        const auto high = shown->second;
        // The height of the middle of what shows of the roll, and the pitch there: what the grip keeps there.
        const auto seenMiddle = [&view]
        {
            const auto pitches = view.rollPitches();
            const auto top = view.rollKey(pitches->second);
            const auto bottom = view.rollKey(pitches->first);
            const auto area = view.timelineArea();
            return (std::max(top->y, area.getY()) + std::min(bottom->y, area.getBottom())) / 2;
        };
        const auto seen = seenMiddle();
        auto middle = shown->first;
        for (auto pitch = shown->first; pitch <= shown->second; ++pitch)
            if (std::abs(view.rollKey(pitch)->y - seen) < std::abs(view.rollKey(middle)->y - seen))
                middle = pitch;
        const auto note = row->notes.front();
        const auto sight = [this, &view, hand, &note]
        {
            static_cast<void>(noteInSight(view, hand->block, hand->track, note.startBeats, note.pitch));
            settle();
            return view.noteBoundsIn(hand->block, note.id);
        };

        const auto low = sight();
        if (!low.has_value())
            return check(false, what + " : la note est à l'écran");
        const auto shot = view.createComponentSnapshot(view.getLocalBounds(), false, 1.0f);
        const auto column = low->getCentreX() + low->getWidth() / 4;
        check(shot.getPixelAt(column, low->getCentreY()) !=
                  shot.getPixelAt(column, low->getCentreY() + (start + 2) / 2),
              what + " : avant, sous la note n'est pas la note");

        // The rows grow up to the tallest the band shows: on a small window, before the 10 units.
        const auto most = view.rollRowMost();
        const auto grown = [most](int row) { return std::min(row, most); };
        drag(view, at, at.translated(0, -10 * pull));
        settle();
        check(view.rollRowHeight() == grown(start + 10),
              what + " : tirée de dix pas vers le haut, dix unités de plus (au plus " + std::to_string(most) +
                  ", ce que la bande montre) : " + std::to_string(view.rollRowHeight()));
        check(suiteSetting_ && suiteSetting_("roll.row") == std::to_string(grown(start + 10)),
              what + " : la machine garde la hauteur");
        const auto after = view.rollKey(middle);
        check(after.has_value() && std::abs(after->y - seenMiddle()) <= view.rollRowHeight(),
              what + " : la note du centre reste au centre, y " +
                  (after.has_value() ? std::to_string(after->y) : std::string{"hors de vue"}) + " pour " +
                  std::to_string(seenMiddle()));

        // Read on the screen, ten units taller: below the old height of the note, the note's colour.
        const auto tall = sight();
        if (!tall.has_value())
            return check(false, what + " : la note est à l'écran");
        const auto picture = view.createComponentSnapshot(view.getLocalBounds(), false, 1.0f);
        const auto x = tall->getCentreX() + tall->getWidth() / 4;
        const auto y = tall->getCentreY();
        check(picture.getPixelAt(x, y) == picture.getPixelAt(x, y + (start + 2) / 2),
              what + " : à l'écran, la note est plus haute");

        // The wheel while it is held: a unit a notch, and only while it is held.
        auto source = juce::Desktop::getInstance().getMainMouseSource();
        const auto now = juce::Time::getCurrentTime();
        const juce::MouseEvent held{source,
                                    at.toFloat(),
                                    juce::ModifierKeys{juce::ModifierKeys::leftButtonModifier},
                                    juce::MouseInputSource::defaultPressure,
                                    0.0f,
                                    0.0f,
                                    0.0f,
                                    0.0f,
                                    &view,
                                    &view,
                                    now,
                                    at.toFloat(),
                                    now,
                                    1,
                                    false};
        const auto beat = view.beatWidth();
        view.mouseDown(held);
        wheel(view, at, 0.234375f);
        wheel(view, at, 0.234375f);
        wheel(view, at, -0.234375f);
        view.mouseUp(held);
        settle();
        // Two notches up, stopped at the band's top, then one back.
        check(view.rollRowHeight() == grown(grown(start + 10) + 2) - 1,
              what + " : tenue, la molette : deux crans puis un en arrière");
        check(std::abs(view.beatWidth() - beat) < 1e-6, what + " : le zoom du temps n'a pas bougé");

        const auto tallest = tokens.integer("metric.canvas.rollRowMax");
        drag(view, at, at.translated(0, -100 * pull));
        settle();
        check(view.rollRowHeight() == grown(tallest),
              what + " : la borne du haut, " + std::to_string(grown(tallest)) + " (" +
                  std::to_string(tallest) + " si la bande le montre)");
        const auto rows = view.rollPitches();
        // The rows drawn tighter than the height chosen when an octave of it does not hold: the
        // roll never outgrows the page.
        check(rows.has_value() &&
                  (rows->second - rows->first + 1) * view.rollRowDrawn() <= view.timelineArea().getHeight(),
              what + " : à cette hauteur, le roll tient dans la page (" +
                  std::to_string(view.rollRowDrawn()) + " px par rangée)");
        drag(view, at, at.translated(0, 100 * pull));
        settle();
        check(view.rollRowHeight() == tokens.integer("metric.canvas.rollRowMin"),
              what + " : la borne du bas");

        // As it was.
        drag(view, at, at.translated(0, -(start - view.rollRowHeight()) * pull));
        settle();
        check(view.rollRowHeight() == start, what + " : rendue à sa hauteur");
        for (int notch = 0; notch < 400 && view.rollPitches()->second != high; ++notch)
            wheel(view, view.timelineArea().getCentre(), view.rollPitches()->second < high ? 0.1f : -0.1f);
        settle();
        parkPointer();
    };

    add("Gestes : dans le piano-roll déplié, la poignée de la règle fait les notes plus hautes, tirée ou à "
        "la "
        "molette, sans toucher au projet",
        [this, canvas, gripTallens]
        {
            auto* view = canvas();
            if (view == nullptr)
                return check(false, "la toile");
            const auto bytes = domain::json::write(state_.toValue());
            gripTallens(*view, "repliée dans la bande");
            check(domain::json::write(state_.toValue()) == bytes, "le projet n'a pas bougé");
        });

    add("Gestes : dans le piano-roll déplié, la barre de droite défile les hauteurs, un trait par hauteur "
        "qui a "
        "des notes ; la molette la fait suivre ; les lignes n'ont pas bougé",
        [this, canvas, hand]
        {
            auto* view = canvas();
            if (view == nullptr)
                return check(false, "la toile");
            const auto* pattern = state_.findPattern(hand->pattern);
            const auto* row = pattern != nullptr ? pattern->findClipForTrack(hand->track) : nullptr;
            const auto shown = view->rollPitches();
            if (row == nullptr || row->notes.empty() || !shown.has_value())
                return check(false, "un roll déplié, et des notes");
            const auto all = domain::Note::highestPitch - domain::Note::lowestPitch + 1;
            check(std::abs(view->rightBarLength() - all) < 1e-6, "la barre compte les 128 hauteurs");
            const auto first = view->firstLane();
            const auto bar = view->rightBarBounds();
            const auto yOf = [&bar, all](int pitch)
            { return bar.getY() + (domain::Note::highestPitch - pitch) * bar.getHeight() / all; };

            // Read on the screen: the note's colour where a pitch has notes, none where it has not.
            const auto picture = view->createComponentSnapshot(view->getLocalBounds(), false, 1.0f);
            const auto tick = ui::Tokens::builtIn().colour("color.note.fill");
            const auto pitch = row->notes.front().pitch;
            check(picture.getPixelAt(bar.getCentreX(), yOf(pitch)) == tick,
                  "un trait à la hauteur de la note " + std::to_string(pitch));
            auto without = domain::Note::lowestPitch;
            while (std::any_of(row->notes.begin(),
                               row->notes.end(),
                               [without](const domain::Note& note) { return note.pitch == without; }))
                ++without;
            check(picture.getPixelAt(bar.getCentreX(), yOf(without)) != tick,
                  "aucun trait à la hauteur " + std::to_string(without) + ", sans note");

            // The thumb, taken by the hand.
            const auto range = view->rightBarShown();
            const auto thumb =
                juce::Point<int>{bar.getCentreX(),
                                 bar.getY() + static_cast<int>((range.getStart() + range.getLength() / 2.0) *
                                                               bar.getHeight() / all)};
            handDrag(*view, thumb, thumb.translated(0, 3 * std::max(1, bar.getHeight() / all)));
            juce::MessageManager::getInstance()->runDispatchLoopUntil(30); // a bar answers on a later message
            settle();
            const auto moved = view->rollPitches();
            check(moved.has_value() && moved->second < shown->second,
                  "le pouce tiré vers le bas : des hauteurs plus graves, " + std::to_string(shown->second) +
                      " puis " + (moved.has_value() ? std::to_string(moved->second) : std::string{}));
            check(view->firstLane() == first, "les lignes n'ont pas bougé");

            wheel(*view, view->timelineArea().getCentre(), 0.1f);
            settle();
            const auto rolled = view->rollPitches();
            check(rolled.has_value() && std::abs(view->rightBarShown().getStart() -
                                                 (domain::Note::highestPitch - rolled->second)) < 1e-6,
                  "la molette fait suivre la barre");
            // As it was, by the wheel.
            for (int notch = 0; notch < 400 && view->rollPitches()->second != shown->second; ++notch)
                wheel(*view,
                      view->timelineArea().getCentre(),
                      view->rollPitches()->second < shown->second ? 0.1f : -0.1f);
            settle();
            check(view->rollPitches()->second == shown->second, "les hauteurs d'avant");
        });

    add("Gestes : dans le piano-roll déplié, une note étirée suit la main pendant tout le glisser, au-delà "
        "de "
        "son pattern et de son bloc, seule ou avec les notes choisies",
        [this, canvas, stretchFollowsHand, hand]
        {
            auto* view = canvas();
            if (view == nullptr)
                return check(false, "la toile");
            stretchFollowsHand(*view, "seule", false);
            stretchFollowsHand(*view, "avec les notes choisies", true);
            view->frameBlock(hand->block);
            settle();
        });

    add("Gestes : dans le piano-roll déplié, Ctrl+X coupe les notes choisies ; Ctrl+V les recolle sous la "
        "main",
        [this, canvas, hand, notesOf, ctrl]
        {
            auto* view = canvas();
            const auto* track = state_.findTrack(hand->track);
            if (view == nullptr || track == nullptr)
                return;
            const auto before = notesOf();
            check(handKey(ctrl('a')), "Ctrl+A est pris");
            const auto depth = bus_.undoDepth();
            check(handKey(ctrl('x')), "Ctrl+X est pris");
            settle();
            check(notesOf() == 0, "les notes parties, " + std::to_string(notesOf()) + " restent");
            check(bus_.undoDepth() == depth + 1, "une entrée d'historique");
            const auto at = noteInSight(*view, hand->block, hand->track, 0.0, track->channelPitch);
            if (!at.has_value())
                return;
            handMove(*view, *at);
            check(handKey(ctrl('v')), "Ctrl+V est pris");
            settle();
            check(notesOf() == before,
                  "les " + std::to_string(before) + " notes recollées, " + std::to_string(notesOf()) + " là");
        });

    add("Gestes : Ctrl+V dans le piano-roll, la main hors du bloc : aucun bloc collé ailleurs",
        [this, canvas, ctrl]
        {
            auto* view = canvas();
            if (view == nullptr)
                return;
            const auto blocks = state_.arrangement().size();
            // Before the block, on its line: the framed block leaves a margin.
            const auto outside = view->pointFor(0, 31.8);
            check(view->timelineArea().contains(outside), "la marge avant le bloc est à l'écran");
            handMove(*view, outside);
            static_cast<void>(handKey(ctrl('v')));
            settle();
            check(state_.arrangement().size() == blocks,
                  "aucun bloc collé (" + std::to_string(state_.arrangement().size() - blocks) + " de plus)");
        });

    // The big window of the piano roll, a second view
    // of the same canvas. « Détacher » takes the roll there, as it was: its
    // channel, its zoom, its pitches, its picked notes; the Toile page keeps the
    // song, its band folded. « Rattacher » brings it back. Played by the hand.
    struct Detached
    {
        domain::TrackId track{};
        std::vector<std::string> picked;
        std::optional<std::pair<int, int>> pitches;
        double beatWidth{0.0};
        double firstBeat{0.0};
        std::string bytes;
        std::size_t depth{0};
    };
    auto detached = std::make_shared<Detached>();
    const auto pickedIds = [](const ui::CanvasPanel& view)
    {
        std::vector<std::string> ids;
        for (const auto& one : view.pickedNotes())
            ids.push_back(one.note.toString());
        std::sort(ids.begin(), ids.end());
        return ids;
    };

    add("Gestes : « Détacher » cliqué par la main : le roll passe dans la grande fenêtre, au même canal, au "
        "même "
        "zoom, avec les mêmes notes choisies ; la toile garde le morceau, sa bande repliée",
        [this, canvas, hand, ctrl, pickedIds, detached]
        {
            auto* view = canvas();
            const auto* track = state_.findTrack(hand->track);
            if (view == nullptr || track == nullptr || rollWindows_ == nullptr)
                return check(false, "la toile et la grande fenêtre");
            if (!view->rollOpen())
                static_cast<void>(writePoint(*view, hand->block, hand->track, 1.0, track->channelPitch));
            check(view->rollOpen() && view->rollTrack() == hand->track, "le piano-roll de Main est déplié");
            check(handKey(ctrl('a')), "Ctrl+A est pris");
            detached->track = view->rollTrack();
            detached->picked = pickedIds(*view);
            detached->pitches = view->rollPitches();
            detached->beatWidth = view->beatWidth();
            detached->firstBeat = view->firstBeat();
            detached->bytes = domain::json::write(state_.toValue());
            detached->depth = bus_.undoDepth();
            check(!detached->picked.empty(), "des notes choisies");

            const auto button = view->detachButtonBounds();
            const auto chip = view->suiteSwitchBounds();
            check(button.has_value() && underHand(*view, button->getCentre()) == view,
                  "« Détacher » est sous la main");
            check(button.has_value() && chip.has_value() && button->getCentreY() == chip->getCentreY() &&
                      button->getX() > chip->getRight(),
                  "« Détacher », une icône au bout de la rangée des outils, après « Suite »");
            if (!button.has_value())
                return;
            handClick(*view, button->getCentre());
            settle();

            auto* window = rollWindows_->canvas();
            check(rollWindows_->detached() && window != nullptr, "la grande fenêtre est ouverte");
            if (window == nullptr)
                return;
            check(window->inWindow() && window != view, "une seconde vue de la toile, dans sa fenêtre");
            check(window->rollOpen() && window->rollTrack() == detached->track,
                  "le roll y est, au même canal");
            check(pickedIds(*window) == detached->picked, "les mêmes notes choisies");
            check(std::abs(window->beatWidth() - detached->beatWidth) < 1e-6 &&
                      std::abs(window->firstBeat() - detached->firstBeat) < 1e-6,
                  "au même zoom, au même temps");
            const auto shown = window->rollPitches();
            check(shown.has_value() && detached->pitches.has_value() &&
                      shown->first <= detached->pitches->first && shown->second >= detached->pitches->second,
                  "les hauteurs de la bande y sont toutes, la fenêtre en montre plus");
            check(!view->rollOpen(), "la toile garde le morceau, sa bande repliée");
            check(rollWindows_->window() != nullptr && rollWindows_->window()->isOnDesktop(),
                  "une fenêtre de Windows à part");
            check(domain::json::write(state_.toValue()) == detached->bytes &&
                      bus_.undoDepth() == detached->depth,
                  "rien dans le projet ni l'historique");
        });

    // The big window in Proof's frame, read from
    // Windows. Then Proof minimised hides it, and Proof restored shows it.
    const auto mainHandle = [this]() -> void*
    {
        auto* peer = window_.getPeer();
        return peer != nullptr ? peer->getNativeHandle() : nullptr;
    };
    const auto rollHandle = [this]() -> void*
    {
        auto* window = rollWindows_ != nullptr ? rollWindows_->window() : nullptr;
        auto* peer = window != nullptr ? window->getPeer() : nullptr;
        return peer != nullptr ? peer->getNativeHandle() : nullptr;
    };
    add("Gestes : la grande fenêtre dans le cadre de Proof : sans cadre de Windows, hors de la barre des "
        "tâches, possédée par la fenêtre de Proof",
        [this, mainHandle, rollHandle]
        {
            const auto facts = windows::nativeFacts(rollHandle(), mainHandle());
            check(facts.exists && facts.visible, "la fenêtre est à l'écran");
            check(!facts.systemFrame,
                  "Windows ne dessine rien autour : sa zone cliente est toute la fenêtre");
            check(!facts.inTaskbar, "absente de la barre des tâches");
            check(facts.ownedByMain, "possédée par la fenêtre de Proof");
            auto* window = rollWindows_ != nullptr ? rollWindows_->window() : nullptr;
            check(window != nullptr && !window->isUsingNativeTitleBar(), "pas de barre de titre de Windows");
        });
    add(
        "Gestes : Proof réduit, la grande fenêtre se cache avec lui",
        [mainHandle] { windows::minimise(mainHandle()); },
        [rollHandle] { return !windows::isVisible(rollHandle()); },
        5000.0);
    add(
        "Gestes : Proof rendu, la grande fenêtre revient avec lui",
        // The step before proved it hidden in its wait: a pass shown on screen
        // takes the foreground back before each step, which restores Proof.
        [this, mainHandle]
        {
            windows::restore(mainHandle());
            window_.toFront(true);
        },
        [rollHandle] { return windows::isVisible(rollHandle()); },
        5000.0);
    add("Gestes : la grande fenêtre visible de nouveau, au-dessus de Proof",
        [this, rollHandle]
        {
            check(windows::isVisible(rollHandle()), "Proof rendu : la grande fenêtre est revenue");
            if (auto* window = rollWindows_ != nullptr ? rollWindows_->window() : nullptr; window != nullptr)
                window->toFront(true);
            if (auto* held = rollWindows_ != nullptr ? rollWindows_->canvas() : nullptr; held != nullptr)
                held->grabKeyboardFocus();
        });

    add("Gestes : dans la grande fenêtre, Maj + flèche droite par la main décale les notes choisies, une "
        "entrée",
        [this, rollNotes, movedBy, shifted]
        {
            auto* window = rollWindows_ != nullptr ? rollWindows_->canvas() : nullptr;
            if (window == nullptr)
                return check(false, "la grande fenêtre");
            const auto before = rollNotes();
            const auto depth = bus_.undoDepth();
            const auto bytes = domain::json::write(state_.toValue());
            window->grabKeyboardFocus();
            check(handKey(shifted(juce::KeyPress::rightKey)),
                  "Maj + flèche droite est prise dans la fenêtre");
            settle();
            check(movedBy(before, rollNotes(), gridStep, 0) == before.size(),
                  "les notes choisies, passées avec le roll, décalées d'un pas");
            check(bus_.undoDepth() == depth + 1, "une entrée d'historique");
            while (bus_.undoDepth() > depth && bus_.undo().ok())
                settle();
            check(domain::json::write(state_.toValue()) == bytes, "défaite : le projet à l'octet");
        });

    add("Gestes : dans la grande fenêtre, la poignée de la règle aussi",
        [this, gripTallens]
        {
            auto* window = rollWindows_ != nullptr ? rollWindows_->canvas() : nullptr;
            if (window == nullptr)
                return check(false, "la grande fenêtre");
            gripTallens(*window, "dans la fenêtre");
        });

    add("Gestes : dans la grande fenêtre, une note étirée suit la main pendant tout le glisser, seule ou "
        "avec "
        "les notes choisies",
        [this, stretchFollowsHand]
        {
            auto* window = rollWindows_ != nullptr ? rollWindows_->canvas() : nullptr;
            if (window == nullptr)
                return check(false, "la grande fenêtre");
            window->grabKeyboardFocus();
            stretchFollowsHand(*window, "seule, dans la fenêtre", false);
            stretchFollowsHand(*window, "avec les notes choisies, dans la fenêtre", true);
        });

    add(
        "Gestes : « Rattacher » cliqué par la main dans la barre de la fenêtre",
        [this, detached]
        {
            auto* window = rollWindows_ != nullptr ? rollWindows_->window() : nullptr;
            auto* content = window != nullptr ? window->getContentComponent() : nullptr;
            auto* button = content != nullptr ? childOfType<juce::TextButton>(*content) : nullptr;
            check(button != nullptr && button->getButtonText() == juce::String::fromUTF8(u8"Rattacher"),
                  "« Rattacher » est dans la barre de la fenêtre");
            if (button == nullptr)
                return;
            if (auto* held = rollWindows_->canvas(); held != nullptr)
            {
                detached->beatWidth = held->beatWidth();
                detached->firstBeat = held->firstBeat();
            }
            handClick(*button, button->getLocalBounds().getCentre());
        },
        [this] { return rollWindows_ == nullptr || !rollWindows_->detached(); },
        3000.0);

    add("Gestes : la fenêtre fermée, le roll est revenu déplié dans sa bande, au même canal, avec les mêmes "
        "notes "
        "choisies et le zoom qu'il avait dans la fenêtre",
        [this, canvas, pickedIds, detached]
        {
            auto* view = canvas();
            if (view == nullptr || rollWindows_ == nullptr)
                return;
            settle();
            check(!rollWindows_->detached() && rollWindows_->window() == nullptr,
                  "la grande fenêtre est fermée");
            check(view->rollOpen() && view->rollTrack() == detached->track,
                  "le roll est déplié dans sa bande");
            check(pickedIds(*view) == detached->picked, "les mêmes notes choisies");
            check(std::abs(view->beatWidth() - detached->beatWidth) < 1e-6 &&
                      std::abs(view->firstBeat() - detached->firstBeat) < 1e-6,
                  "au zoom et au temps de la fenêtre");
            check(domain::json::write(state_.toValue()) == detached->bytes &&
                      bus_.undoDepth() == detached->depth,
                  "le projet et l'historique comme avant");
        });

    // The window's bar follows the roll it shows:
    // the « Canal » menu of the window's own roll bar puts the roll on Pad, and the
    // bar says « Piano-roll · Pad ». A second channel prepared by the bus.
    struct Renamed
    {
        domain::TrackId pad{};
        std::string bytes;
        std::size_t depth{0};
    };
    auto renamed = std::make_shared<Renamed>();

    add(
        "Gestes : dans la grande fenêtre, le chevron du roll cliqué par la main ouvre le menu « Canal »",
        [this, canvas, hand, renamed]
        {
            auto* view = canvas();
            if (view == nullptr || rollWindows_ == nullptr)
                return check(false, "la toile et la grande fenêtre");
            renamed->bytes = domain::json::write(state_.toValue());
            renamed->depth = bus_.undoDepth();
            renamed->pad = domain::TrackId::generate();
            std::vector<std::unique_ptr<domain::Command>> preparing;
            preparing.push_back(std::make_unique<domain::AddTrack>(renamed->pad, "Pad"));
            preparing.push_back(std::make_unique<domain::AddPatternTrack>(
                hand->pattern, domain::ClipId::generate(), renamed->pad));
            domain::GroupOptions group{};
            group.label = "préparer un second canal";
            check(bus_.executeGroup(std::move(preparing), group).ok(),
                  "un canal Pad dans le pattern de Main");
            settle();
            check(view->rollOpen(), "le roll de Main est déplié dans la toile");
            view->grabKeyboardFocus();
            static_cast<void>(handKey(juce::KeyPress{juce::KeyPress::F7Key}));
            settle();
            auto* window = rollWindows_->canvas();
            check(rollWindows_->detached() && window != nullptr, "la grande fenêtre est ouverte");
            if (window == nullptr)
                return;
            const auto chevron = window->channelButtonBounds();
            check(chevron.has_value() && !chevron->isEmpty() &&
                      underHand(*window, chevron->getCentre()) == window,
                  "le chevron du roll est sous la main, dans la fenêtre");
            if (chevron.has_value())
                handClick(*window, chevron->getCentre());
        },
        modalOpen,
        4000.0);

    add(
        "Gestes : « Pad » choisi dans le menu de la fenêtre",
        [this, renamed]
        {
            auto* window = rollWindows_ != nullptr ? rollWindows_->canvas() : nullptr;
            if (window == nullptr)
                return check(false, "la grande fenêtre");
            const auto channels = window->rollChannels();
            const auto found = std::find(channels.begin(), channels.end(), renamed->pad);
            check(found != channels.end(), "Pad est au menu");
            if (const auto* pad = state_.findTrack(renamed->pad); found != channels.end() && pad != nullptr)
                chooseMenuItem(juce::String::fromUTF8(pad->name.c_str()));
        },
        [this, renamed]
        {
            auto* window = rollWindows_ != nullptr ? rollWindows_->canvas() : nullptr;
            return window == nullptr || window->rollTrack() == renamed->pad;
        },
        4000.0);

    add("Gestes : le roll de la fenêtre est sur Pad, et sa barre dit « Piano-roll · Pad »",
        [this, canvas, hand, renamed]
        {
            auto* view = canvas();
            auto* window = rollWindows_ != nullptr ? rollWindows_->canvas() : nullptr;
            const auto* track = state_.findTrack(hand->track);
            if (view == nullptr || window == nullptr || rollWindows_->window() == nullptr || track == nullptr)
                return check(false, "la toile et la grande fenêtre");
            check(window->rollTrack() == renamed->pad, "le roll de la fenêtre est sur Pad");
            const auto title = rollWindows_->window()->getName();
            check(title == juce::String::fromUTF8(u8"Piano-roll · Pad"),
                  "la barre le dit : « " + title.toStdString() + " »");
            // Back as the steps after expect it: the window closed, Pad taken away,
            // the roll of Main unfolded in the toile.
            rollWindows_->close();
            while (bus_.undoDepth() > renamed->depth && bus_.undo().ok())
                settle();
            check(domain::json::write(state_.toValue()) == renamed->bytes, "le projet à l'octet");
            static_cast<void>(writePoint(*view, hand->block, hand->track, 1.0, track->channelPitch));
            check(view->rollOpen() && view->rollTrack() == hand->track, "le roll de Main déplié de nouveau");
        });

    // In the window, a double-click off the bands brings the roll back, as Échap
    // does there: the window never stays open without a roll, whatever the
    // tool. With the pencil its first click used to lay a block, which the second unfolded:
    // the window lays none, and the history stays as it was.
    struct Pencil
    {
        std::size_t blocks{0};
        std::size_t depth{0};
    };
    auto pen = std::make_shared<Pencil>();
    add(
        "Gestes : dans la grande fenêtre, le crayon, un double-clic hors des bandes, avant le bloc sur sa "
        "ligne",
        [this, canvas, hand, pen]
        {
            auto* view = canvas();
            const auto* block = state_.findPlacement(hand->block);
            if (view == nullptr || rollWindows_ == nullptr || block == nullptr)
                return check(false, "la toile, la grande fenêtre et le bloc");
            view->grabKeyboardFocus();
            static_cast<void>(handKey(juce::KeyPress{juce::KeyPress::F7Key}));
            settle();
            auto* window = rollWindows_->canvas();
            check(rollWindows_->detached() && window != nullptr && window->rollOpen(),
                  "la grande fenêtre montre le roll");
            if (window == nullptr)
                return;
            const auto lane = state_.laneIndex(hand->lane);
            if (!lane)
                return check(false, "la ligne de Main");
            // With the pencil: its first click lays a block on the empty line, in the page's
            // canvas; in the window it lays none.
            window->grabKeyboardFocus();
            check(handKey(juce::KeyPress{'p'}) && window->tool() == ui::CanvasPanel::Tool::draw,
                  "P prend le crayon, dans la fenêtre");
            pen->blocks = state_.arrangement().size();
            pen->depth = bus_.undoDepth();
            const auto off = window->pointFor(static_cast<int>(lane.value()), block->startBeats - 0.2);
            check(window->timelineArea().contains(off),
                  "la marge avant le bloc est à l'écran, dans la fenêtre");
            handDoubleClick(*window, off);
        },
        [this] { return rollWindows_ == nullptr || !rollWindows_->detached(); },
        3000.0);

    add("Gestes : la fenêtre s'est fermée, le roll revenu déplié dans sa bande, pas replié ; aucun bloc posé",
        [this, canvas, hand, pen]
        {
            auto* view = canvas();
            if (view == nullptr || rollWindows_ == nullptr)
                return;
            settle();
            check(!rollWindows_->detached(), "la grande fenêtre est fermée");
            check(view->rollOpen() && view->rollTrack() == hand->track, "le roll est déplié dans sa bande");
            check(state_.arrangement().size() == pen->blocks,
                  "aucun bloc posé : " + std::to_string(state_.arrangement().size()) + " pour " +
                      std::to_string(pen->blocks));
            check(bus_.undoDepth() == pen->depth, "l'historique est resté où il était");
        });

    // F7, as FL's « Toggle Piano roll »; Échap in the window brings the roll back,
    // a second Échap folds it; F7 without a roll does nothing. Keys by the hand, through each window.
    add(
        "Gestes : F7, le roll déplié : la grande fenêtre ; F7 dans la fenêtre : le roll revient",
        [this, canvas]
        {
            auto* view = canvas();
            if (view == nullptr || rollWindows_ == nullptr)
                return check(false, "la toile et la grande fenêtre");
            check(view->rollOpen(), "le piano-roll est déplié dans la toile");
            view->grabKeyboardFocus();
            check(handKey(juce::KeyPress{juce::KeyPress::F7Key}), "F7 est prise dans la toile");
            settle();
            auto* window = rollWindows_->canvas();
            check(rollWindows_->detached() && window != nullptr && window->rollOpen() && !view->rollOpen(),
                  "le roll est passé dans la grande fenêtre, la bande repliée");
            if (window == nullptr)
                return;
            window->grabKeyboardFocus();
            check(handKey(juce::KeyPress{juce::KeyPress::F7Key}), "F7 est prise dans la fenêtre");
        },
        [this] { return rollWindows_ == nullptr || !rollWindows_->detached(); },
        3000.0);

    add("Gestes : la fenêtre fermée par F7, le roll déplié dans sa bande ; replié, F7 ne fait rien",
        [this, canvas, hand]
        {
            auto* view = canvas();
            const auto* track = state_.findTrack(hand->track);
            if (view == nullptr || rollWindows_ == nullptr || track == nullptr)
                return;
            settle();
            check(!rollWindows_->detached() && view->rollOpen() && view->rollTrack() == hand->track,
                  "le roll est revenu déplié dans sa bande");
            view->grabKeyboardFocus();
            check(handKey(juce::KeyPress{juce::KeyPress::escapeKey}), "Échap est prise dans la toile");
            settle();
            check(!view->rollOpen(), "Échap dans la toile replie le roll");
            static_cast<void>(handKey(juce::KeyPress{juce::KeyPress::F7Key}));
            settle();
            check(!rollWindows_->detached() && !view->rollOpen(), "sans roll, F7 ne fait rien");
            static_cast<void>(writePoint(*view, hand->block, hand->track, 1.0, track->channelPitch));
            check(view->rollOpen(), "le roll déplié de nouveau, pour la suite");
        });

    add(
        "Gestes : Échap dans la grande fenêtre : le roll revient déplié dans sa bande",
        [this, canvas]
        {
            auto* view = canvas();
            if (view == nullptr || rollWindows_ == nullptr)
                return check(false, "la toile et la grande fenêtre");
            view->grabKeyboardFocus();
            static_cast<void>(handKey(juce::KeyPress{juce::KeyPress::F7Key}));
            settle();
            auto* window = rollWindows_->canvas();
            check(rollWindows_->detached() && window != nullptr, "la grande fenêtre est ouverte");
            if (window == nullptr)
                return;
            window->grabKeyboardFocus();
            check(handKey(juce::KeyPress{juce::KeyPress::escapeKey}), "Échap est prise dans la fenêtre");
        },
        [this] { return rollWindows_ == nullptr || !rollWindows_->detached(); },
        3000.0);

    add("Gestes : la fenêtre fermée par Échap, le roll déplié dans sa bande ; un second Échap le replie",
        [this, canvas, hand]
        {
            auto* view = canvas();
            const auto* track = state_.findTrack(hand->track);
            if (view == nullptr || rollWindows_ == nullptr || track == nullptr)
                return;
            settle();
            check(!rollWindows_->detached() && view->rollOpen() && view->rollTrack() == hand->track,
                  "le roll est revenu déplié dans sa bande, pas replié");
            view->grabKeyboardFocus();
            check(handKey(juce::KeyPress{juce::KeyPress::escapeKey}), "le second Échap est pris");
            settle();
            check(!view->rollOpen(), "le second Échap replie le roll");
            static_cast<void>(writePoint(*view, hand->block, hand->track, 1.0, track->channelPitch));
            check(view->rollOpen(), "le roll déplié de nouveau, pour la suite");
        });

    // Proof's shortcuts typed in the big window are Proof's, as from a plugin's
    // window: Ctrl+Z undoes, Space plays and stops. Keys by the hand, in it.
    add(
        "Gestes : dans la grande fenêtre, Ctrl+Z défait et Espace lance et arrête la lecture, comme dans la "
        "toile",
        [this, canvas, rollNotes, movedBy, shifted, ctrl]
        {
            auto* view = canvas();
            if (view == nullptr || rollWindows_ == nullptr)
                return check(false, "la toile et la grande fenêtre");
            view->grabKeyboardFocus();
            static_cast<void>(handKey(juce::KeyPress{juce::KeyPress::F7Key}));
            settle();
            auto* window = rollWindows_->canvas();
            check(rollWindows_->detached() && window != nullptr, "la grande fenêtre est ouverte");
            if (window == nullptr)
                return;
            window->grabKeyboardFocus();
            check(handKey(ctrl('a')), "Ctrl+A est pris dans la fenêtre");
            const auto before = rollNotes();
            const auto depth = bus_.undoDepth();
            const auto bytes = domain::json::write(state_.toValue());
            check(handKey(shifted(juce::KeyPress::rightKey)), "Maj + flèche droite est prise");
            settle();
            check(bus_.undoDepth() == depth + 1, "une entrée");
            // Only what the step did is undone: a refused step leaves nothing to undo.
            if (bus_.undoDepth() > depth)
            {
                check(handKey(ctrl('z')), "Ctrl+Z est pris, tapé dans la fenêtre");
                settle();
                check(bus_.undoDepth() == depth && movedBy(before, rollNotes(), 0.0, 0) == before.size(),
                      "Ctrl+Z dans la fenêtre a défait le pas de côté");
            }
            check(domain::json::write(state_.toValue()) == bytes, "le projet à l'octet");

            check(handKey(juce::KeyPress{juce::KeyPress::spaceKey}),
                  "Espace est prise, tapée dans la fenêtre");
            settle();
            check(state_.transport().playing, "Espace dans la fenêtre lance la lecture");
            check(handKey(juce::KeyPress{juce::KeyPress::spaceKey}), "Espace de nouveau");
            settle();
            check(!state_.transport().playing, "et l'arrête");
            static_cast<void>(handKey(juce::KeyPress{juce::KeyPress::F7Key}));
        },
        [this] { return rollWindows_ == nullptr || !rollWindows_->detached(); },
        3000.0);

    // The line of the roll taken away while the big window shows it:
    // nothing of the roll is left, the window
    // goes with it and nothing stays detached, empty. By the bus, the window open.
    struct Vanished
    {
        std::size_t depth{0};
        std::string before;
    };
    auto vanished = std::make_shared<Vanished>();

    add(
        "Gestes : la grande fenêtre ouverte, la ligne de son roll retirée par le bus : la fenêtre se ferme",
        [this, canvas, hand, vanished]
        {
            auto* view = canvas();
            if (view == nullptr || rollWindows_ == nullptr || !view->rollOpen())
                return check(false, "la toile, la grande fenêtre et le roll déplié");
            view->grabKeyboardFocus();
            static_cast<void>(handKey(juce::KeyPress{juce::KeyPress::F7Key}));
            settle();
            check(rollWindows_->detached() && rollWindows_->canvas() != nullptr,
                  "la grande fenêtre est ouverte");
            vanished->depth = bus_.undoDepth();
            vanished->before = domain::json::write(state_.toValue());
            check(bus_.execute(std::make_unique<domain::RemoveLane>(hand->lane)).ok(),
                  "la ligne de Main est retirée par le bus");
        },
        [this] { return rollWindows_ == nullptr || !rollWindows_->detached(); },
        3000.0);

    add("Gestes : la fenêtre est partie, rien de détaché, la toile sans roll ; la ligne rendue à l'octet",
        [this, canvas, vanished]
        {
            auto* view = canvas();
            if (view == nullptr || rollWindows_ == nullptr)
                return check(false, "la toile et la grande fenêtre");
            check(!rollWindows_->detached() && rollWindows_->window() == nullptr,
                  "la grande fenêtre est fermée, aucune ne reste détachée");
            check(!view->rollOpen(), "le roll n'est pas revenu dans la toile : sa ligne n'existe plus");
            // A window that stayed open is closed here, for the steps after it.
            if (rollWindows_->detached())
                rollWindows_->close();
            if (vanished->before.empty())
                return check(false, "la mise en place a eu lieu");
            while (bus_.undoDepth() > vanished->depth && bus_.undo().ok())
            {
            }
            settle();
            check(domain::json::write(state_.toValue()) == vanished->before, "le projet est rendu à l'octet");
        });

    add("Gestes : en PAT, la toile garde le morceau ; le piano-roll déplié par la main ; Ctrl+A, Ctrl+B, "
        "Ctrl+C et Ctrl+V y marchent",
        [this, canvas, hand, notesOf, ctrl]
        {
            auto* view = canvas();
            const auto* track = state_.findTrack(hand->track);
            if (view == nullptr || track == nullptr)
                return;
            static_cast<void>(handKey(juce::KeyPress{juce::KeyPress::escapeKey}));
            press("PAT");
            settle();
            // As in FL: PAT plays the pattern of the
            // selector, and the canvas does not change.
            const auto all = state_.arrangement().size() + state_.audioClips().size();
            check(view->blockCount() == all,
                  "la toile montre toujours le morceau : " + std::to_string(view->blockCount()) +
                      " blocs sur " + std::to_string(all));
            // Stopped, the playhead of PAT is in no block: a line left there read as
            // a cut.
            check(!clock_.isPlaying() && view->playheadBars().empty(),
                  "à l'arrêt, aucune tête de lecture dans les blocs : " +
                      std::to_string(view->playheadBars().size()));
            view->frameBlock(hand->block);
            settle();
            const auto block = hand->block;
            const auto band = noteInSight(*view, block, hand->track, 0.25, track->channelPitch);
            if (!band.has_value())
            {
                check(false, "la bande de Main est à l'écran en PAT");
                return;
            }
            handDoubleClick(*view, *band);
            settle();
            check(view->rollOpen(), "le piano-roll de Main est déplié");

            const auto notes = notesOf();
            const auto picked = handKey(ctrl('a'));
            check(picked && view->pickedNotes().size() == notes,
                  "Ctrl+A choisit les " + std::to_string(notes) + " notes, pas " +
                      std::to_string(view->pickedNotes().size()));
            check(handKey(ctrl('b')), "Ctrl+B est pris");
            settle();
            check(notesOf() == 2 * notes, "Ctrl+B les duplique : " + std::to_string(notesOf()) + " notes");
            check(handKey(ctrl('c')), "Ctrl+C est pris");
            const auto at = noteInSight(*view, block, hand->track, 1.0, track->channelPitch + 5);
            if (!at.has_value())
                return;
            handMove(*view, *at);
            const auto before = notesOf();
            check(handKey(ctrl('v')), "Ctrl+V est pris");
            settle();
            check(notesOf() > before,
                  "Ctrl+V colle sous la main : " + std::to_string(notesOf() - before) + " notes");
            press("SONG");
            settle();
        });

    // One pattern per instrument, by default.
    add("Gestes : « + Pattern » fait un pattern pour le canal choisi, « Pattern N » au plus petit numéro "
        "libre, "
        "sa ligne déjà dedans, sans ligne neuve dans la toile",
        [this, hand]
        {
            const auto* track = state_.findTrack(hand->track);
            if (track == nullptr)
                return;
            selection_.selectTrack(hand->track);
            settle();
            const auto patterns = state_.patterns().size();
            const auto lanes = state_.lanes().size();
            const auto depth = bus_.undoDepth();
            const auto free = domain::freePatternName(domain::shownNames(state_));
            press("+ Pattern");
            settle();
            check(state_.patterns().size() == patterns + 1, "un pattern de plus");
            if (state_.patterns().size() != patterns + 1)
                return;
            const auto& made = state_.patterns().back();
            check(made.name == free, "« " + free + " », sans le canal : « " + made.name + " »");
            check(state_.lanes().size() == lanes, "il garde la ligne du canal : aucune ligne neuve");
            check(made.findClipForTrack(hand->track) != nullptr, "la ligne du canal est dedans");
            check(bus_.undoDepth() == depth + 1, "une entrée d'historique");
            while (bus_.undoDepth() > depth && bus_.undo().ok())
            {
            }
            check(bus_.undoDepth() == depth, "Ctrl+Z : l'historique d'avant");
            settle();
            press("SONG");
            settle();
        });

    // (docs/gestes.md): the name of a line dragged down ranks it there, one entry.
    add("Gestes : le nom de la première ligne tiré sur la deuxième la range à sa place, une entrée ; Ctrl+Z",
        [this, canvas]
        {
            auto* view = canvas();
            if (view == nullptr)
                return check(false, "la toile");
            if (state_.lanes().size() < 2)
                return note("une seule ligne : rien à ranger");
            view->closeRoll();
            settle();
            const auto first = state_.lanes()[0].id;
            const auto depthBefore = depth();
            const auto top = view->pointFor(0, 0.0);
            const auto next = view->pointFor(1, 0.0);
            const auto x = view->timelineArea().getX() / 2; // the column of the names
            handDrag(*view, {x, top.y}, {x, next.y + (next.y - top.y) / 4});
            settle();
            const auto at = state_.laneIndex(first);
            check(at && at.value() == 1 && depth() == depthBefore + 1,
                  "la ligne est la deuxième, en une entrée : " + std::to_string(at ? at.value() + 1 : 0));
            while (depth() > depthBefore && bus_.undo().ok())
                settle();
            const auto back = state_.laneIndex(first);
            check(back && back.value() == 0, "Ctrl+Z la remet en tête");
        });

    // A click on a channel shows its notes:
    // in the rack, the piano-roll of its pattern unfolds in the
    // canvas, on its first block.
    add("Gestes : un clic sur un canal dans le rack déplie son piano-roll dans la toile",
        [this, canvas, hand]
        {
            auto* view = canvas();
            auto* rack = dynamic_cast<ui::ChannelRackPanel*>(panel("channel_rack"));
            if (view == nullptr || rack == nullptr)
                return;
            // In the whole run the Mixer may float above it: the rack in front.
            view_.showPage("channel_rack", true);
            view->closeRoll();
            settle();
            int row = -1;
            for (std::size_t index = 0; index < state_.tracks().size(); ++index)
                if (state_.tracks()[index].id == hand->track)
                    row = static_cast<int>(index);
            check(row >= 0, "le canal est dans le rack");
            if (row < 0)
                return;
            // In a long project its row may be below the page: brought into view.
            rack->frameChannel(hand->track);
            settle();
            const auto bounds = rack->channelBounds(row);
            handClick(*rack, {bounds.getRight() - bounds.getHeight(), bounds.getCentreY()});
            settle();
            check(view->rollOpen() && view->rollTrack() == hand->track,
                  "le piano-roll du canal est déplié dans la toile");
            view->closeRoll();
            settle();
        });

    // On a line's name: a click shows its channel's notes once the
    // double-click's delay is over; a double-click renames that line, the
    // view still (review of point c).
    const auto lineName = [this, canvas, hand]() -> std::optional<juce::Point<int>>
    {
        auto* view = canvas();
        const auto index = state_.laneIndex(hand->lane);
        if (view == nullptr || !index)
            return std::nullopt;
        const auto lane = static_cast<int>(index.value());
        return juce::Point<int>{view->timelineArea().getX() / 2, view->pointFor(lane, 0.0).getY()};
    };
    add(
        "Gestes : un clic sur le nom d'une ligne déplie le piano-roll de son canal",
        [this, canvas, lineName]
        {
            auto* view = canvas();
            const auto at = lineName();
            check(view != nullptr && at.has_value(), "la ligne de la main est dans la toile");
            if (view == nullptr || !at.has_value())
                return;
            view->closeRoll();
            settle();
            handClick(*view, *at);
        },
        [canvas, hand]
        {
            auto* view = canvas();
            return view != nullptr && view->rollOpen() && view->rollTrack() == hand->track;
        },
        3000.0);

    const auto renameStarted = std::make_shared<double>(0.0);
    const auto viewBefore = std::make_shared<int>(0);
    add(
        "Gestes : un double-clic sur le nom d'une ligne la renomme, sans déplier ni faire défiler",
        [this, canvas, lineName, renameStarted, viewBefore]
        {
            auto* view = canvas();
            if (view == nullptr)
                return;
            view->closeRoll();
            settle();
            const auto at = lineName();
            if (!at.has_value())
                return;
            *viewBefore = view->firstLane();
            *renameStarted = juce::Time::getMillisecondCounterHiRes();
            handDoubleClick(*view, *at);
        },
        [renameStarted]
        {
            // The rename window, and the delay of a click past.
            return dynamic_cast<juce::AlertWindow*>(juce::Component::getCurrentlyModalComponent()) !=
                       nullptr &&
                   juce::Time::getMillisecondCounterHiRes() - *renameStarted >
                       juce::MouseEvent::getDoubleClickTimeout() + 200.0;
        },
        3000.0);

    add("Gestes : la ligne renommée est la bonne, la vue n'a pas bougé",
        [this, canvas, hand, viewBefore]
        {
            auto* view = canvas();
            auto* dialog = dynamic_cast<juce::AlertWindow*>(juce::Component::getCurrentlyModalComponent());
            const auto* lane = state_.findLane(hand->lane);
            check(dialog != nullptr && lane != nullptr &&
                      dialog->getTextEditorContents("name") == juce::String::fromUTF8(lane->name.c_str()),
                  "la fenêtre renomme la ligne de la main : « " +
                      (dialog != nullptr ? dialog->getTextEditorContents("name").toStdString()
                                         : std::string{}) +
                      " »");
            check(view != nullptr && !view->rollOpen() && view->firstLane() == *viewBefore,
                  "ni piano-roll déplié, ni vue déplacée");
            if (dialog != nullptr)
                dialog->exitModalState(0);
            settle();
        });

    // « + Nouvelle ligne », clicked.
    // When the lines run past the page, the view scrolled to their end first:
    // what is tried is the click, not the scrolling. The bar tells the canvas
    // on the message loop, hence the wait.
    const auto newLineInSight = [canvas]
    {
        auto* view = canvas();
        if (view == nullptr)
            return false;
        const auto y = view->pointFor(view->lanesShown(), 0.0).getY();
        return view->timelineArea().getY() <= y && y < view->timelineArea().getBottom();
    };
    add(
        "Gestes : la toile devant, la ligne « + Nouvelle ligne » amenée à l'écran",
        [this, canvas]
        {
            auto* view = canvas();
            if (view == nullptr)
                return;
            view_.showPage("canvas", true);
            view->closeRoll();
            view->showWholeSong();
            for (auto* child : view->getChildren())
                if (auto* bar = dynamic_cast<juce::ScrollBar*>(child); bar != nullptr && bar->isVertical())
                    bar->setCurrentRangeStart(bar->getMaximumRangeLimit() - bar->getCurrentRangeSize());
        },
        newLineInSight,
        3000.0);

    add("Gestes : un clic sur « + Nouvelle ligne » fait une ligne vide, une entrée ; Ctrl+Z la retire",
        [this, canvas, newLineInSight]
        {
            auto* view = canvas();
            if (view == nullptr)
                return;
            const auto lines = state_.lanes().size();
            const auto depth = bus_.undoDepth();
            const auto at = juce::Point<int>{view->timelineArea().getX() / 2,
                                             view->pointFor(view->lanesShown(), 0.0).getY()};
            check(newLineInSight(), "la ligne « + Nouvelle ligne » est à l'écran");
            handClick(*view, at);
            settle();
            check(state_.lanes().size() == lines + 1,
                  "une ligne de plus : " + std::to_string(state_.lanes().size()));
            check(bus_.undoDepth() == depth + 1, "une entrée d'historique");
            if (state_.lanes().size() != lines + 1)
                return; // nothing of this step's to undo
            check(bus_.undo().ok(), "Ctrl+Z");
            settle();
            check(state_.lanes().size() == lines, "la ligne est retirée");
        });

    // The scroll bar tells the canvas on a later message: the first line is brought back in a step
    // of its own, and the light is clicked only once it is in sight.
    add(
        "Gestes : la toile ramenée à sa première ligne",
        [canvas]
        {
            auto* view = canvas();
            if (view == nullptr)
                return;
            for (auto* child : view->getChildren())
                if (auto* bar = dynamic_cast<juce::ScrollBar*>(child); bar != nullptr && bar->isVertical())
                    bar->setCurrentRangeStart(0.0);
        },
        [canvas]
        {
            auto* view = canvas();
            if (view == nullptr)
                return false;
            const auto y = view->pointFor(0, 0.0).getY();
            return view->timelineArea().getY() <= y && y < view->timelineArea().getBottom();
        },
        3000.0);

    // The light of a line, as FL's: a click silences the
    // line, a right click leaves it alone, a right click on the line already alone gives all back.
    add("Gestes : la lumière d'une ligne, un clic la coupe, un clic droit la laisse seule, un autre rend "
        "tout",
        [this, canvas]
        {
            auto* view = canvas();
            if (view == nullptr)
                return;
            // Alone, a line has nobody to silence: a second one for the step, taken back at its end.
            const auto base = bus_.undoDepth();
            if (state_.lanes().size() < 2)
                check(bus_.execute(std::make_unique<domain::CreateLane>(
                                       domain::LaneId::generate(), "Seconde", state_.lanes().size()))
                          .ok(),
                      "une seconde ligne");
            settle();
            const auto led = view->laneLedBounds(0);
            check(state_.lanes().size() >= 2, "deux lignes au moins");
            check(!led.isEmpty() && view->getLocalBounds().contains(led),
                  "la lumière de la première ligne se voit");
            if (state_.lanes().size() < 2 || led.isEmpty())
                return;
            const auto first = state_.lanes().front().id;
            const auto silenced = [this]
            {
                return static_cast<int>(std::count_if(state_.lanes().begin(),
                                                      state_.lanes().end(),
                                                      [](const domain::Lane& lane) { return lane.muted; }));
            };
            const auto depth = bus_.undoDepth();
            const auto before = silenced();
            const juce::ModifierKeys right{juce::ModifierKeys::rightButtonModifier};

            handClick(*view, led.getCentre());
            settle();
            check(!state_.lanePlays(first), "un clic : la ligne ne joue plus");
            check(bus_.undoDepth() == depth + 1, "une entrée d'historique");
            handClick(*view, led.getCentre());
            settle();
            check(state_.lanePlays(first), "un autre clic la rend");

            handClick(*view, led.getCentre(), right);
            settle();
            check(state_.lanePlays(first) && silenced() == static_cast<int>(state_.lanes().size()) - 1,
                  "un clic droit : elle joue seule, " + std::to_string(silenced()) + " lignes coupées");
            check(bus_.undoDepth() == depth + 3, "le clic droit, une seule entrée");
            handClick(*view, led.getCentre(), right);
            settle();
            check(silenced() == 0, "un clic droit sur la ligne seule : toutes rejouent");

            while (bus_.undoDepth() > depth && bus_.undo().ok())
            {
            }
            settle();
            check(silenced() == before, "Ctrl+Z rend les lignes comme avant");
            while (bus_.undoDepth() > base && bus_.undo().ok())
            {
            }
            settle();
        });

    // Deleting a pattern from its chooser, as FL's pattern menu.
    const auto transport = [this] { return dynamic_cast<ui::TransportPanel*>(panel("transport")); };
    add(
        "Gestes : un clic droit de la main sur le sélecteur de patterns ouvre son menu",
        [this, hand, transport]
        {
            auto* bar = transport();
            if (bar == nullptr)
                return;
            selection_.selectPattern(hand->pattern);
            settle();
            hand->patternsBefore = state_.patterns().size();
            hand->depthBefore = bus_.undoDepth();
            handClick(*bar,
                      bar->patternChooserBounds().getCentre(),
                      juce::ModifierKeys{juce::ModifierKeys::rightButtonModifier});
        },
        modalOpen);

    add(
        "Gestes : « Supprimer « … »… » demande d'abord, et dit combien de blocs partent",
        [this] { chooseMenuItem(juce::String::fromUTF8(u8"Supprimer « "), true); },
        [] {
            return dynamic_cast<juce::AlertWindow*>(juce::Component::getCurrentlyModalComponent()) != nullptr;
        });

    auto blocksOfPattern = std::make_shared<std::size_t>(0);
    add(
        "Gestes : la fenêtre dit les blocs qui partent ; « Supprimer »",
        [this, hand, blocksOfPattern]
        {
            auto* dialog = dynamic_cast<juce::AlertWindow*>(juce::Component::getCurrentlyModalComponent());
            check(dialog != nullptr, "la fenêtre demande");
            if (dialog == nullptr)
                return;
            check(dialog->getName().contains("bloc"),
                  "elle dit les blocs qui partent : « " + dialog->getName().toStdString() + " »");
            *blocksOfPattern = state_.placementsOf(hand->pattern).size();
            check(*blocksOfPattern > 0, "le pattern est posé");
            dialog->exitModalState(1);
        },
        [this, hand] { return state_.findPattern(hand->pattern) == nullptr; });

    add("Gestes : le pattern et ses blocs partis en une entrée ; Ctrl+Z les remet",
        [this, hand, blocksOfPattern]
        {
            check(state_.findPattern(hand->pattern) == nullptr, "le pattern est parti");
            check(state_.patterns().size() + 1 == hand->patternsBefore, "un pattern de moins");
            check(bus_.undoDepth() == hand->depthBefore + 1, "une entrée d'historique");
            while (bus_.undoDepth() > hand->depthBefore && bus_.undo().ok())
            {
            }
            check(bus_.undoDepth() == hand->depthBefore, "Ctrl+Z : l'historique d'avant");
            settle();
            check(state_.findPattern(hand->pattern) != nullptr &&
                      state_.placementsOf(hand->pattern).size() == *blocksOfPattern,
                  "le pattern et ses blocs reviennent");
        });

    // The pattern's length by hand (schema 10): fixed, the
    // notes no longer move it; « Longueur d'après ses notes » gives it back.
    const auto patternMenu = [this, transport]
    {
        auto* bar = transport();
        if (bar != nullptr)
            handClick(*bar,
                      bar->patternChooserBounds().getCentre(),
                      juce::ModifierKeys{juce::ModifierKeys::rightButtonModifier});
    };
    add(
        "Gestes : le menu du sélecteur, de nouveau",
        [this, hand, patternMenu]
        {
            selection_.selectPattern(hand->pattern);
            settle();
            hand->depthBefore = bus_.undoDepth();
            patternMenu();
        },
        modalOpen);

    add(
        "Gestes : « Longueur du pattern… » la fait taper en place, sur le sélecteur, en mesures",
        [this] { chooseMenuItem(juce::String::fromUTF8(u8"Longueur du pattern…")); },
        [this] { return fieldInPlace() != nullptr; });

    add(
        "Gestes : « 1,5 » tapé, Entrée",
        [this]
        {
            check(dynamic_cast<juce::AlertWindow*>(juce::Component::getCurrentlyModalComponent()) == nullptr,
                  "aucune boîte ne s'ouvre");
            answerInPlace("1,5", true);
        },
        [this, hand]
        {
            const auto* pattern = state_.findPattern(hand->pattern);
            return pattern != nullptr && pattern->lengthFixed;
        });

    add("Gestes : le pattern dure une mesure et demie, sa longueur fixée, une entrée",
        [this, hand]
        {
            const auto* pattern = state_.findPattern(hand->pattern);
            const auto bar = state_.beatsPerBar();
            check(pattern != nullptr && std::abs(pattern->lengthBeats - 1.5 * bar) < 1e-9 &&
                      pattern->lengthFixed,
                  "une mesure et demie, fixée : " +
                      std::to_string(pattern != nullptr ? pattern->lengthBeats : 0.0) + " temps");
            check(bus_.undoDepth() == hand->depthBefore + 1, "une entrée d'historique");
        });

    add("Gestes : le menu du sélecteur, une troisième fois", [patternMenu] { patternMenu(); }, modalOpen);

    add(
        "Gestes : « Longueur d'après ses notes » la rend aux notes",
        [this] { chooseMenuItem(juce::String::fromUTF8(u8"Longueur d'après ses notes")); },
        [this, hand]
        {
            const auto* pattern = state_.findPattern(hand->pattern);
            return pattern != nullptr && !pattern->lengthFixed;
        });

    add("Gestes : la longueur suit de nouveau les notes ; deux Ctrl+Z rendent celle d'avant",
        [this, hand]
        {
            const auto* pattern = state_.findPattern(hand->pattern);
            check(pattern != nullptr &&
                      std::abs(pattern->lengthBeats -
                               ui::patternFit::fittedLength(*pattern, state_.beatsPerBar())) < 1e-9,
                  "la fin de sa dernière note : " +
                      std::to_string(pattern != nullptr ? pattern->lengthBeats : 0.0) + " temps");
            check(bus_.undoDepth() == hand->depthBefore + 2, "deux entrées d'historique");
            while (bus_.undoDepth() > hand->depthBefore && bus_.undo().ok())
            {
            }
            settle();
            check(bus_.undoDepth() == hand->depthBefore, "l'historique d'avant");
        });

    // The ruler, as FL: the left button drags the playhead,
    // the right one draws the loop, a right-click alone takes it away.
    add("Gestes : la tête suit la main glissée dans la règle ; un clic droit glissé y trace la boucle ; un "
        "clic "
        "droit seul l'enlève",
        [this, canvas]
        {
            auto* view = canvas();
            if (view == nullptr)
                return;
            press("SONG");
            settle();
            view->showWholeSong();
            settle();
            const auto ruler = view->rulerBounds();
            const auto at = [view, ruler](double beats)
            { return juce::Point<int>{view->pointFor(0, beats).getX(), ruler.getCentreY()}; };
            const auto bar = state_.beatsPerBar();

            handDrag(*view, at(0.0), at(2.0 * bar));
            settle();
            check(std::abs(state_.transport().positionBeats - 2.0 * bar) < 1.01,
                  "la tête au temps " + std::to_string(state_.transport().positionBeats) +
                      ", la main au temps " + std::to_string(2.0 * bar));

            const juce::ModifierKeys right{juce::ModifierKeys::rightButtonModifier};
            handDrag(*view, at(bar), at(3.0 * bar), right);
            settle();
            const auto& transport = state_.transport();
            check(transport.looping, "une boucle");
            check(std::abs(transport.loopStartBeats - bar) < 1e-9 &&
                      std::abs(transport.loopEndBeats - 3.0 * bar) < 1e-9,
                  "de " + std::to_string(transport.loopStartBeats) + " à " +
                      std::to_string(transport.loopEndBeats));

            handClick(*view, at(bar), right);
            settle();
            check(!state_.transport().looping, "le clic droit seul l'enlève");
        });

    // At the end of the song: as FL, the playhead comes back
    // to the start once nothing is left to play, and playback goes on.
    auto songEnd = std::make_shared<double>(0.0);
    auto playedAt = std::make_shared<double>(0.0);
    add(
        "Gestes : en SONG, la lecture lancée une mesure avant la fin du morceau",
        [this, songEnd, playedAt]
        {
            press("SONG");
            settle();
            double end = 0.0;
            for (const auto& placement : state_.arrangement())
                end = std::max(end, placement.startBeats + state_.playedLength(placement));
            *songEnd = end;
            note("le morceau finit au temps " + std::to_string(end));
            static_cast<void>(bus_.execute(
                std::make_unique<domain::TransportSetPosition>(std::max(0.0, end - state_.beatsPerBar()))));
            static_cast<void>(bus_.execute(std::make_unique<domain::TransportPlay>()));
            *playedAt = juce::Time::getMillisecondCounterHiRes();
        },
        [playedAt] { return juce::Time::getMillisecondCounterHiRes() - *playedAt > 4000.0; },
        6000.0);

    add("Gestes : passé le dernier bloc, la tête est revenue au début et la lecture continue",
        [this, songEnd]
        {
            const auto position = clock_.positionBeats();
            note("la tête au temps " + std::to_string(position) +
                 ", en lecture : " + (clock_.isPlaying() ? "oui" : "non"));
            check(clock_.isPlaying(), "la lecture continue");
            check(position < *songEnd,
                  "la tête est revenue avant la fin du morceau (" + std::to_string(*songEnd) + ")");
            static_cast<void>(bus_.execute(std::make_unique<domain::TransportStop>()));
            settle();
        });

    addToolSteps();

    // The channel rack as FL lays it out: mute, solo,
    // volume, pan and output on each row, and a sampler's steps.
    // The rack's page in front: a page window left open earlier (the mixer, in
    // --verify) may cover it.
    const auto rack = [this]
    {
        view_.showPage("channel_rack", true);
        return dynamic_cast<ui::ChannelRackPanel*>(panel("channel_rack"));
    };
    const auto rowOf = [this](domain::TrackId id)
    {
        const auto& tracks = state_.tracks();
        const auto found = std::find_if(
            tracks.begin(), tracks.end(), [id](const domain::Track& track) { return track.id == id; });
        return found == tracks.end() ? -1 : static_cast<int>(found - tracks.begin());
    };
    using Part = ui::ChannelRackPanel::Part;

    add("Rack : M puis S cliqués par la main sur la ligne du canal, une entrée chacun",
        [this, hand, rack, rowOf]
        {
            auto* view = rack();
            const auto row = rowOf(hand->track);
            if (view == nullptr || row < 0)
                return;
            view->frameChannel(hand->track);
            settle();
            const auto depth = bus_.undoDepth();
            handClick(*view, view->partBounds(row, Part::mute).getCentre());
            settle();
            check(state_.findTrack(hand->track)->muted, "le canal est muet");
            handClick(*view, view->partBounds(row, Part::solo).getCentre());
            settle();
            check(state_.findTrack(hand->track)->soloed, "le canal est en solo");
            check(bus_.undoDepth() == depth + 2, "deux entrées d'historique");
            while (bus_.undoDepth() > depth && bus_.undo().ok())
            {
            }
            check(bus_.undoDepth() == depth, "Ctrl+Z, deux fois : l'historique d'avant");
            settle();
            check(!state_.findTrack(hand->track)->muted && !state_.findTrack(hand->track)->soloed,
                  "ni muet ni en solo");
        });

    add("Rack : le volume tiré vers le haut, le pan vers le bas ; une entrée chacun ; double-clic remet le "
        "pan",
        [this, hand, rack, rowOf]
        {
            auto* view = rack();
            const auto row = rowOf(hand->track);
            if (view == nullptr || row < 0)
                return;
            view->frameChannel(hand->track);
            settle();
            const auto before = *state_.findTrack(hand->track);
            const auto depth = bus_.undoDepth();
            const auto volume = view->partBounds(row, Part::volume).getCentre();
            handDrag(*view, volume, volume - juce::Point<int>{0, 20});
            settle();
            const auto& after = *state_.findTrack(hand->track);
            check(after.volumeDb > before.volumeDb,
                  "le volume monte : " + std::to_string(before.volumeDb) + " -> " +
                      std::to_string(after.volumeDb));
            const auto pan = view->partBounds(row, Part::pan).getCentre();
            handDrag(*view, pan, pan + juce::Point<int>{0, 20});
            settle();
            check(state_.findTrack(hand->track)->pan < before.pan, "le pan part à gauche");
            check(bus_.undoDepth() == depth + 2, "une entrée par geste");
            handDoubleClick(*view, pan);
            settle();
            check(state_.findTrack(hand->track)->pan == 0.0, "le double-clic remet le pan au milieu");
            while (bus_.undoDepth() > depth && bus_.undo().ok())
            {
            }
            settle();
            check(state_.findTrack(hand->track)->volumeDb == before.volumeDb, "Ctrl+Z rend le volume");
        });

    // The bar follows the hand along it, and the hand that
    // overshot its top brings it down at the first step back.
    add("Rack : le volume suit la main le long de la barre ; tiré au-delà du haut, il redescend dès que la "
        "main revient",
        [this, hand, rack, rowOf]
        {
            auto* view = rack();
            const auto row = rowOf(hand->track);
            if (view == nullptr || row < 0)
                return;
            view->frameChannel(hand->track);
            settle();
            const auto before = state_.findTrack(hand->track)->volumeDb;
            const auto depth = bus_.undoDepth();
            const auto volume = view->partBounds(row, Part::volume).getCentre();
            handDrag(*view, volume, volume + juce::Point<int>{8, 0});
            settle();
            const auto along = state_.findTrack(hand->track)->volumeDb;
            check(along > before,
                  "vers la droite, le volume monte : " + std::to_string(before) + " -> " +
                      std::to_string(along));

            const auto pressed = juce::ModifierKeys{juce::ModifierKeys::leftButtonModifier};
            // A press of its own, a second later: not the second click of a double-click.
            handTime_ += 1000;
            handMove(*view, volume);
            handMove(*view, volume, pressed);
            for (int y = 1; y <= 150; ++y)
                handMove(*view, volume - juce::Point<int>{0, y}, pressed);
            const auto top = state_.findTrack(hand->track)->volumeDb;
            for (int y = 149; y >= 140; --y)
                handMove(*view, volume - juce::Point<int>{0, y}, pressed);
            handMove(*view, volume - juce::Point<int>{0, 140});
            settle();
            const auto back = state_.findTrack(hand->track)->volumeDb;
            check(top == domain::ProjectState::maxVolumeDb, "tout en haut : " + std::to_string(top));
            check(back < top, "dix pixels plus bas, il redescend : " + std::to_string(back));
            check(bus_.undoDepth() == depth + 2, "une entrée par geste");
            while (bus_.undoDepth() > depth && bus_.undo().ok())
            {
            }
            settle();
            check(state_.findTrack(hand->track)->volumeDb == before, "Ctrl+Z rend le volume");
        });

    auto sampler = std::make_shared<domain::TrackId>();
    add("Rack : un canal sampler, ses pas dans le pattern choisi",
        [this, hand, rack, rowOf, sampler]
        {
            auto* view = rack();
            const auto file = folder_.getChildFile("outils-sample.wav");
            if (view == nullptr || !file.existsAsFile())
                return;
            const auto sample = samples_.import(file);
            check(sample.ok(), "le sample entre dans le projet");
            if (!sample.ok())
                return;
            *sampler = domain::TrackId::generate();
            std::vector<std::unique_ptr<domain::Command>> commands;
            commands.push_back(std::make_unique<domain::AddTrack>(*sampler, "Rack sampler", 0.0));
            commands.push_back(std::make_unique<domain::SetTrackSample>(*sampler, sample.value()));
            domain::GroupOptions group{};
            group.label = "rack : un sampler";
            check(bus_.executeGroup(std::move(commands), group).ok(), "un canal sampler");
            selection_.selectPattern(hand->pattern);
            settle();
            check(!view->stepBounds(rowOf(*sampler), 3).isEmpty(), "ses pas sont à l'écran");
            // The steps are numbered, and a sound that arrives on a channel is shown.
            check(!view->rulerBounds().isEmpty() &&
                      view->rulerBounds().getBottom() <= view->stepBounds(rowOf(*sampler), 0).getY(),
                  "les temps sont numérotés au-dessus des pas");
            check(view->swapShown() == std::optional{*sampler}, "le canal qui reçoit un son s'allume");
        });

    add("Rack : quatre pas peints d'un glisser, une entrée ; un clic en éteint un ; Ctrl+Z",
        [this, hand, rack, rowOf, sampler]
        {
            auto* view = rack();
            const auto row = rowOf(*sampler);
            if (view == nullptr || view->stepBounds(row, 3).isEmpty())
                return;
            view->frameChannel(*sampler);
            settle();
            const auto steps = [this, hand, sampler]
            {
                const auto* pattern = state_.findPattern(hand->pattern);
                const auto* clip = pattern != nullptr ? pattern->findClipForTrack(*sampler) : nullptr;
                return clip != nullptr ? clip->notes.size() : std::size_t{0};
            };
            const auto depth = bus_.undoDepth();
            handDrag(*view, view->stepBounds(row, 0).getCentre(), view->stepBounds(row, 3).getCentre());
            settle();
            check(steps() == 4, "quatre pas allumés : " + std::to_string(steps()));
            check(bus_.undoDepth() == depth + 1, "une entrée d'historique");
            handClick(*view, view->stepBounds(row, 1).getCentre());
            settle();
            check(steps() == 3, "un clic sur un pas allumé l'éteint : " + std::to_string(steps()));
            check(bus_.undoDepth() == depth + 2, "deux entrées d'historique");
            while (bus_.undoDepth() > depth && bus_.undo().ok())
            {
            }
            check(bus_.undoDepth() == depth, "Ctrl+Z, deux fois : l'historique d'avant");
            settle();
            check(steps() == 0, "les pas sont partis");
        });

    add(
        "Rack : un clic sur la sortie du canal ouvre ses choix",
        [this, sampler, rack, rowOf]
        {
            if (auto* view = rack(); view != nullptr && view->frameChannel(*sampler))
                handClick(*view, view->partBounds(rowOf(*sampler), Part::output).getCentre());
        },
        modalOpen);

    add(
        "Rack : « Master » choisi au menu de la sortie",
        [this] { chooseMenuItem("Master"); },
        [] { return juce::Component::getCurrentlyModalComponent() == nullptr; });

    // « Nouvel insert » (as FL): an insert named after the
    // channel, made and chosen in one entry.
    auto insertDepth = std::make_shared<std::size_t>(0);
    add(
        "Rack : la sortie du canal, de nouveau",
        [this, sampler, rack, rowOf, insertDepth]
        {
            check(state_.findTrack(*sampler) != nullptr && state_.findTrack(*sampler)->output.isNil(),
                  "sa sortie est le master");
            *insertDepth = bus_.undoDepth();
            if (auto* view = rack(); view != nullptr && view->frameChannel(*sampler))
                handClick(*view, view->partBounds(rowOf(*sampler), Part::output).getCentre());
        },
        modalOpen);

    add(
        "Rack : « Nouvel insert », le dernier choix du menu",
        [this] { chooseMenuItem("Nouvel insert"); },
        [this, sampler]
        {
            const auto* track = state_.findTrack(*sampler);
            return track != nullptr && !track->output.isNil();
        });

    add("Rack : un insert au nom du canal, le canal y sort, une entrée ; « → 1 … » dans le rack",
        [this, sampler, insertDepth]
        {
            const auto* track = state_.findTrack(*sampler);
            if (track == nullptr)
                return check(false, "le canal sampler");
            const auto index = state_.busIndex(track->output);
            check(index && state_.buses()[index.value()].name == track->name,
                  "l'insert porte le nom du canal");
            const auto label = ui::inserts::label(state_, track->output);
            check(index && label == std::to_string(index.value() + 1) + " " + track->name,
                  "il se dit par son numéro : « " + label + " »");
            check(bus_.undoDepth() == *insertDepth + 1, "une entrée d'historique");
        });

    // A sampler in the piano roll (as FL): a double-click in its band unfolds it, the
    // step its first click painted taken back; a note written five semitones over its root.
    add("Gestes : un double-clic dans la bande du sampler déplie son piano-roll, sans pas peint ; une note "
        "cinq demi-tons au-dessus de sa racine",
        [this, canvas, hand, sampler]
        {
            static_cast<void>(view_.showPage("canvas", true));
            settle();
            auto* view = canvas();
            const auto* track = state_.findTrack(*sampler);
            if (view == nullptr || track == nullptr)
                return check(false, "la toile et le sampler");
            static_cast<void>(handKey(juce::KeyPress{juce::KeyPress::escapeKey}));
            selection_.selectPattern(hand->pattern);
            selection_.selectTrack(*sampler);
            const auto depthBefore = depth();
            // One step written, for the sampler's band to be in the block.
            auto row = ui::patternEditing::rowFor(state_, hand->pattern, *sampler);
            auto opening = std::move(row.opening);
            domain::Note step{};
            step.id = domain::NoteId::generate();
            step.pitch = track->channelPitch;
            step.startBeats = 0.0;
            step.lengthBeats = 0.25;
            opening.push_back(std::make_unique<domain::AddNote>(row.clipId, step));
            domain::GroupOptions group{};
            group.label = "gestes : un pas du sampler";
            check(bus_.executeGroup(std::move(opening), group).ok(), "un pas du sampler");
            settle();
            view->frameBlock(hand->block);
            settle();
            const auto empty = noteInSight(*view, hand->block, *sampler, 2.0, track->channelPitch);
            if (!empty.has_value())
                return check(false, "une place vide de la bande du sampler à l'écran");
            const auto written = depth();
            handDoubleClick(*view, *empty);
            settle();
            check(view->rollOpen() && view->rollTrack() == *sampler, "le piano-roll du sampler est déplié");
            const auto* pattern = state_.findPattern(hand->pattern);
            const auto* clip = pattern != nullptr ? pattern->findClipForTrack(*sampler) : nullptr;
            check(clip != nullptr && clip->notes.size() == 1 && depth() == written,
                  "le pas du premier clic est repris : " +
                      std::to_string(clip != nullptr ? clip->notes.size() : 0) + " pas");
            const auto above = noteInSight(*view, hand->block, *sampler, 1.0, track->channelPitch + 5);
            if (!above.has_value())
                return check(false, "cinq demi-tons au-dessus de la racine, à l'écran");
            const auto chosen = !view->selected().empty();
            handClick(*view, *above);
            settle();
            // Blocks an earlier step left chosen: that click let them go; the next one writes.
            clip = state_.findPattern(hand->pattern)->findClipForTrack(*sampler);
            if (chosen && clip != nullptr && clip->notes.size() == 1)
                if (const auto again =
                        noteInSight(*view, hand->block, *sampler, 1.5, track->channelPitch + 5);
                    again.has_value())
                {
                    handClick(*view, *again);
                    settle();
                }
            clip = state_.findPattern(hand->pattern)->findClipForTrack(*sampler);
            check(clip != nullptr && std::any_of(clip->notes.begin(),
                                                 clip->notes.end(),
                                                 [&](const domain::Note& note)
                                                 { return note.pitch == track->channelPitch + 5; }),
                  "une note cinq demi-tons au-dessus de la racine");
            static_cast<void>(handKey(juce::KeyPress{juce::KeyPress::escapeKey}));
            while (depth() > depthBefore && bus_.undo().ok())
                settle();
        });

    add("Rack : le canal sampler retiré",
        [this, sampler]
        {
            // Choosing the output it already had may or may not leave an entry.
            while (state_.findTrack(*sampler) != nullptr && bus_.undo().ok())
            {
            }
            settle();
            check(state_.findTrack(*sampler) == nullptr, "le canal est parti");
        });

    // The mixer without menus: a knob per bus under
    // each strip, the output in a word.
    auto mixBus = std::make_shared<domain::TrackId>();
    auto mixDepth = std::make_shared<std::size_t>(0);
    // The knob of the send to `bus`: the strip has one per insert.
    const auto sendKnob = [this](juce::Component& strip, domain::TrackId bus) -> juce::Slider*
    {
        const auto tip = juce::String::fromUTF8("Envoi vers ") +
                         juce::String::fromUTF8(ui::inserts::label(state_, bus).c_str());
        for (int index = 0;; ++index)
        {
            auto* slider = childOfType<juce::Slider>(strip, index);
            if (slider == nullptr || slider->getTooltip() == tip)
                return slider;
        }
    };
    const auto outputButton = [](juce::Component& strip) -> juce::Button*
    {
        for (auto* child : strip.getChildren())
        {
            if (auto* found = dynamic_cast<juce::TextButton*>(child);
                found != nullptr && found->getButtonText().startsWith(juce::String::fromUTF8(u8"→")))
                return found;
        }
        return nullptr;
    };
    add("Mixer : un bus neuf ; sous la tranche du canal, un potard d'envoi vers lui, sans menu",
        [this, hand, mixBus, mixDepth, sendKnob]
        {
            view_.showPage("mixer", true);
            settle();
            *mixDepth = bus_.undoDepth();
            const auto before = state_.buses().size();
            press(juce::String::fromUTF8("＋ Nouvel insert"));
            settle();
            check(state_.buses().size() == before + 1, "un bus");
            if (state_.buses().size() != before + 1)
                return;
            *mixBus = state_.buses().back().id;
            if (auto* mixer = dynamic_cast<ui::MixerPanel*>(panel("mixer")))
                mixer->showStrip(hand->track);
            settle();
            auto* strip = mixerStrip(hand->track);
            check(strip != nullptr && childOfType<juce::ComboBox>(*strip) == nullptr,
                  "la tranche n'a plus de menu");
            check(strip != nullptr && sendKnob(*strip, *mixBus) != nullptr, "un potard d'envoi vers lui");
        });

    add("Mixer : le potard tourné par la main fait l'envoi, en une entrée ; ramené en bas, il le retire",
        [this, hand, mixBus, sendKnob]
        {
            auto* strip = mixerStrip(hand->track);
            auto* knob = strip != nullptr ? sendKnob(*strip, *mixBus) : nullptr;
            if (knob == nullptr)
                return;
            const auto sends = [this, hand, mixBus]
            {
                const auto* track = state_.findTrack(hand->track);
                return track == nullptr
                           ? std::size_t{0}
                           : static_cast<std::size_t>(std::count_if(track->sends.begin(),
                                                                    track->sends.end(),
                                                                    [mixBus](const domain::Send& send)
                                                                    { return send.bus == *mixBus; }));
            };
            const auto depth = bus_.undoDepth();
            const auto bounds = knob->getLocalBounds();
            handDrag(*knob, {bounds.getX() + 1, bounds.getCentreY()}, bounds.getCentre());
            settle();
            check(sends() == 1, "l'envoi est fait");
            check(bus_.undoDepth() == depth + 1, "une entrée d'historique");
            handDrag(*knob, bounds.getCentre(), {bounds.getX() - 20, bounds.getCentreY()});
            settle();
            check(sends() == 0, "ramené en bas, l'envoi est retiré");
        });

    add(
        "Mixer : un clic sur « → Master » ouvre la sortie",
        [this, hand, outputButton]
        {
            auto* strip = mixerStrip(hand->track);
            auto* output = strip != nullptr ? outputButton(*strip) : nullptr;
            check(output != nullptr, "la sortie est dite en un mot");
            if (output != nullptr)
                handClick(*output, output->getLocalBounds().getCentre());
        },
        modalOpen);

    add(
        "Mixer : le bus choisi au menu de la sortie",
        [this, mixBus]
        {
            // « Master », then the inserts by their numbers and names.
            chooseMenuItem(juce::String::fromUTF8(ui::inserts::label(state_, *mixBus).c_str()));
        },
        [] { return juce::Component::getCurrentlyModalComponent() == nullptr; });

    add("Mixer : le canal sort dans le bus ; tout rendu par Ctrl+Z",
        [this, hand, mixBus, mixDepth]
        {
            const auto* track = state_.findTrack(hand->track);
            check(track != nullptr && track->output == *mixBus, "le canal sort dans le bus");
            while (bus_.undoDepth() > *mixDepth && bus_.undo().ok())
            {
            }
            settle();
            check(!state_.isBus(*mixBus), "le bus est parti");
            view_.showPage("mixer", false);
        });

    // The tab row is hidden, the badge says the
    // page in front and Tab, and a click on it opens the wheel.
    add("Onglets : la rangée est masquée, la pastille dit la page de devant, y compris une fois fermée",
        [this]
        {
            check(!view_.tabRowShown(), "la rangée des onglets est masquée par défaut");
            const auto* canvasTab = button(view_, juce::String::fromUTF8(u8"Toile  F5"));
            check(canvasTab == nullptr || !canvasTab->isShowing(), "aucun onglet à l'écran");
            auto& badge = view_.pageBadge();
            check(badge.isShowing(), "la pastille est à l'écran");
            check(badge.getButtonText().contains("Tab"), "la pastille nomme Tab");
            view_.showPage("mixer", true);
            settle();
            check(badge.getButtonText().startsWith("Mixer"),
                  "Mixer devant : « " + badge.getButtonText().toStdString() + " »");
            view_.showPage("mixer", false);
            settle();
            check(badge.getButtonText().startsWith(view_.frontPageTitle()) &&
                      !badge.getButtonText().startsWith("Mixer"),
                  "Mixer fermé : « " + badge.getButtonText().toStdString() + " » dit " +
                      view_.frontPageTitle().toStdString());
            check(view_.hasWindowsMenu(), "« Fenêtres » a des pages à lister");
            auto* menu = button(titleBar_, juce::String::fromUTF8(u8"Fenêtres"));
            check(menu != nullptr && menu->isShowing(), "« Fenêtres » est près de « Fichier »");
        });

    add(
        "Onglets : un clic sur la pastille ouvre la roue",
        [this]
        {
            auto& badge = view_.pageBadge();
            handClick(badge, badge.getLocalBounds().getCentre());
        },
        [this] { return view_.radial().isOpen(); });

    add("Onglets : Échap, joué par la main, ferme la roue",
        [this] {
            check(handKey(juce::KeyPress{juce::KeyPress::escapeKey}) && !view_.radial().isOpen(),
                  "Échap la ferme");
        });

    // The tab row hidden, « Fenêtres » lists every page: the copilot's, which
    // has a tab, is reached from it.
    add(
        "Onglets : rangée masquée, « Fenêtres » ouvert par la main mène à Proof",
        [this]
        {
            view_.showPage("copilot", false);
            settle();
            check(!view_.tabRowShown(), "la rangée est masquée");
            auto* menu = button(titleBar_, juce::String::fromUTF8(u8"Fenêtres"));
            check(menu != nullptr && menu->isShowing(), "« Fenêtres » est près de « Fichier »");
            if (menu != nullptr)
                handClick(*menu, menu->getLocalBounds().getCentre());
        },
        modalOpen);

    add(
        "Onglets : « Proof » choisi au menu, sa page s'ouvre",
        [this]
        {
            const auto pages = view_.windowsMenuPanels();
            const auto found = std::find(pages.begin(), pages.end(), "copilot");
            check(found != pages.end(), "Proof est au menu");
            chooseMenuItem("Proof");
        },
        [this] { return panel("copilot") != nullptr && panel("copilot")->isShowing(); });

    add("Onglets : Fichier > Affichage > Rangée des pages montre la rangée",
        [this]
        {
            titleBar_.runMenuItem(ui::TitleBarView::tabRowItem);
            settle();
            check(view_.tabRowShown(), "la rangée est montrée");
            auto* tab = button(view_, juce::String::fromUTF8(u8"Toile  F5"));
            check(tab != nullptr && tab->isShowing(), "« Toile  F5 » est un onglet à l'écran");
        });

    // « Tranches » is an option of this machine: off by
    // default; switched off while shown, the flux takes its place.
    add("Mixer : Fichier > Affichage > Vue Tranches du Mixer montre « Tranches », puis la retire",
        [this]
        {
            auto* mixer = dynamic_cast<ui::MixerPanel*>(panel("mixer"));
            check(mixer != nullptr, "le Mixer existe");
            if (mixer == nullptr)
                return;
            const auto strips = [this, mixer]
            {
                auto* shown = button(*mixer, "Tranches");
                return shown != nullptr && shown->isVisible();
            };
            check(!strips(), "sans le réglage, pas de « Tranches »");
            titleBar_.runMenuItem(ui::TitleBarView::mixerStripsItem);
            settle();
            check(strips(), "le réglage pris, « Tranches » est là");
            check(suiteSetting_("mixer.strips") == "1", "la machine le garde");
            mixer->showView(ui::MixerPanel::View::strips);
            titleBar_.runMenuItem(ui::TitleBarView::mixerStripsItem);
            settle();
            check(!strips(), "le réglage retiré, « Tranches » n'est plus là");
            check(mixer->view() == ui::MixerPanel::View::flux, "le flux a pris la place des tranches");
            check(suiteSetting_("mixer.strips") == "0", "la machine le garde retiré");
        });

    // The line of the transport at the size the window opens at: a control with no room
    // is taken off whole. Since the « ? » the click may go first; undo and redo stay.
    add("Transport : à la taille d'ouverture, Annuler et Rétablir sont sur la ligne",
        [this]
        {
            auto* line = dynamic_cast<ui::TransportPanel*>(panel("transport"));
            check(line != nullptr && line->undoOnLine(),
                  "Annuler et Rétablir sont posés (largeur de la fenêtre " +
                      std::to_string(window_.getWidth()) + " px)");
        });

    // Six tabs, the other pages in « Fenêtres ».
    add(
        "Onglets : « Fenêtres » ouvert par la main liste les pages hors des onglets",
        [this]
        {
            check(button(view_, "Kit") == nullptr, "« Kit » n'est plus un onglet");
            auto* menu = button(titleBar_, juce::String::fromUTF8(u8"Fenêtres"));
            check(menu != nullptr && menu->isShowing(), "« Fenêtres » est près de « Fichier »");
            if (menu != nullptr)
                handClick(*menu, menu->getLocalBounds().getCentre());
        },
        modalOpen);

    add(
        "Onglets : « Kit » choisi au menu, sa page s'ouvre",
        [this] { chooseMenuItem("Kit"); },
        [this] { return panel("kit") != nullptr && panel("kit")->isShowing(); });

    add("Onglets : la page « Kit » refermée",
        [this]
        {
            view_.showPage("kit", false);
            settle();
            check(panel("kit") == nullptr || !panel("kit")->isShowing(), "la page est fermée");
            titleBar_.runMenuItem(ui::TitleBarView::tabRowItem);
            settle();
            check(!view_.tabRowShown(), "la rangée est masquée de nouveau");
            auto* tab = button(view_, juce::String::fromUTF8(u8"Toile  F5"));
            check(tab == nullptr || !tab->isShowing(), "les onglets ne sont plus à l'écran");
        });

    add("Gestes : Suppr dans le piano-roll retire les notes choisies ; Échap le replie ; le projet rendu à "
        "l'octet",
        [this, canvas, hand, notesOf, ctrl]
        {
            auto* view = canvas();
            const auto* track = state_.findTrack(hand->track);
            if (view == nullptr || track == nullptr)
                return;
            view->frameBlock(hand->block);
            settle();
            if (const auto band = noteInSight(*view, hand->block, hand->track, 3.5, track->channelPitch);
                band.has_value() && !view->rollOpen())
                handDoubleClick(*view, *band);
            settle();
            check(view->rollOpen(), "le piano-roll de Main est déplié");
            static_cast<void>(handKey(ctrl('a')));
            check(handKey(juce::KeyPress{juce::KeyPress::deleteKey}), "Suppr est pris");
            settle();
            check(notesOf() == 0, "les notes sont retirées");
            check(handKey(juce::KeyPress{juce::KeyPress::escapeKey}) && !view->rollOpen(), "Échap replie");

            while (depth() > hand->depth && bus_.undo().ok())
                settle();
            check(domain::json::write(state_.toValue()) == hand->before, "le projet est rendu à l'octet");
            view->showWholeSong();
        });

    // --- the page wheel: Tab held, a glide, the release ----------
    auto wheel = std::make_shared<std::string>();
    const auto tabHeld = std::make_shared<bool>(false);
    const auto pressTab = [this, tabHeld]
    {
        *tabHeld = true;
        view_.setTabDownForTest([tabHeld] { return *tabHeld; });
        return handKey(juce::KeyPress{juce::KeyPress::tabKey});
    };
    const auto releaseTab = [this, tabHeld]
    {
        *tabHeld = false;
        view_.releaseRadial();
    };
    const auto middleOfCanvas = [this, canvas]() -> juce::Point<int>
    {
        auto* view = canvas();
        if (view == nullptr)
            return {};
        view->grabKeyboardFocus();
        handMove(*view, view->getLocalBounds().getCentre());
        return view_.getLocalPoint(view, view->getLocalBounds().getCentre());
    };

    add("Roue : Tab tenu l'ouvre sous la main ; glissée vers « Mixer », relâchée vite, le Mixer vient devant",
        [this, pressTab, releaseTab, middleOfCanvas]
        {
            const auto centre = middleOfCanvas();
            check(pressTab(), "Tab est pris");
            auto& radial = view_.radial();
            check(radial.isOpen() && radial.centre() == centre, "la roue s'ouvre sous la main");
            check(radial.sectors().size() == 8 && radial.sectors()[2].panel == "mixer" &&
                      radial.sectors()[2].key == "F10",
                  "huit secteurs, le Mixer à sa place, avec sa touche");
            // At once, before the wheel has finished appearing.
            handMove(view_, radial.sectorCentre(2));
            check(radial.lit() == std::optional<std::size_t>{2}, "le secteur du Mixer s'éclaire");
            releaseTab();
            check(!radial.isOpen(), "relâchée, la roue part");
            check(view_.frontPage() == "mixer", "le Mixer est devant : " + view_.frontPage());
        });

    add(
        "Roue : relâchée au centre, rien ne change",
        [this, pressTab, wheel]
        {
            *wheel = view_.frontPage();
            check(pressTab(), "Tab est pris");
            handMove(view_, view_.radial().centre());
        },
        // Past a brief press: a held key released in the centre.
        [this] { return juce::Time::getMillisecondCounterHiRes() > 0.0 && view_.radial().isOpen(); },
        3000.0);
    add(
        "Roue : la main revient au centre, tenue, puis relâchée",
        [] {},
        [startedAt = std::make_shared<double>(-1.0)]
        {
            const auto now = juce::Time::getMillisecondCounterHiRes();
            if (*startedAt < 0.0)
                *startedAt = now;
            return now - *startedAt > 400.0;
        },
        3000.0);
    add("Roue : au centre, relâchée : aucune page ne bouge",
        [this, releaseTab, wheel]
        {
            releaseTab();
            check(!view_.radial().isOpen(), "la roue part");
            check(view_.frontPage() == *wheel, "la page devant reste " + *wheel);
        });

    add("Roue : un appui bref la laisse ouverte ; un clic sur « Rack » le met devant ; Échap la ferme",
        [this, pressTab, releaseTab]
        {
            check(pressTab(), "Tab est pris");
            auto& radial = view_.radial();
            handMove(view_, radial.centre());
            releaseTab();
            check(radial.isOpen(), "un appui bref : elle reste");
            handClick(view_, radial.sectorCentre(1));
            check(!radial.isOpen() && view_.frontPage() == "channel_rack", "un clic choisit le Rack");
            check(pressTab(), "Tab, de nouveau");
            releaseTab();
            check(radial.isOpen(), "ouverte");
            check(handKey(juce::KeyPress{juce::KeyPress::escapeKey}) && !radial.isOpen(), "Échap la ferme");
            check(view_.frontPage() == "channel_rack", "rien d'autre n'a bougé");
        });

    add("Roue : dans un champ de texte, Tab ne l'ouvre pas",
        [this, tabHeld]
        {
            juce::TextEditor field;
            view_.addAndMakeVisible(field);
            field.grabKeyboardFocus();
            *tabHeld = true;
            static_cast<void>(handKey(juce::KeyPress{juce::KeyPress::tabKey}));
            check(!view_.radial().isOpen(), "la roue reste fermée, le champ garde la touche");
            *tabHeld = false;
            view_.releaseRadial();
            view_.grabKeyboardFocus();
        });

    addRetouchSteps();
    addSuiteSteps();
    addSampleSteps();
    addMenuSteps();
    addMagnetSteps();
}

} // namespace daw::app
