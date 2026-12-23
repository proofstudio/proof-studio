// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "Verification.h"
#include "daw/domain/commands/AddNote.h"
#include "daw/domain/commands/LaneCommands.h"
#include "daw/domain/commands/NoteCommands.h"
#include "daw/domain/commands/PatternCommands.h"
#include "daw/domain/commands/SampleCommands.h"
#include "daw/domain/commands/TrackCommands.h"
#include "daw/domain/commands/TransportCommands.h"
#include "daw/domain/serialization/Json.h"
#include "daw/ui/DawLookAndFeel.h"
#include "daw/ui/panels/CanvasPanel.h"
#include "daw/ui/panels/ChannelRackPanel.h"
#include "daw/ui/panels/HistoryPanel.h"

#include <algorithm>
#include <cmath>
#include <memory>
#include <string>
#include <vector>

namespace daw::app
{
namespace
{

[[nodiscard]] int differing(const juce::Image& one, const juce::Image& other)
{
    if (one.getBounds() != other.getBounds())
        return one.getWidth() * one.getHeight();
    auto count = 0;
    for (int y = 0; y < one.getHeight(); ++y)
        for (int x = 0; x < one.getWidth(); ++x)
            count += one.getPixelAt(x, y) != other.getPixelAt(x, y) ? 1 : 0;
    return count;
}

// WCAG's contrast ratio: 1 for the same colour, 21 for black on white.
[[nodiscard]] double contrast(juce::Colour one, juce::Colour other)
{
    const auto luminance = [](juce::Colour colour)
    {
        const auto channel = [](float value)
        {
            return value <= 0.03928f ? static_cast<double>(value) / 12.92
                                     : std::pow((static_cast<double>(value) + 0.055) / 1.055, 2.4);
        };
        return 0.2126 * channel(colour.getFloatRed()) + 0.7152 * channel(colour.getFloatGreen()) +
               0.0722 * channel(colour.getFloatBlue());
    };
    const auto a = luminance(one);
    const auto b = luminance(other);
    return (std::max(a, b) + 0.05) / (std::min(a, b) + 0.05);
}

} // namespace

// Small corrections of the pages, played by --verify-gestes.
// On a line and a block of their own, undone at the end.
void Verification::addRetouchSteps()
{
    const auto canvas = [this] { return dynamic_cast<ui::CanvasPanel*>(panel("canvas")); };

    struct Run
    {
        domain::TrackId track;
        domain::PatternId pattern;
        domain::LaneId lane;
        domain::PlacementId block;
        std::string before;
        std::size_t depth{0};
    };
    auto run = std::make_shared<Run>();

    const juce::KeyPress suppr{juce::KeyPress::deleteKey};
    const juce::KeyPress retour{juce::KeyPress::backspaceKey};
    constexpr int pitch = 60;
    constexpr int voidPitch = 67;

    add("Retouches : une ligne en haut, un bloc de quatre mesures et ses notes, la toile à l'échelle des "
        "blocs",
        [this, canvas, run]
        {
            if (clock_.isPlaying())
                static_cast<void>(bus_.execute(std::make_unique<domain::TransportStop>()));
            press("SONG");
            run->before = domain::json::write(state_.toValue());
            run->depth = depth();

            run->track = domain::TrackId::generate();
            run->pattern = domain::PatternId::generate();
            run->lane = domain::LaneId::generate();
            run->block = domain::PlacementId::generate();
            const auto row = domain::ClipId::generate();
            std::vector<std::unique_ptr<domain::Command>> commands;
            commands.push_back(std::make_unique<domain::AddTrack>(run->track, "Retouche", 0.0));
            commands.push_back(
                std::make_unique<domain::CreatePattern>(run->pattern, "Retouche", 16.0, false));
            commands.push_back(std::make_unique<domain::AddPatternTrack>(run->pattern, row, run->track));
            commands.push_back(std::make_unique<domain::CreateLane>(run->lane, "Retouche", 0));
            for (const auto beat : {0.0, 2.0, 5.0, 9.0, 14.0})
            {
                domain::Note note{};
                note.id = domain::NoteId::generate();
                note.pitch = pitch;
                note.startBeats = beat;
                note.lengthBeats = 1.0;
                commands.push_back(std::make_unique<domain::AddNote>(row, note));
            }
            commands.push_back(
                std::make_unique<domain::PlacePattern>(run->block, run->pattern, 0.0, run->lane));
            domain::GroupOptions group{};
            group.label = "retouches : une ligne et un bloc";
            check(bus_.executeGroup(std::move(commands), group).ok(), "la ligne et le bloc sont créés");
            selection_.selectPattern(run->pattern);
            selection_.selectTrack(run->track);
            static_cast<void>(view_.showPage("canvas", true));
            settle();

            auto* view = canvas();
            if (view == nullptr)
                return check(false, "la toile");
            view->showWholeSong();
            const auto edge = view->timelineArea().getCentre().withX(view->timelineArea().getX() + 1);
            for (int notch = 0; notch < 200 && view->beatWidth() < 8.0 && !view->notesGrabbable(); ++notch)
                wheel(*view, edge, 0.1f, false, true);
            settle();
            const auto area = view->blockArea(run->block);
            check(!view->notesGrabbable() && view->timelineArea().contains(area.getTopLeft()),
                  "le bloc est à l'écran, à l'échelle des blocs");
        });

    // Point 3. Pressed, not yet moved: what the hand sees is what it will see with the hand lifted.
    const auto pressed = [this](ui::CanvasPanel& view, juce::Point<int> at, const std::string& where)
    {
        juce::Image held;
        handHold(view, at, [&] { held = view.createComponentSnapshot(view.getLocalBounds(), true, 1.0f); });
        const auto lifted = view.createComponentSnapshot(view.getLocalBounds(), true, 1.0f);
        const auto changed = differing(held, lifted);
        check(changed == 0, where + " : " + std::to_string(changed) + " pixels de la toile changent");
    };
    add("Retouches : un appui sur un bloc, la main immobile : la toile est déjà ce qu'elle sera main levée",
        [this, canvas, run, pressed]
        {
            auto* view = canvas();
            if (view == nullptr)
                return check(false, "la toile");
            const auto area = view->blockArea(run->block);
            pressed(*view, {area.getCentreX(), area.getY() + tokens_.integer("space.xs")}, "sur sa tête");
            check(view->selected().size() == 1, "l'appui l'a choisi");
            pressed(*view, area.getCentre(), "sur son corps");
        });

    // Point 1. The door of a zone: an action, so a fill of the accent and its word on it.
    add("Retouches : la porte d'une zone en aplat d'accent, son mot lisible",
        [this, canvas]
        {
            auto* view = canvas();
            if (view == nullptr)
                return check(false, "la toile");
            const auto from = view->pointFor(0, 20.5);
            const auto to = view->pointFor(0, 23.5);
            drag(*view, from, to, false, false, false, true);
            check(view->hasZone(), "une zone est tracée");
            const auto door = view->zoneDoor();
            check(!door.isEmpty(), "« Générer » est à son coin");
            if (door.isEmpty())
                return;

            const auto shot = view->createComponentSnapshot(door, true, 1.0f);
            const auto fill = tokens_.colour("color.accent.fill");
            const auto ground = shot.getPixelAt(tokens_.integer("space.xs"), shot.getHeight() / 2);
            check(ground == fill,
                  "son fond est `accent.fill` (" + ground.toDisplayString(false).toStdString() + ")");
            // Inside the capsule's round ends: its corners show the canvas, not its word.
            auto best = 1.0;
            for (int y = 0; y < shot.getHeight(); ++y)
                for (int x = shot.getHeight() / 2; x < shot.getWidth() - shot.getHeight() / 2; ++x)
                    best = std::max(best, contrast(ground, shot.getPixelAt(x, y).withAlpha(1.0f)));
            note("contraste du mot sur son fond : " + std::to_string(best));
            check(best >= 4.5, "son mot se lit (4,5 au moins)");
        });

    add("Retouches : la barre de progression en aplat d'accent",
        [this, canvas]
        {
            auto* view = canvas();
            if (view == nullptr)
                return check(false, "la toile");
            check(handKey(juce::KeyPress{juce::KeyPress::escapeKey}) && !view->hasZone(),
                  "Échap oublie la zone");

            const auto fill = tokens_.colour("color.accent.fill");
            double progress = 0.5;
            juce::ProgressBar bar{progress};
            bar.setPercentageDisplay(false);
            bar.setLookAndFeel(&view_.getLookAndFeel());
            bar.setSize(tokens_.integer("metric.mixer.headerButtonWidth"),
                        tokens_.integer("metric.mixer.rowHeight"));
            const auto drawn = bar.createComponentSnapshot(bar.getLocalBounds(), true, 1.0f);
            bar.setLookAndFeel(nullptr);
            const auto done = drawn.getPixelAt(bar.getWidth() / 4, bar.getHeight() / 2);
            check(done == fill,
                  "sa part faite est `accent.fill` (" + done.toDisplayString(false).toStdString() + ")");
        });

    // The same, with the roll open.
    add("Retouches : le roll déplié, un appui sur la tête du bloc : rien ne change sous la main",
        [this, canvas, run, pressed]
        {
            auto* view = canvas();
            if (view == nullptr)
                return check(false, "la toile");
            selection_.showNotes(run->track);
            settle();
            check(view->rollOpen() && view->rollTrack() == run->track, "le roll du canal est déplié");
            const auto area = view->blockArea(run->block);
            pressed(*view, {area.getCentreX(), area.getY() + tokens_.integer("space.xs")}, "sur sa tête");
            check(view->rollOpen(), "le roll reste déplié");
        });

    // Point 2. A zone is a door, not a choice: Suppr forgets it, and the block chosen stays.
    add("Retouches : une zone tracée à Alt dans le roll déplié, un bloc choisi : Suppr et Retour l'oublient, "
        "rien n'est retiré",
        [this, canvas, run, suppr, retour]
        {
            auto* view = canvas();
            if (view == nullptr)
                return check(false, "la toile");
            check(view->rollOpen() && view->selected().size() == 1, "le roll déplié, le bloc choisi");

            const auto written = domain::json::write(state_.toValue());
            const auto entries = depth();
            const auto drawZone = [&]
            {
                const auto from = noteInSight(*view, run->block, run->track, 0.5, voidPitch);
                const auto to = noteInSight(*view, run->block, run->track, 3.5, voidPitch);
                if (from.has_value() && to.has_value())
                    drag(*view, *from, *to, false, false, false, true);
                settle();
                check(view->hasZone(), "une zone est tracée, le début du bloc dedans");
            };
            for (const auto& [key, name] :
                 {std::pair{suppr, std::string{"Suppr"}}, std::pair{retour, std::string{"Retour"}}})
            {
                drawZone();
                check(handKey(key), name + " est pris");
                check(!view->hasZone(), name + " oublie la zone");
                check(domain::json::write(state_.toValue()) == written && depth() == entries,
                      name + " ne retire rien du projet");
                check(view->blockArea(run->block).getWidth() > 0, name + " laisse le bloc");
            }

            // With notes chosen too, the zone goes first, as with Échap; the next Suppr is theirs.
            check(handKey(juce::KeyPress{'a', juce::ModifierKeys::ctrlModifier, 0}) &&
                      !view->pickedNotes().empty(),
                  "Ctrl+A choisit les notes du roll");
            const auto chosen = view->pickedNotes().size();
            drawZone();
            check(handKey(suppr) && !view->hasZone(), "Suppr oublie d'abord la zone");
            check(domain::json::write(state_.toValue()) == written && depth() == entries,
                  "les notes choisies restent");
            check(view->pickedNotes().size() == chosen, "elles restent choisies");

            // In the prompt, the two keys are the field's: a letter goes, the window and the zone stay.
            drawZone();
            static_cast<void>(view->keyPressed(juce::KeyPress{'g', juce::ModifierKeys::ctrlModifier, 0}));
            auto& field = view->generationBar().field();
            field.setText("abc", false);
            field.moveCaretToEnd();
            static_cast<void>(field.keyPressed(retour));
            check(field.getText() == "ab" && view->generationOpen() && view->hasZone(),
                  "dans la fenêtre, Retour efface une lettre (« " + field.getText().toStdString() + " »)");
            field.moveCaretToTop(false);
            static_cast<void>(field.keyPressed(suppr));
            check(field.getText() == "b" && view->generationOpen() && view->hasZone(),
                  "dans la fenêtre, Suppr efface une lettre (« " + field.getText().toStdString() + " »)");
            const juce::KeyPress echap{juce::KeyPress::escapeKey};
            if (view->generationOpen())
                static_cast<void>(field.keyPressed(echap));
            static_cast<void>(handKey(echap));
            check(!view->generationOpen() && !view->hasZone(), "Échap ferme la fenêtre, puis oublie la zone");
            view->closeRoll();
            settle();
        });

    // Point 4. The widest author, read off the row as it is drawn: its ink, against its font.
    add("Retouches : « générateur » se lit en entier dans l'historique",
        [this, run]
        {
            const auto extra = domain::TrackId::generate();
            std::vector<std::unique_ptr<domain::Command>> commands;
            commands.push_back(std::make_unique<domain::AddTrack>(extra, "Auteur", 0.0));
            domain::GroupOptions group{};
            group.label = "x";
            group.origin.actor = domain::Actor::generator;
            check(bus_.executeGroup(std::move(commands), group).ok(), "une entrée au nom du générateur");

            static_cast<void>(view_.showPage("history", true));
            settle();
            auto* history = dynamic_cast<ui::HistoryPanel*>(panel("history"));
            auto* look = dynamic_cast<ui::DawLookAndFeel*>(&view_.getLookAndFeel());
            if (history != nullptr && look != nullptr)
            {
                const auto row = history->rowArea(0);
                const auto shot = history->createComponentSnapshot(row, true, 1.0f);
                const auto ground = shot.getPixelAt(shot.getWidth() / 2, 0);
                const auto inked = [&](int x)
                {
                    for (int y = 0; y < shot.getHeight(); ++y)
                    {
                        const auto pixel = shot.getPixelAt(x, y);
                        if (std::abs(pixel.getRed() - ground.getRed()) > 12 ||
                            std::abs(pixel.getGreen() - ground.getGreen()) > 12 ||
                            std::abs(pixel.getBlue() - ground.getBlue()) > 12)
                            return true;
                    }
                    return false;
                };
                auto right = shot.getWidth() - 1;
                while (right > 0 && !inked(right))
                    --right;
                auto left = right;
                for (auto gap = 0; left > 0 && gap < tokens_.integer("space.sm"); --left)
                    gap = inked(left - 1) ? 0 : gap + 1;
                left += tokens_.integer("space.sm");
                const auto drawn = right - left + 1;
                const auto needs = juce::GlyphArrangement::getStringWidthInt(
                    look->typography().sans("font.size.caption", "font.weight.regular"),
                    juce::String::fromUTF8("générateur"));
                note("le mot occupe " + std::to_string(drawn) + " px, sa police en demande " +
                     std::to_string(needs));
                // Its last letter is about 4 px, its side bearings about 1.
                check(drawn >= needs - 2, "le mot est entier");
            }
            else
            {
                check(false, "l'historique");
            }
            check(bus_.undo().ok(), "l'entrée défaite");
        });

    // Point 6. What plays: a channel that only carries audio has no synth playing, one with notes has.
    add("Retouches : au rack, un canal qui ne porte que de l'audio dit « audio », des notes en plus : son "
        "synthé",
        [this, run]
        {
            auto* rack = dynamic_cast<ui::ChannelRackPanel*>(panel("channel_rack"));
            if (rack == nullptr)
                return check(false, "le rack");
            const auto entries = depth();
            const auto word = [&]
            {
                const auto* track = state_.findTrack(run->track);
                return track != nullptr ? rack->instrumentName(*track).toStdString() : std::string{};
            };
            const auto notes = [this, run]
            {
                const auto* pattern = state_.findPattern(run->pattern);
                const auto* row = pattern != nullptr ? pattern->findClipForTrack(run->track) : nullptr;
                return row != nullptr ? row->notes.size() : std::size_t{0};
            };
            check(notes() > 0 && word() == "synthé intégré",
                  "des notes sans audio : le synthé (" + word() + ")");

            const auto file = folder_.getChildFile("retouche-clip.wav");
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
            const auto clip = domain::AudioClipId::generate();
            check(bus_.execute(std::make_unique<domain::PlaceAudio>(
                                   clip, run->track, sample.value(), 64.0, run->lane))
                      .ok(),
                  "le clip est posé");
            check(word() == "synthé intégré",
                  "de l'audio et des notes : le synthé les joue (" + word() + ")");

            // Its notes gone, the channel carries audio only.
            const auto* pattern = state_.findPattern(run->pattern);
            const auto* row = pattern != nullptr ? pattern->findClipForTrack(run->track) : nullptr;
            if (row == nullptr)
                return check(false, "la rangée du canal");
            const auto rowId = row->id;
            std::vector<std::unique_ptr<domain::Command>> removing;
            for (const auto& one : row->notes)
                removing.push_back(std::make_unique<domain::RemoveNote>(rowId, one.id));
            domain::GroupOptions group{};
            group.label = "retouches : les notes retirées";
            check(bus_.executeGroup(std::move(removing), group).ok() && notes() == 0,
                  "ses notes sont retirées");
            check(word() == "audio", "de l'audio seul : « audio » (" + word() + ")");

            while (depth() > entries)
                static_cast<void>(bus_.undo());
        });

    add("Retouches : le projet rendu à l'octet",
        [this, run]
        {
            while (depth() > run->depth)
                static_cast<void>(bus_.undo());
            settle();
            check(domain::json::write(state_.toValue()) == run->before, "le projet est celui d'avant");
        });
}

} // namespace daw::app
