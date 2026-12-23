// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "StemSession.h"
#include "Verification.h"
#include "daw/domain/commands/AddNote.h"
#include "daw/domain/commands/NoteEditCommands.h"
#include "daw/domain/commands/PatternCommands.h"
#include "daw/domain/commands/TrackCommands.h"
#include "daw/domain/commands/TransportCommands.h"
#include "daw/domain/serialization/Json.h"
#include "daw/ui/model/ProofActions.h"
#include "daw/ui/panels/CanvasPanel.h"
#include "daw/ui/panels/CopilotPanel.h"

#include <algorithm>
#include <cmath>
#include <memory>
#include <string>
#include <utility>
#include <vector>

// --verify-chant: the door « Chanter » of the Proof panel, played by
// the window's hand, on the fake singer (the CI's: a sine per note; the real one is measured by
// hand). Run with --chant-modele fake; soulx sings here with the
// folder's model (--chant-dossier), distant on its endpoint (the RunPod key held only then).
//   - a block whose notes sing nothing has no door; lyrics written (note.set_lyrics), the door comes first;
//   - « Chanter »: the phrase sung in another process, laid on a track of its own where the block starts,
//     as long as its notes, in one group of the generator;
//   - « Refuser », the project to the byte; sung again, « Garder », then Ctrl+Z, to the byte.
// - Ctrl+L's field and a phrase stopped in flight by « Annuler ».
// Last, the setting turned off, without writing it (StemSession::turnOffForTest). The project is given back
// to the byte.

