// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "Verification.h"
#include "daw/domain/Tr.h"
#include "daw/domain/commands/LaneCommands.h"
#include "daw/domain/commands/PatternCommands.h"
#include "daw/domain/commands/SampleCommands.h"
#include "daw/domain/commands/TrackCommands.h"
#include "daw/domain/serialization/Json.h"
#include "daw/ui/model/Magnet.h"
#include "daw/ui/panels/CanvasPanel.h"

#include <algorithm>
#include <cmath>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

// The magnet and Alt, in --verify-gestes. A resolution chosen by the hand from
// its button, what it commands; Alt on a note, an edge, a block, a clip, held from the start or taken during
// the drag; Alt in the void, still the zone.

namespace daw::app
{
namespace
{

// On a line of this step, give or take the arithmetic.
[[nodiscard]] bool onLine(double beats, double step)
{
    const auto lines = beats / step;
    return std::abs(lines - std::round(lines)) < 1e-6;
}

// The magnet's choices by their keys; the menu says their labels (ui::magnet::choices).
constexpr std::string_view menuNone = "Aucun";
constexpr std::string_view menuSixteenth = "1/16";
constexpr std::string_view menuThirtySecond = "1/32";
constexpr std::string_view menuSixteenthTriplet = "1/16 T";

} // namespace

void Verification::addMagnetSteps()
{
    struct Magnet
    {
        domain::TrackId track{};
        domain::PatternId pattern{};
        domain::LaneId lane{};
        domain::PlacementId block{};
        domain::AudioClipId clip{};
        std::string bytes;
        std::size_t depth{0};
        int pitch{72};
    };
    auto run = std::make_shared<Magnet>();

    const auto canvas = [this] { return dynamic_cast<ui::CanvasPanel*>(panel("canvas")); };
    const auto notes = [this, run]
    {
        const auto* pattern = state_.findPattern(run->pattern);
        const auto* row = pattern != nullptr ? pattern->findClipForTrack(run->track) : nullptr;
        return row != nullptr ? row->notes : std::vector<domain::Note>{};
    };
    const auto noteOf = [notes](domain::NoteId id)
    {
        for (const auto& note : notes())
            if (note.id == id)
                return note;
        return domain::Note{};
    };
    // The hand opens the button of the magnet and takes an item.
    const auto chooseMagnet = [this](ui::CanvasPanel& view, std::string_view key)
    {
        const auto button = view.magnetButtonBounds();
        check(button.has_value(), "le bouton « Aimant » est à l'écran");
        if (!button.has_value())
            return;
        handClick(view, button->getCentre());
        const auto& choices = ui::magnet::choices;
        const auto choice = std::find_if(choices.begin(),
                                         choices.end(),
                                         [key](const ui::magnet::Choice& each) { return each.key == key; });
        check(choice != choices.end(), "l'aimant a un choix « " + std::string{key} + " »");
        if (choice != choices.end())
            chooseMenuItem(tr(choice->label));
        // The menu answers once its modal state has ended, on a later message.
        for (int wait = 0; wait < 100 && juce::Component::getCurrentlyModalComponent() != nullptr; ++wait)
            juce::MessageManager::getInstance()->runDispatchLoopUntil(10);
        juce::MessageManager::getInstance()->runDispatchLoopUntil(20);
        settle();
    };
    // Lets go of what is picked: the click in the void writes nothing.
    const auto letGo = [this, run](ui::CanvasPanel& view)
    {
        if (view.pickedNotes().empty())
            return;
        if (const auto at = view.notePointIn(run->block, run->track, 3.5, run->pitch - 5); at.has_value())
            handClick(view, *at);
        settle();
    };
    const auto writeAt = [this, run, notes, letGo](ui::CanvasPanel& view, double beats) -> domain::Note
    {
        letGo(view);
        const auto before = notes();
        const auto at = noteInSight(view, run->block, run->track, beats, run->pitch);
        // A first click may only let go of what the last gesture left chosen: the next one writes.
        for (int click = 0; click < 2 && at.has_value(); ++click)
        {
            handClick(view, *at);
            settle();
            for (const auto& note : notes())
                if (std::none_of(
                        before.begin(), before.end(), [&note](const auto& was) { return was.id == note.id; }))
                    return note;
        }
        check(false, "une note est écrite au temps " + std::to_string(beats));
        return {};
    };

    add("Aimant : un pattern d'une mesure sur une ligne, son piano-roll déplié, l'aimant du roll à 1/16 par "
        "défaut, "
        "celui de la toile à la mesure",
        [this, run, canvas]
        {
            press("SONG");
            run->bytes = domain::json::write(state_.toValue());
            run->depth = bus_.undoDepth();
            run->track = domain::TrackId::generate();
            run->pattern = domain::PatternId::generate();
            run->lane = domain::LaneId::generate();
            run->block = domain::PlacementId::generate();
            std::vector<std::unique_ptr<domain::Command>> commands;
            commands.push_back(std::make_unique<domain::AddTrack>(run->track, "Aimant", 0.0));
            commands.push_back(std::make_unique<domain::CreatePattern>(run->pattern, "Aimant", 4.0, false));
            commands.push_back(std::make_unique<domain::AddPatternTrack>(
                run->pattern, domain::ClipId::generate(), run->track));
            commands.push_back(std::make_unique<domain::CreateLane>(run->lane, "Aimant", 0));
            commands.push_back(
                std::make_unique<domain::PlacePattern>(run->block, run->pattern, 0.0, run->lane));
            domain::GroupOptions group{};
            group.label = "aimant : une ligne et un pattern";
            check(bus_.executeGroup(std::move(commands), group).ok(), "la ligne et le pattern sont créés");
            selection_.selectPattern(run->pattern);
            selection_.selectTrack(run->track);
            static_cast<void>(view_.showPage("canvas", true));
            settle();
            auto* view = canvas();
            if (view == nullptr)
                return check(false, "la toile");
            check(view->magnetKey(true) == "1/16", "le roll à 1/16");
            check(view->magnetKey(false) == "Mesure", "la toile à la mesure");
            view->frameBlock(run->block);
            settle();
            check(writePoint(*view, run->block, run->track, 1.0, run->pitch).has_value() && view->rollOpen(),
                  "le piano-roll est déplié");
            if (const auto shown = view->rollPitches(); shown.has_value())
                run->pitch = shown->second - 1;
        });

    add("Aimant : « 1/32 » choisi par la main : une note s'écrit, s'étire et se décale au 1/32, gardé sur la "
        "machine",
        [this, run, canvas, chooseMagnet, writeAt, noteOf]
        {
            auto* view = canvas();
            if (view == nullptr)
                return check(false, "la toile");
            chooseMagnet(*view, menuThirtySecond);
            check(view->magnetKey(true) == "1/32", "le roll à 1/32");
            check(suiteSetting_ && suiteSetting_("roll.snap") == "1/32", "gardé pour cette machine");
            const auto note = writeAt(*view, 1.01); // the hand a sixteenth's half further, past 1.125
            check(std::abs(note.startBeats - 1.125) < 1e-6 && !onLine(note.startBeats, 0.25),
                  "écrite au 1/32, hors du seizième : " + std::to_string(note.startBeats));

            // The edge, at a line of the magnet the sixteenth does not have: the hand in the middle of
            // the step before 1.625, a pixel either way of a line would give the next one.
            const auto bounds = view->noteBoundsIn(run->block, note.id);
            const auto to = noteInSight(*view, run->block, run->track, 1.4375, run->pitch);
            if (!bounds.has_value() || !to.has_value())
                return check(false, "la note et sa place sont à l'écran");
            handDrag(*view, {bounds->getRight() - 2, bounds->getCentreY()}, *to);
            settle();
            const auto stretched = noteOf(note.id);
            const auto end = stretched.startBeats + stretched.lengthBeats;
            check(onLine(end, 0.125) && !onLine(end, 0.25),
                  "étirée au 1/32 : fin au temps " + std::to_string(end));

            view->grabKeyboardFocus();
            check(handKey(juce::KeyPress{juce::KeyPress::rightKey, juce::ModifierKeys::shiftModifier, 0}),
                  "Maj + droite est prise");
            settle();
            check(std::abs(noteOf(note.id).startBeats - (note.startBeats + 0.125)) < 1e-6,
                  "décalée d'un 1/32 : au temps " + std::to_string(noteOf(note.id).startBeats));
        });

    add("Aimant : « 1/16 T » : une note s'écrit sur les triolets ; « Aucun » : là où est la main",
        [this, run, canvas, chooseMagnet, writeAt]
        {
            auto* view = canvas();
            if (view == nullptr)
                return check(false, "la toile");
            chooseMagnet(*view, menuSixteenthTriplet);
            check(view->magnetKey(true) == "1/16 T", "le roll en triolets");
            const auto triplet = writeAt(*view, 2.2);
            check(onLine(triplet.startBeats, 1.0 / 6.0) && !onLine(triplet.startBeats, 0.25),
                  "écrite sur un triolet : " + std::to_string(triplet.startBeats));

            chooseMagnet(*view, menuNone);
            check(view->magnetKey(true) == "Aucun", "aucun aimant");
            const auto free = writeAt(*view, 3.13);
            check(!onLine(free.startBeats, 1.0 / 64.0),
                  "écrite là où est la main : " + std::to_string(free.startBeats));

            chooseMagnet(*view, menuSixteenth);
            check(view->magnetKey(true) == "1/16", "de retour au seizième");
        });

    add("Alt : une note glissée sans aimant, au pixel ; sans Alt, le même glisser retombe au seizième ; une "
        "entrée",
        [this, run, canvas, writeAt, noteOf, letGo]
        {
            auto* view = canvas();
            if (view == nullptr)
                return check(false, "la toile");
            run->pitch -= 1; // a row of its own: the notes before it are long enough to be under the hand
            const auto note = writeAt(*view, 0.0);
            const auto from = noteInSight(*view, run->block, run->track, note.startBeats, run->pitch);
            if (!from.has_value())
                return check(false, "la note est à l'écran");
            // A sixteenth and a part of it, in pixels: never on a line.
            const auto pixels = static_cast<int>(std::lround(view->beatWidth() * (0.25 * 1.37)));
            const auto to = from->translated(pixels, 0);
            const auto depth = bus_.undoDepth();
            drag(*view, *from, to, false, false, false, true);
            settle();
            const auto freed = noteOf(note.id);
            check(!onLine(freed.startBeats, 0.25), "hors du seizième : " + std::to_string(freed.startBeats));
            check(std::abs(freed.startBeats - pixels / view->beatWidth()) < 2.0 / view->beatWidth(),
                  "sous la main, au pixel : " + std::to_string(freed.startBeats));
            check(bus_.undoDepth() == depth + 1, "une entrée d'historique");
            check(!view->hasZone(), "aucune zone : le glisser a commencé sur une note");

            // A click that trembles, without Alt: the note off its line stays where it is, nothing written.
            const auto trembled = bus_.undoDepth();
            const auto on = noteInSight(*view, run->block, run->track, freed.startBeats, run->pitch);
            if (on.has_value())
                drag(*view, *on, on->translated(1, 0));
            settle();
            check(std::abs(noteOf(note.id).startBeats - freed.startBeats) < 1e-9 &&
                      bus_.undoDepth() == trembled,
                  "un clic qui tremble la laisse où elle est : " +
                      std::to_string(noteOf(note.id).startBeats));
            if (!view->pickedNotes().empty())
                letGo(*view);
            check(bus_.undo().ok(), "Ctrl+Z la remet");
            settle();

            drag(*view, *from, to);
            settle();
            check(onLine(noteOf(note.id).startBeats, 0.25),
                  "sans Alt, au seizième : " + std::to_string(noteOf(note.id).startBeats));
            check(bus_.undo().ok(), "Ctrl+Z la remet");
            settle();
        });

    add("Alt : le bord d'une note l'étire sans aimant",
        [this, run, canvas, writeAt, noteOf]
        {
            auto* view = canvas();
            if (view == nullptr)
                return check(false, "la toile");
            run->pitch -= 1;
            const auto note = writeAt(*view, 3.5);
            const auto bounds = view->noteBoundsIn(run->block, note.id);
            if (!bounds.has_value())
                return check(false, "la note est à l'écran");
            const juce::Point<int> from{bounds->getRight() - 2, bounds->getCentreY()};
            const auto depth = bus_.undoDepth();
            drag(*view,
                 from,
                 from.translated(static_cast<int>(std::lround(view->beatWidth() * 0.34)), 0),
                 false,
                 false,
                 false,
                 true);
            settle();
            const auto stretched = noteOf(note.id);
            check(!onLine(stretched.lengthBeats, 0.25),
                  "hors du seizième : " + std::to_string(stretched.lengthBeats));
            check(stretched.lengthBeats > note.lengthBeats, "plus longue");
            check(bus_.undoDepth() == depth + 1, "une entrée d'historique");
        });

    add("Alt : pris pendant le glisser, il libère ; relâché, l'aimant revient",
        [this, run, canvas, writeAt, noteOf]
        {
            auto* view = canvas();
            if (view == nullptr)
                return check(false, "la toile");
            run->pitch -= 1;
            const auto note = writeAt(*view, 0.5);
            const auto from = noteInSight(*view, run->block, run->track, note.startBeats, run->pitch);
            if (!from.has_value())
                return check(false, "la note est à l'écran");
            auto source = juce::Desktop::getInstance().getMainMouseSource();
            const auto event = [&source, view](juce::Point<int> at, juce::Point<int> down, bool alt)
            {
                const auto now = juce::Time::getCurrentTime();
                const auto mods = juce::ModifierKeys{juce::ModifierKeys::leftButtonModifier |
                                                     (alt ? juce::ModifierKeys::altModifier : 0)};
                return juce::MouseEvent{source,
                                        at.toFloat(),
                                        mods,
                                        juce::MouseInputSource::defaultPressure,
                                        0.0f,
                                        0.0f,
                                        0.0f,
                                        0.0f,
                                        view,
                                        view,
                                        now,
                                        down.toFloat(),
                                        now,
                                        1,
                                        false};
            };
            const auto pixels = static_cast<int>(std::lround(view->beatWidth() * 0.34));
            const auto to = from->translated(pixels, 0);
            view->mouseDown(event(*from, *from, false));
            view->mouseDrag(event(to, *from, false));
            settle();
            check(onLine(noteOf(note.id).startBeats, 0.25), "sans Alt, au seizième");
            view->mouseDrag(event(to.translated(1, 0), *from, true));
            settle();
            check(!onLine(noteOf(note.id).startBeats, 0.25),
                  "Alt pris : hors du seizième, " + std::to_string(noteOf(note.id).startBeats));
            view->mouseDrag(event(to.translated(2, 0), *from, false));
            settle();
            check(onLine(noteOf(note.id).startBeats, 0.25),
                  "Alt relâché : au seizième, " + std::to_string(noteOf(note.id).startBeats));
            view->mouseUp(event(to.translated(2, 0), *from, false));
            settle();
        });

    add("Alt dans le vide du roll : toujours la zone de génération, rien d'écrit",
        [this, run, canvas]
        {
            auto* view = canvas();
            if (view == nullptr)
                return check(false, "la toile");
            const auto from = noteInSight(*view, run->block, run->track, 0.0, run->pitch - 3);
            const auto to = noteInSight(*view, run->block, run->track, 2.0, run->pitch - 5);
            if (!from.has_value() || !to.has_value())
                return check(false, "le vide est à l'écran");
            const auto depth = bus_.undoDepth();
            drag(*view, *from, *to, false, false, false, true);
            settle();
            check(view->hasZone(), "une zone est dessinée");
            check(bus_.undoDepth() == depth, "rien d'écrit");
            check(handKey(juce::KeyPress{juce::KeyPress::escapeKey}), "Échap est pris");
            settle();
            check(!view->hasZone(), "Échap l'efface");
        });

    add("Alt à l'échelle des blocs : un bloc glissé et son bord tiré sans aimant ; un clip audio aussi ; une "
        "entrée "
        "chacun, aucune zone",
        [this, run, canvas]
        {
            auto* view = canvas();
            if (view == nullptr)
                return check(false, "la toile");
            if (view->rollOpen())
                static_cast<void>(handKey(juce::KeyPress{juce::KeyPress::escapeKey}));
            view->showWholeSong();
            const auto edge = view->timelineArea().getCentre().withX(view->timelineArea().getX() + 1);
            for (int notch = 0; notch < 200 && view->beatWidth() < 8.0 && !view->notesGrabbable(); ++notch)
                wheel(*view, edge, 0.1f, false, true);
            check(!view->notesGrabbable(), "à l'échelle des blocs");
            settle();

            const auto length = state_.playedLength(*state_.findPlacement(run->block));
            const auto middle = view->pointFor(0, length / 2.0);
            auto depth = bus_.undoDepth();
            const auto pixels = static_cast<int>(std::lround(view->beatWidth() * 5.37));
            drag(*view, middle, middle.translated(pixels, 0), false, false, false, true);
            settle();
            const auto* moved = state_.findPlacement(run->block);
            check(moved != nullptr && !onLine(moved->startBeats, 0.25),
                  "le bloc hors du seizième : " +
                      (moved != nullptr ? std::to_string(moved->startBeats) : ""));
            check(bus_.undoDepth() == depth + 1, "une entrée d'historique");
            check(!view->hasZone(), "aucune zone : le glisser a commencé sur un bloc");

            if (moved == nullptr)
                return;
            const auto end = view->pointFor(0, moved->startBeats + state_.playedLength(*moved));
            depth = bus_.undoDepth();
            drag(*view, end.translated(-1, 0), end.translated(pixels / 2, 0), false, false, false, true);
            settle();
            const auto* stretched = state_.findPlacement(run->block);
            check(stretched != nullptr &&
                      !onLine(stretched->startBeats + state_.playedLength(*stretched), 0.25),
                  "son bord hors du seizième");
            check(bus_.undoDepth() == depth + 1, "une entrée d'historique");

            // A clip: a second of silence, on the same line, far after the block.
            const auto file = folder_.getChildFile("aimant-clip.wav");
            {
                juce::AudioBuffer<float> silence{1, 48000};
                silence.clear();
                std::unique_ptr<juce::OutputStream> stream = std::make_unique<juce::FileOutputStream>(file);
                juce::WavAudioFormat wav;
                auto writer = wav.createWriterFor(stream,
                                                  juce::AudioFormatWriterOptions{}
                                                      .withSampleRate(48000.0)
                                                      .withNumChannels(1)
                                                      .withBitsPerSample(16));
                check(writer != nullptr && writer->writeFromAudioSampleBuffer(silence, 0, 48000), "le son");
            }
            const auto sample = samples_.import(file);
            check(sample.ok(), "le son entre dans le projet");
            if (!sample.ok())
                return;
            run->clip = domain::AudioClipId::generate();
            check(bus_.execute(std::make_unique<domain::PlaceAudio>(
                                   run->clip, run->track, sample.value(), 64.0, run->lane))
                      .ok(),
                  "le clip est posé");
            settle();
            const auto on = view->pointFor(0, 64.25);
            depth = bus_.undoDepth();
            drag(*view, on, on.translated(pixels, 0), false, false, false, true);
            settle();
            const auto* clip = state_.findAudioClip(run->clip);
            check(clip != nullptr && !onLine(clip->startBeats, 0.25),
                  "le clip hors du seizième : " + (clip != nullptr ? std::to_string(clip->startBeats) : ""));
            check(bus_.undoDepth() == depth + 1, "une entrée d'historique");

            // The knife, with Alt: at the hand.
            view->grabKeyboardFocus();
            check(handKey(juce::KeyPress{'c'}) && view->tool() == ui::CanvasPanel::Tool::slice,
                  "C prend le couteau");
            const auto blocks = state_.arrangement().size();
            const auto* cut = state_.findPlacement(run->block);
            if (cut != nullptr)
            {
                const auto where = view->pointFor(0, cut->startBeats + 0.37 * state_.playedLength(*cut));
                drag(*view, where, where, false, false, false, true);
                settle();
                const auto* left = state_.findPlacement(run->block);
                check(state_.arrangement().size() == blocks + 1 && left != nullptr &&
                          !onLine(left->startBeats + state_.playedLength(*left), 0.25),
                      "le couteau avec Alt coupe sous la main, hors du seizième");
                check(bus_.undo().ok(), "Ctrl+Z le recolle");
                settle();
            }
            check(handKey(juce::KeyPress{'p'}) && view->tool() == ui::CanvasPanel::Tool::draw,
                  "P reprend le crayon");

            // Alt + right, their menus under the mouse.
            view->showWholeSong();
            settle();
            if (clip != nullptr)
                menuUnderPointer(*view,
                                 view->pointFor(0, clip->startBeats + 0.25),
                                 "le clip audio, Alt + clic droit",
                                 true);
            const auto* block = state_.findPlacement(run->block);
            if (block == nullptr)
                return check(false, "le bloc");
            menuUnderPointer(*view,
                             view->pointFor(0, block->startBeats + state_.playedLength(*block) / 2.0),
                             "le bloc, Alt + clic droit",
                             true);
        });

    add("Aimant de la toile : « 1/4 » choisi par la main : un bloc glisse au temps, gardé sur la machine ; "
        "la mesure "
        "de retour",
        [this, run, canvas, chooseMagnet]
        {
            auto* view = canvas();
            if (view == nullptr)
                return check(false, "la toile");
            chooseMagnet(*view, "1/4");
            check(view->magnetKey(false) == "1/4", "la toile au temps");
            check(suiteSetting_ && suiteSetting_("canvas.snap") == "1/4", "gardé pour cette machine");

            const auto* block = state_.findPlacement(run->block);
            if (block == nullptr)
                return check(false, "le bloc");
            const auto before = block->startBeats;
            const auto from = view->pointFor(0, before + state_.playedLength(*block) / 2.0);
            const auto beats = 3;
            drag(*view, from, from.translated(static_cast<int>(std::lround(view->beatWidth() * beats)), 0));
            settle();
            const auto* moved = state_.findPlacement(run->block);
            check(moved != nullptr && std::abs(moved->startBeats - (before + beats)) < 1e-6,
                  "de trois temps, pas à la mesure : " +
                      (moved != nullptr ? std::to_string(moved->startBeats) : std::string{}));

            chooseMagnet(*view, "Mesure");
            check(view->magnetKey(false) == "Mesure", "la toile de nouveau à la mesure");
        });

    add("Dépliage : le roll s'ouvre cadré sur les notes du bloc ; sur huit lignes, les trois plus proches "
        "gardent "
        "leur "
        "nom, les autres un liseré fin, 78 unités au lieu de 126 ; « + Nouvelle ligne » au-dessus du filet",
        [this, run, canvas]
        {
            auto* view = canvas();
            if (view == nullptr)
                return check(false, "la toile");
            if (view->rollOpen())
                static_cast<void>(handKey(juce::KeyPress{juce::KeyPress::escapeKey}));
            settle();

            // Eight lines at least, three over the roll's: what is there counts (the full pass has more).
            const auto indexOfRoll = [this, run]
            {
                const auto& lanes = state_.lanes();
                return static_cast<int>(std::distance(lanes.begin(),
                                                      std::find_if(lanes.begin(),
                                                                   lanes.end(),
                                                                   [run](const domain::Lane& lane)
                                                                   { return lane.id == run->lane; })));
            };
            const auto have = state_.lanes().size();
            const auto over = static_cast<std::size_t>(std::max(0, 3 - indexOfRoll()));
            const auto under = have + over < 8 ? 8 - have - over : std::size_t{0};
            std::vector<std::unique_ptr<domain::Command>> commands;
            for (std::size_t line = 0; line < over + under; ++line)
                commands.push_back(std::make_unique<domain::CreateLane>(domain::LaneId::generate(),
                                                                        "Ligne " + std::to_string(line),
                                                                        line < over ? line : have + line));
            domain::GroupOptions group{};
            group.label = "dépliage : huit lignes";
            check(commands.empty() || bus_.executeGroup(std::move(commands), group).ok(), "huit lignes");
            settle();
            const auto rolled = indexOfRoll();
            const auto lines = static_cast<int>(state_.lanes().size());
            check(rolled >= 3 && lines >= 8,
                  "trois lignes au-dessus du roll, huit au moins : " + std::to_string(rolled) + " et " +
                      std::to_string(lines));

            view->frameBlock(run->block);
            settle();
            const auto* block = state_.findPlacement(run->block);
            check(view->firstBeat() > 1.0, "la vue est loin du début du morceau");
            const auto at = view->notePointIn(run->block, run->track, 1.0, run->pitch);
            if (!at.has_value())
                return check(false, "la rangée est dans la bande");
            doubleClick(*view, *at);
            settle();
            check(view->rollOpen(), "le piano-roll est déplié");
            // The double-click frames the roll on the block's notes, no longer
            // on the time under the hand: the note clicked stays in sight.
            const auto after = view->notePointIn(run->block, run->track, 1.0, run->pitch);
            check(after.has_value() && view->timelineArea().contains(*after),
                  "cadré sur les notes du bloc, la note reste à l'écran : x " + std::to_string(at->x) +
                      " puis " + (after.has_value() ? std::to_string(after->x) : std::string{}));

            auto stack = 0;
            for (auto line = 0; line < lines; ++line)
                if (line != rolled)
                    stack += view->lineHeight(line);
            const auto& tokens = ui::Tokens::builtIn();
            const auto named = tokens.integer("metric.canvas.stackStripsNamed");
            const auto wanted = named * tokens.integer("metric.canvas.stackStrip") +
                                (lines - 1 - named) * tokens.integer("metric.canvas.stackStripThin");
            check(stack == wanted && (lines != 8 || wanted == 78),
                  std::to_string(lines - 1) + " liserés font " + std::to_string(stack) + " unités, pour " +
                      std::to_string(wanted) + " (78 sur huit lignes)");
            const auto thin = 0; // three lines from the roll, a fourth nearer than it below
            check(view->lineHeight(thin) == ui::Tokens::builtIn().integer("metric.canvas.stackStripThin"),
                  "la première ligne est un liseré fin : " + std::to_string(view->lineHeight(thin)));
            const auto beat = block->startBeats + 1.0;
            for (int notch = 0; notch < 100 && view->pointFor(thin, beat).y < view->timelineArea().getY();
                 ++notch)
                wheel(*view, view->pointFor(rolled - 1, beat), 0.1f);
            settle();
            // The name it has no room for is in its tooltip, under the real pointer.
            const auto point = view->pointFor(thin, beat);
            juce::Desktop::getInstance().getMainMouseSource().setScreenPosition(
                view->localPointToGlobal(point).toFloat());
            handMove(*view, point);
            const auto said = static_cast<juce::TooltipClient*>(view)->getTooltip();
            check(said == juce::String::fromUTF8(state_.lanes()[static_cast<std::size_t>(thin)].name.c_str()),
                  "le nom du liseré fin est dans sa bulle : " + said.toStdString());
            parkPointer();

            // The column's hairline does not cross the words of « + Nouvelle ligne »: the lines brought up by
            // the wheel over the strips under the roll.
            const auto area = view->timelineArea();
            const auto wordsInSight = [view, &area]
            {
                const auto shown = view->freshLineBounds();
                return !shown.isEmpty() && shown.getBottom() <= area.getBottom();
            };
            for (int notch = 0; notch < 400 && !wordsInSight(); ++notch)
            {
                const auto next = view->pointFor(rolled + 1, beat);
                wheel(*view, next.y < area.getBottom() ? next : view->pointFor(lines - 1, beat), -0.1f);
            }
            settle();
            const auto words = view->freshLineBounds();
            check(area.getY() <= words.getY() && words.getBottom() <= area.getBottom(),
                  "« + Nouvelle ligne » est à l'écran : " + words.toString().toStdString());
            check(words.getRight() > area.getX(), "ses mots passent la colonne du clavier");
            const auto picture = view->createComponentSnapshot(view->getLocalBounds(), false, 1.0f);
            const auto hairline = ui::Tokens::builtIn().colour("color.border.hairline");
            auto crossed = false;
            for (auto line = words.getY(); line < words.getBottom() - 1; ++line)
                crossed = crossed || picture.getPixelAt(area.getX() - 1, line) == hairline;
            check(!crossed, "le filet de la colonne passe sous les mots");
            if (view->rollOpen())
                static_cast<void>(handKey(juce::KeyPress{juce::KeyPress::escapeKey}));
            settle();
        });

    add("Aimant : tout est défait, le projet à l'octet",
        [this, run]
        {
            while (bus_.undoDepth() > run->depth && bus_.undo().ok())
                settle();
            check(domain::json::write(state_.toValue()) == run->bytes, "le projet comme avant");
        });
}

} // namespace daw::app