namespace daw::app
{
namespace
{

// The fake singer in a few seconds; the real one woken on RunPod (60 to 90 s) or a draft here (minutes).
constexpr double chantTimeoutMs = 60000.0;
constexpr double realChantTimeoutMs = 900000.0;

struct ChantRun
{
    std::string start;
    std::size_t startDepth{0};
    domain::TrackId lead;
    domain::PatternId pattern;
    domain::PlacementId block;
    domain::ClipId row;
    std::vector<domain::NoteId> notes;
    std::string before; // the block and its lyrics, nothing sung
    bool remote{false}; // the phrase asked of the endpoint (--chant-modele distant)
    std::size_t depth{0};
    int cancels{0}; // the singer's « cancelled » before « Annuler »
};

} // namespace

void Verification::buildChant()
{
    using ui::proof::Action;
    auto run = std::make_shared<ChantRun>();
    const auto written = [this] { return domain::json::write(state_.toValue()); };
    const auto proofPanel = [this] { return dynamic_cast<ui::CopilotPanel*>(panel("copilot")); };
    const auto choose = [this, run]
    {
        static_cast<void>(view_.showPage("copilot", true));
        ui::proof::Focus chosen;
        chosen.kind = ui::proof::Focus::Kind::block;
        chosen.placement = run->block;
        chosen.pattern = run->pattern;
        chosen.track = run->lead;
        proof_->setFocus(chosen);
        settle();
    };
    const auto press = [this](juce::Button* button, const std::string& what)
    {
        check(button != nullptr && button->isShowing() && button->isEnabled(),
              "« " + what + " » est à l'écran");
        if (button != nullptr)
            handClick(*button, button->getLocalBounds().getCentre());
        settle();
    };
    const auto sung = [this]() -> const domain::AudioClip*
    {
        for (const auto& clip : state_.audioClips())
            if (const auto* track = state_.findTrack(clip.trackId);
                track != nullptr && track->name == "Lead chanté")
                return &clip;
        return nullptr;
    };
    const auto laid = [this] { return stems_ != nullptr && stems_->laidSong(); };
    const auto ctrlZ = juce::KeyPress{'z', juce::ModifierKeys::ctrlModifier, 0};

    if (stems_ == nullptr || !stems_->sings())
    {
        add("le chanteur de la vérification est là",
            [this] { check(false, "lancer la passe avec --chant-modele fake, soulx ou distant"); });
        return;
    }

    // Three notes at 120 BPM in the default tempo's stead: whatever the tempo, the clip must last the
    // phrase, from the pattern's time 0 to the end of its last note (3 beats).
    add("Chant : un canal « Lead », trois notes dans un bloc posé à la mesure 2",
        [this, run, written]
        {
            run->start = written();
            run->startDepth = depth();
            static_cast<void>(bus_.execute(std::make_unique<domain::TransportStop>()));
            run->lead = domain::TrackId::generate();
            run->pattern = domain::PatternId::generate();
            run->block = domain::PlacementId::generate();
            run->row = domain::ClipId::generate();
            std::vector<std::unique_ptr<domain::Command>> commands;
            commands.push_back(
                std::make_unique<domain::AddTrack>(run->lead, "Lead", 0.0, domain::TrackId::generate()));
            commands.push_back(std::make_unique<domain::CreatePattern>(run->pattern, "Lead", 4.0));
            commands.push_back(std::make_unique<domain::AddPatternTrack>(run->pattern, run->row, run->lead));
            for (const auto& [pitch, start] : {std::pair{64, 0.0}, std::pair{62, 1.0}, std::pair{60, 2.0}})
            {
                domain::Note note{};
                note.id = domain::NoteId::generate();
                note.pitch = pitch;
                note.startBeats = start;
                note.lengthBeats = 1.0;
                run->notes.push_back(note.id);
                commands.push_back(std::make_unique<domain::AddNote>(run->row, note));
            }
            commands.push_back(std::make_unique<domain::PlacePattern>(run->block, run->pattern, 4.0));
            domain::GroupOptions group;
            group.label = "un lead de trois notes";
            check(bus_.executeGroup(std::move(commands), group).ok(), "le bloc est posé");
            settle();
        });

    add("des notes sans paroles : pas de porte « Chanter »",
        [this, choose, proofPanel]
        {
            choose();
            const auto* shown = proofPanel();
            if (shown == nullptr)
                return check(false, "le panneau Proof est ouvert");
            const auto& doors = shown->actionsShown();
            check(!doors.empty(), "le bloc a ses portes");
            check(std::find(doors.begin(), doors.end(), Action::sing) == doors.end(),
                  "« Chanter » n'y est pas");
        });

    // Ctrl+L by the window's hand: the roll unfolded, its notes picked by Ctrl+A, the line typed.
    // The box answers asynchronously: opened in one step, typed in the next, read in a third.
    const auto lyricsOf = [this, run]
    {
        std::vector<std::string> lyrics;
        if (const auto* clip = state_.findClip(run->row))
            for (const auto& note : clip->notes)
                lyrics.push_back(note.lyric);
        return lyrics;
    };
    add(
        "Ctrl+L : sur les notes choisies du roll déplié, la boîte des paroles",
        [this, run]
        {
            auto* view = dynamic_cast<ui::CanvasPanel*>(panel("canvas"));
            if (view == nullptr)
                return check(false, "la toile");
            static_cast<void>(view_.showPage("canvas", true));
            selection_.showNotes(run->lead);
            settle();
            check(view->rollOpen() && view->rollTrack() == run->lead, "le roll du Lead est déplié");
            // The block chosen by a press on its head, as a hand does: the canvas has the keys then.
            const auto area = view->blockArea(run->block);
            handClick(*view, {area.getCentreX(), area.getY() + tokens_.integer("space.xs")});
            settle();
            check(view->selected().size() == 1, "le bloc est choisi");
            check(handKey(juce::KeyPress{'a', juce::ModifierKeys::ctrlModifier, 0}) &&
                      view->pickedNotes().size() == run->notes.size(),
                  "Ctrl+A choisit ses trois notes");
            run->depth = depth();
            check(handKey(juce::KeyPress{'l', juce::ModifierKeys::ctrlModifier, 0}), "Ctrl+L est pris");
        },
        [] {
            return dynamic_cast<juce::AlertWindow*>(juce::Component::getCurrentlyModalComponent()) != nullptr;
        },
        3000.0);

    add(
        "…on tape « night comes - »",
        [this] { answerDialog("lyrics", "night comes -"); },
        [lyricsOf] { return lyricsOf() == std::vector<std::string>{"night", "comes", "-"}; },
        3000.0);

    add("…une syllabe par note, en une entrée ; « Chanter » en tête",
        [this, run, choose, proofPanel, written, lyricsOf]
        {
            check(lyricsOf() == std::vector<std::string>{"night", "comes", "-"},
                  "une syllabe par note, dans l'ordre");
            check(depth() == run->depth + 1, "les paroles sont écrites en une entrée");
            run->before = written();
            run->depth = depth();
            choose();
            const auto* shown = proofPanel();
            check(shown != nullptr && !shown->actionsShown().empty() &&
                      shown->actionsShown().front() == Action::sing,
                  "« Chanter » est la première porte");
        });

    add("« Chanter » : la phrase part au service",
        [this, run, proofPanel, press]
        {
            auto* shown = proofPanel();
            run->remote = stems_->singsRemotely();
            // In PAT: the singing is a clip of the song, Proof goes to SONG when it lands.
            check(bus_.execute(
                          std::make_unique<domain::TransportSetMode>(domain::PlayMode::pattern, run->pattern))
                      .ok(),
                  "en PAT avant de chanter");
            press(shown != nullptr ? shown->actionButton(Action::sing) : nullptr, "Chanter");
            check(stems_->stage() == ui::StemHost::Stage::separating, "Proof chante, la carte le dit");
            check(state_.transport().mode == domain::PlayMode::pattern, "encore en PAT à l'appui");
            note(stems_->status());
        });

    add("…le chant est posé", [] {}, laid, stems_->fakeSinger() ? chantTimeoutMs : realChantTimeoutMs);

    add("…sur une piste « Lead chanté », au début du bloc, long comme ses notes, en une entrée",
        [this, run, sung, proofPanel]
        {
            const auto* clip = sung();
            if (clip == nullptr)
                return check(false, "une piste « Lead chanté » et son clip : " + stems_->status());
            check(std::abs(clip->startBeats - 4.0) < 1e-9, "le clip commence où le bloc commence");
            // Three beats at the project's tempo.
            const auto seconds = 3.0 * 60.0 / state_.tempoAt(4.0);
            note(std::to_string(clip->sample.seconds) + " s pour " + std::to_string(seconds));
            check(std::abs(clip->sample.seconds - seconds) < 0.05, "le clip dure la phrase, à 50 ms près");
            check(depth() == run->depth + 1, "une entrée d'historique");
            check(state_.transport().mode == domain::PlayMode::song,
                  "Proof est passé seul en SONG : le chant s'entend");
            const auto* shown = proofPanel();
            check(stems_->laidRemotely() == run->remote,
                  run->remote ? "chanté avec le modèle distant" : "chanté en brouillon, sur ta machine");
            const auto title = juce::String::fromUTF8(run->remote ? "Chant · avec le modèle distant"
                                                                  : "Chant · brouillon, sur ta machine");
            check(shown != nullptr && shown->cardTitle() == title,
                  "la carte : « " + title.toStdString() + " »");
            note(stems_->status());
        });

    add("« Refuser » : le projet à l'octet",
        [this, run, sung, proofPanel, press, written]
        {
            auto* shown = proofPanel();
            press(shown != nullptr ? &shown->refuseButton() : nullptr, "Refuser");
            check(sung() == nullptr, "la piste est partie");
            check(written() == run->before, "le projet à l'octet");
            check(depth() == run->depth, "l'historique comme avant");
            check(state_.transport().mode == domain::PlayMode::song, "« Refuser » laisse Proof en SONG");
        });

    // A phrase stopped in flight: « Annuler » on the card's bar, nothing laid, the project to the
    // byte.
    add("« Chanter », puis « Annuler » en vol",
        [this, run, choose, proofPanel, press]
        {
            run->cancels = stems_->cancelsHeard();
            choose();
            auto* shown = proofPanel();
            press(shown != nullptr ? shown->actionButton(Action::sing) : nullptr, "Chanter");
            std::function<juce::Button*(juce::Component&)> cancel =
                [&cancel](juce::Component& in) -> juce::Button*
            {
                if (auto* button = dynamic_cast<juce::Button*>(&in);
                    button != nullptr && button->isShowing() && button->getButtonText() == "Annuler")
                    return button;
                for (auto* child : in.getChildren())
                    if (auto* found = cancel(*child))
                        return found;
                return nullptr;
            };
            press(shown != nullptr ? cancel(*shown) : nullptr, "Annuler");
        });

    // Proof lets the phrase go at once; the singer here must say it stopped too, or it sings on for nothing.
    add(
        "…le chant s'arrête",
        [] {},
        [this, run]
        {
            return stems_->stage() != ui::StemHost::Stage::separating &&
                   (run->remote || stems_->cancelsHeard() > run->cancels);
        },
        30000.0);

    add("…rien n'est posé, le projet à l'octet",
        [this, run, sung, written]
        {
            if (!run->remote)
                check(stems_->cancelsHeard() > run->cancels, "le chanteur d'ici a arrêté la phrase");
            check(sung() == nullptr, "aucune piste chantée");
            check(written() == run->before && depth() == run->depth, "le projet et l'historique comme avant");
        });

    add("« Chanter » de nouveau",
        [this, run, choose, proofPanel, press]
        {
            // D4: the singer here stays loaded between two phrases, « Annuler » included.
            if (!run->remote)
                check(stems_->singerKept(), "le chanteur d'ici est resté chargé");
            choose();
            auto* shown = proofPanel();
            press(shown != nullptr ? shown->actionButton(Action::sing) : nullptr, "Chanter");
        });

    add("…le chant est posé", [] {}, laid, stems_->fakeSinger() ? chantTimeoutMs : realChantTimeoutMs);

    add("« Garder », puis Ctrl+Z : le projet à l'octet",
        [this, run, sung, proofPanel, press, written, ctrlZ]
        {
            auto* shown = proofPanel();
            press(shown != nullptr ? &shown->keepButton() : nullptr, "Garder");
            check(sung() != nullptr && !stems_->laidSong(), "gardé : le chant reste, la carte est partie");
            check(handKey(ctrlZ), "Ctrl+Z est pris");
            settle();
            check(sung() == nullptr, "Ctrl+Z retire le chant");
            check(written() == run->before, "le projet à l'octet");
        });

    // The setting turned off, the block and its lyrics still there: the door leaves, and a song
    // asked anyway is refused in words.
    add("le chant éteint : pas de porte « Chanter », une demande refusée et dite",
        [this, run, choose, proofPanel, written, lyricsOf]
        {
            check(written() == run->before && lyricsOf() == std::vector<std::string>{"night", "comes", "-"},
                  "le bloc et ses paroles sont là");
            stems_->turnOffForTest();
            choose();
            const auto* shown = proofPanel();
            check(shown != nullptr && !shown->actionsShown().empty() &&
                      std::find(shown->actionsShown().begin(), shown->actionsShown().end(), Action::sing) ==
                          shown->actionsShown().end(),
                  "« Chanter » n'y est pas");
            stems_->sing(run->row, 4.0);
            settle();
            check(stems_->stage() == ui::StemHost::Stage::failed &&
                      stems_->status().find("Le chant est éteint") != std::string::npos,
                  "« Le chant est éteint : Fichier > Génération > Chanter les mélodies. »");
            check(written() == run->before, "rien n'est écrit");
        });

    add("le projet rendu comme il était",
        [this, run, written]
        {
            while (depth() > run->startDepth && bus_.undo().ok())
            {
            }
            settle();
            check(written() == run->start, "à l'octet");
        });
}

} // namespace daw::app
