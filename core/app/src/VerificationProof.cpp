// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "DirectionSession.h"
#include "KitSession.h"
#include "MixSession.h"
#include "StemSession.h"
#include "Verification.h"
#include "VoiceInput.h"
#include "daw/domain/commands/AddNote.h"
#include "daw/domain/commands/DirectionCommands.h"
#include "daw/domain/commands/PatternCommands.h"
#include "daw/domain/commands/SampleCommands.h"
#include "daw/domain/commands/TrackCommands.h"
#include "daw/domain/commands/TransportCommands.h"
#include "daw/domain/direction/Direction.h"
#include "daw/domain/serialization/Json.h"
#include "daw/ui/panels/CanvasPanel.h"
#include "daw/ui/panels/ChannelRackPanel.h"
#include "daw/ui/panels/CopilotPanel.h"
#include "daw/ui/panels/FluxPanel.h"
#include "daw/ui/panels/MixerPanel.h"

#include <algorithm>
#include <array>
#include <memory>
#include <string>
#include <tuple>

// --verify-proof: the
// Proof panel, played by the hand of the window on a project it builds, with
// no key. Each door: chosen by a click where it lives, the line at the top
// read, the button clicked, the trial read, kept in one group that one undo
// takes back to the byte, or refused and nothing is written. The stems and
// the reference by the CI's filters (--stems-model fake), the mix by the
// rules. Then the order of what is kept, the terminal under the cards whatever
// the height, and a long action that outlives a change of what is chosen.

namespace daw::app
{
namespace
{

using ui::proof::Action;
using Kind = ui::proof::Focus::Kind;

struct ProofRun
{
    domain::TrackId bass;
    domain::TrackId voice;
    domain::PatternId pattern;
    domain::PlacementId placement;
    domain::AudioClipId clip;
    domain::PlacementId drums; // a drum block, laid for the suite and taken back
    std::string before;        // the project, written, before a step that must leave it so
    std::size_t depth{0};
    domain::mix::Axes axes;                        // the mix's, put back after a step changes them
    domain::PlayMode mode{domain::PlayMode::song}; // the transport's, put back after « Humaniser »
    domain::PatternId auditioned;
};

} // namespace

void Verification::buildProof()
{
    auto run = std::make_shared<ProofRun>();
    const auto proofPanel = [this] { return dynamic_cast<ui::CopilotPanel*>(panel("copilot")); };
    const auto canvas = [this] { return dynamic_cast<ui::CanvasPanel*>(panel("canvas")); };
    const auto written = [this] { return domain::json::write(state_.toValue()); };
    const auto laneOf = [this](domain::LaneId lane)
    {
        const auto index = state_.laneIndex(lane);
        return index ? static_cast<int>(index.value()) : 0;
    };
    // A click of the hand on a door of the panel, when it shows it.
    const auto press = [this, proofPanel](Action action)
    {
        auto* shown = proofPanel();
        auto* door = shown != nullptr ? shown->actionButton(action) : nullptr;
        // Which of the three failed, and how much room the doors had (the
        // doors that no longer fit are hidden).
        if (shown != nullptr && (door == nullptr || !door->isShowing() || !door->isEnabled()))
            note("porte : " +
                 std::string{door == nullptr     ? "absente"
                             : door->isShowing() ? "inactive"
                                                 : "cachée"} +
                 ", " + std::to_string(shown->actionsShown().size()) + " voulues, panneau de " +
                 std::to_string(shown->getHeight()) +
                 " px, montré : " + (shown->isShowing() ? "oui" : "non"));
        check(door != nullptr && door->isShowing() && door->isEnabled(),
              "« " + std::string{ui::proof::label(action)} + " » est à l'écran, actif");
        if (door != nullptr)
            handClick(*door, door->getLocalBounds().getCentre());
    };
    const auto pressCard = [this, proofPanel](bool keep)
    {
        auto* shown = proofPanel();
        if (shown == nullptr)
            return check(false, "le panneau Proof est là");
        auto& target = keep ? shown->keepButton() : shown->refuseButton();
        check(target.isShowing(), keep ? "« Garder » est à l'écran" : "« Refuser » est à l'écran");
        handClick(target, target.getLocalBounds().getCentre());
    };
    const auto clickClip = [this, canvas, run, laneOf]
    {
        auto* view = canvas();
        const auto* clip = state_.findAudioClip(run->clip);
        if (view == nullptr || clip == nullptr)
            return check(false, "la toile et le clip");
        const auto lane = clip->laneId != domain::LaneId{} ? clip->laneId
                                                           : domain::ProjectState::laneOfTrack(clip->trackId);
        handClick(*view, playlistBeat(laneOf(lane), clip->startBeats + 1.0));
        settle();
    };
    // Nothing chosen: the « Sélection » tool by its button, then a click in
    // the empty (the pencil would lay a block there).
    const auto emptyClick = [this](ui::CanvasPanel& view)
    {
        handClick(view, view.toolArea(3).getCentre());
        handClick(view, playlistBeat(0, 60.0));
    };
    const auto clickBlock = [this, canvas, run, laneOf]
    {
        auto* view = canvas();
        const auto* placement = state_.findPlacement(run->placement);
        if (view == nullptr || placement == nullptr)
            return check(false, "la toile et le bloc de la 808");
        handClick(*view, playlistBeat(laneOf(placement->laneId), placement->startBeats + 1.0));
    };
    // A button of the card or of the bar, by its text, when it shows.
    const auto shownButton = [proofPanel](const juce::String& text) -> juce::Button*
    {
        auto* shown = proofPanel();
        if (shown == nullptr)
            return nullptr;
        for (auto* child : shown->getChildren())
            if (auto* button = dynamic_cast<juce::TextButton*>(child);
                button != nullptr && button->isShowing() && button->getButtonText() == text)
                return button;
        return nullptr;
    };
    const auto click = [this](juce::Button* button, const std::string& what)
    {
        check(button != nullptr, "« " + what + " » est à l'écran");
        if (button != nullptr)
            handClick(*button, button->getLocalBounds().getCentre());
    };

    // The front door first, on the project the run opened empty.
    addFrontDoorSteps();

    add(
        "un projet : une 808 de deux mesures, un clip audio d'une voix ; le panneau Proof à l'écran",
        [this, run]
        {
            run->bass = domain::TrackId::generate();
            run->voice = domain::TrackId::generate();
            run->pattern = domain::PatternId::generate();
            run->placement = domain::PlacementId::generate();
            run->clip = domain::AudioClipId::generate();
            const auto row = domain::ClipId::generate();

            std::vector<std::unique_ptr<domain::Command>> commands;
            commands.push_back(
                std::make_unique<domain::AddTrack>(run->bass, "808", 0.0, domain::TrackId::generate()));
            commands.push_back(std::make_unique<domain::SetTrackRole>(run->bass, domain::MixRole::bass));
            commands.push_back(std::make_unique<domain::CreatePattern>(run->pattern, "808", 8.0));
            commands.push_back(std::make_unique<domain::AddPatternTrack>(run->pattern, row, run->bass));
            const std::array<std::pair<int, double>, 6> notes{
                {{45, 0.0}, {45, 1.5}, {48, 3.0}, {43, 4.0}, {45, 5.5}, {40, 7.0}}};
            for (const auto& [pitch, start] : notes)
            {
                domain::Note note{};
                note.id = domain::NoteId::generate();
                note.pitch = pitch;
                note.velocity = 100;
                note.startBeats = start;
                note.lengthBeats = 0.75;
                commands.push_back(std::make_unique<domain::AddNote>(row, note));
            }
            commands.push_back(std::make_unique<domain::PlacePattern>(run->placement, run->pattern, 0.0));

            const auto song = folder_.getChildFile("voix.wav");
            writeSong(song, 4.0);
            const auto sample = samples_.import(song);
            check(sample.ok(), "la voix entre dans le magasin du projet");
            if (sample)
            {
                commands.push_back(
                    std::make_unique<domain::AddTrack>(run->voice, "Voix", 0.0, domain::TrackId::generate()));
                commands.push_back(
                    std::make_unique<domain::PlaceAudio>(run->clip, run->voice, sample.value(), 16.0));
            }
            domain::GroupOptions group;
            group.label = "le projet de --verify-proof";
            check(bus_.executeGroup(std::move(commands), group).ok(), "le projet s'écrit");
            bus_.clearHistory();
            static_cast<void>(view_.showPage("copilot", true));
            settle();
        },
        // The copilot settled: a process started without a key would say
        // « avec le modèle distant » only once connected.
        [this, proofPanel]
        {
            return proofPanel() != nullptr && proofPanel()->isShowing() &&
                   copilot_.status() != ui::CopilotHost::Status::starting;
        },
        60000.0);

    add("rien de choisi : la ligne dit le morceau, ses cinq portes, chacune sur la machine",
        [this, canvas, proofPanel, emptyClick]
        {
            auto* view = canvas();
            if (view == nullptr)
                return check(false, "la toile est là");
            emptyClick(*view);
            settle();
            auto* shown = proofPanel();
            if (shown == nullptr)
                return check(false, "le panneau Proof est là");
            check(shown->headline().title == "Le morceau", "« " + shown->headline().title + " »");
            check(
                shown->actionsShown() ==
                    std::vector<Action>{
                        Action::readSong, Action::startFromSong, Action::mixSong, Action::kit, Action::buses},
                "les portes du morceau, « Lire mon morceau » en tête, sans « Arranger » tant qu'aucune "
                "référence n'a de sections");
            check(shown->actionWhere(Action::readSong) ==
                      juce::String::fromUTF8("sur ta machine · par les règles"),
                  "sans clé, la lecture se fait par les règles : « " +
                      shown->actionWhere(Action::readSong).toStdString() + " »");
            // A verification mixes by the rules (Main.cpp): the door is read
            // with the model allowed, as the application has it. In earlier versions,
            // a copilot started without a key said « avec le modèle distant ».
            check(copilot_.statusMessage().find("Sans clé") != std::string::npos,
                  "sans clé : « " + copilot_.statusMessage() + " »");
            if (mix_ != nullptr)
            {
                mix_->setUseModel(true);
                mix_->sendSynchronousChangeMessage();
            }
            check(shown->actionWhere(Action::mixSong).startsWith(juce::String::fromUTF8("sur ta machine")),
                  "sans clé, le mixage dit qu'il tourne sur la machine : « " +
                      shown->actionWhere(Action::mixSong).toStdString() + " »");
            if (mix_ != nullptr)
            {
                mix_->setUseModel(false);
                mix_->sendSynchronousChangeMessage();
            }
        });

    add("un clic sur le bloc : « Bloc « 808 » », basse, et les cinq retouches par défaut",
        [this, clickBlock, proofPanel]
        {
            clickBlock();
            settle();
            auto* shown = proofPanel();
            if (shown == nullptr)
                return check(false, "le panneau Proof est là");
            const auto said = shown->headline();
            check(said.title == "Bloc « 808 »", "« " + said.title + " »");
            check(said.detail.find("2 mesures") == 0 && said.detail.find("basse") != std::string::npos,
                  "« " + said.detail + " »");
            check(shown->actionsShown() == std::vector<Action>{Action::suite,
                                                               Action::variation,
                                                               Action::chordsBelow,
                                                               Action::darker,
                                                               Action::humanize},
                  "la suite, une variation, des accords dessous, plus sombre, humaniser");
        });

    add(
        "« Plus sombre » : des notes grises dans la bande, la carte le dit, rien n'est écrit",
        [this, run, press, written]
        {
            run->before = written();
            run->depth = depth();
            press(Action::darker);
        },
        [proofPanel] { return proofPanel() != nullptr && proofPanel()->cardTitle().isNotEmpty(); });

    add("la carte de « Plus sombre » : sa phrase, et le projet inchangé",
        [this, run, proofPanel, canvas, written]
        {
            auto* shown = proofPanel();
            auto* view = canvas();
            check(shown != nullptr && shown->cardTitle().startsWith(juce::String::fromUTF8("Plus sombre")),
                  "la carte : « " + (shown != nullptr ? shown->cardTitle().toStdString() : std::string{}) +
                      " »");
            check(shown != nullptr && shown->cardSentence().contains("notes"),
                  "sa phrase : « " +
                      (shown != nullptr ? shown->cardSentence().toStdString() : std::string{}) + " »");
            check(view != nullptr && view->rework() != nullptr, "la retouche est dans la toile, en gris");
            check(written() == run->before && depth() == run->depth, "rien n'est écrit");
        });

    add("« Écouter » : l'essai s'entend ; un second clic l'arrête",
        [this, shownButton, click]
        {
            if (proof_ == nullptr)
                return check(false, "le bureau de Proof est branché");
            auto* listen = shownButton(juce::String::fromUTF8("▶ Écouter"));
            click(listen, "Écouter");
            settle();
            check(proof_->trial().listening, "l'essai s'entend");
            if (listen != nullptr)
                handClick(*listen, listen->getLocalBounds().getCentre());
            settle();
            check(!proof_->trial().listening, "un second clic l'arrête");
        });

    add(
        "« Refuser » : la carte part, le projet est le même, à l'octet",
        [pressCard] { pressCard(false); },
        [this, run, written, proofPanel] {
            return written() == run->before && proofPanel() != nullptr && proofPanel()->cardTitle().isEmpty();
        });

    // The card moves: its state first, its drawing catches up.
    auto arrived = std::make_shared<int>(0);
    auto keptAt = std::make_shared<double>(0.0);
    auto keptTook = std::make_shared<double>(0.0);
    add(
        "Une carte arrive par un fondu",
        [this, press, clickBlock, proofPanel, arrived]
        {
            ui::FrameTicker::holdStill(false);
            clickBlock();
            if (auto* shown = proofPanel(); shown != nullptr)
                *arrived = shown->cardsArrived();
            press(Action::darker);
        },
        [proofPanel] { return proofPanel() != nullptr && proofPanel()->keepButton().isShowing(); });
    add(
        "« Garder » : la carte est partie aussitôt, sa coche se trace sur son image, qui ne retient rien",
        [this, proofPanel, pressCard, arrived, keptAt]
        {
            auto* shown = proofPanel();
            if (shown == nullptr)
                return check(false, "le panneau Proof est là");
            check(shown->cardsArrived() == *arrived + 1, "la carte est arrivée par son fondu");
            *keptAt = ui::FrameTicker::nowMs();
            pressCard(true);
            check(!shown->keepButton().isShowing(), "« Garder » n'est plus là");
            check(shown->cardLeaving() && shown->cardSigned(), "l'image de la carte, signée");
        },
        // Timed in the step's own wait: between two steps lie their settling and a capture.
        [proofPanel, keptAt, keptTook]
        {
            if (proofPanel() == nullptr || proofPanel()->cardLeaving())
                return false;
            if (*keptTook == 0.0)
                *keptTook = ui::FrameTicker::nowMs() - *keptAt;
            return true;
        });
    add("« Garder » : à sa durée ; défait, l'historique rendu",
        [this, keptTook]
        {
            const auto whole =
                tokens_.number("motion.duration.check") + tokens_.number("motion.duration.leave");
            check(*keptTook >= whole - 20.0 && *keptTook <= whole + 250.0,
                  "partie en " + std::to_string(static_cast<int>(*keptTook)) + " ms");
            ui::FrameTicker::holdStill(true);
            static_cast<void>(bus_.undo());
            settle();
        });

    add(
        "« Plus sombre » à nouveau, pour une toile qui part",
        [press, clickBlock]
        {
            clickBlock();
            press(Action::darker);
        },
        [proofPanel] { return proofPanel() != nullptr && proofPanel()->keepButton().isShowing(); });

    // A canvas goes when the workspace changes: it leaves the desk as its
    // destructor does.
    add(
        "la toile partie pendant l'essai : la carte part avec elle, rien n'est écrit",
        [this]
        {
            auto* desk = proof_ != nullptr ? proof_->canvas() : nullptr;
            if (desk == nullptr)
                return check(false, "la toile au bureau de Proof");
            proof_->detach(desk);
            check(!proof_->trial().open, "l'essai est fermé avec la toile");
            desk->refuse();
            proof_->attach(desk);
        },
        [run, written, proofPanel] {
            return written() == run->before && proofPanel() != nullptr &&
                   !proofPanel()->keepButton().isShowing();
        });

    add(
        "« Une variation » essayée, pour ses variantes",
        [this, run, press, clickBlock, written]
        {
            clickBlock();
            settle();
            run->before = written();
            run->depth = depth();
            press(Action::variation);
        },
        [proofPanel] { return proofPanel() != nullptr && proofPanel()->keepButton().isShowing(); });

    // « Plus sombre » has one variant on this line, « Une variation » several.
    add("◀ ▶ : une autre variante d'« Une variation », la carte suit ; rien n'est écrit ; « Refuser »",
        [this, run, shownButton, click, pressCard, written]
        {
            if (proof_ == nullptr)
                return check(false, "le bureau de Proof est branché");
            const auto first = proof_->trial().rank;
            click(shownButton(juce::String::fromUTF8("▶")), "▶");
            settle();
            check(proof_->trial().rank != first,
                  "▶ : une autre variante, de rang " + std::to_string(proof_->trial().rank));
            click(shownButton(juce::String::fromUTF8("◀")), "◀");
            settle();
            check(proof_->trial().rank == first, "◀ : la première revient");
            check(written() == run->before, "rien n'est écrit");
            pressCard(false);
            settle();
            check(written() == run->before && depth() == run->depth, "« Refuser » : rien n'est écrit");
        });

    // The suite in grey: the door shows the suite a pause would, on the block chosen,
    // the switch of the canvas aside (a verification starts it off).
    const auto rowNotes = [this, run]
    {
        const auto* pattern = state_.findPattern(run->pattern);
        const auto* row = pattern != nullptr ? pattern->findClipForTrack(run->bass) : nullptr;
        return row != nullptr ? row->notes.size() : std::size_t{0};
    };
    add(
        "« La suite » : des notes grises après les deux mesures de la 808, rien n'est écrit",
        [this, run, press, clickBlock, written]
        {
            clickBlock();
            settle();
            run->before = written();
            run->depth = depth();
            press(Action::suite);
        },
        [proofPanel] { return proofPanel() != nullptr && proofPanel()->keepButton().isShowing(); });

    add("la carte de « La suite » dit ce qui est proposé ; ▶ une autre, ◀ la première",
        [this, run, proofPanel, canvas, shownButton, click, written]
        {
            auto* shown = proofPanel();
            auto* view = canvas();
            if (shown == nullptr || view == nullptr || proof_ == nullptr)
                return check(false, "le panneau, la toile et le bureau");
            check(shown->cardTitle().startsWith("La suite"),
                  "la carte : « " + shown->cardTitle().toStdString() + " »");
            const auto sentence = shown->cardSentence().toStdString();
            check(sentence.rfind("La suite : 2 mesures", 0) == 0 &&
                      sentence.find("de tes 2 mesures") != std::string::npos,
                  "sa phrase : « " + sentence + " »");
            const auto ghosts = view->suiteNotes();
            check(view->suiteShown() && !ghosts.empty(), std::to_string(ghosts.size()) + " notes grises");
            check(std::all_of(ghosts.begin(),
                              ghosts.end(),
                              [](const domain::generation::GhostNote& ghost)
                              { return ghost.startBeats >= 8.0 && ghost.startBeats < 16.0; }),
                  "toutes dans les mesures 3 et 4, après la dernière note");
            const auto first = ghosts;
            click(shownButton(juce::String::fromUTF8("▶")), "▶");
            settle();
            check(view->suiteNotes() != first, "▶ : une autre suite");
            click(shownButton(juce::String::fromUTF8("◀")), "◀");
            settle();
            check(view->suiteNotes() == first, "◀ : la première revient, la même");
            check(written() == run->before && depth() == run->depth, "rien n'est écrit");
        });

    // Espace refused by the listening was said in daw.log only.
    add("l'écoute refusée de « La suite » est dite sur sa carte",
        [this, run, proofPanel, shownButton, click, written]
        {
            auto* shown = proofPanel();
            if (shown == nullptr || proof_ == nullptr)
                return check(false, "le panneau et le bureau");
            // PAT on another pattern: the listening refuses (« Ce pattern n'est pas celui que joue le mode
            // PAT »).
            const auto transport = state_.transport();
            const auto other = domain::PatternId::generate();
            check(
                bus_.execute(std::make_unique<domain::CreatePattern>(other, "Autre", 4.0)).ok() &&
                    bus_.execute(std::make_unique<domain::TransportSetMode>(domain::PlayMode::pattern, other))
                        .ok(),
                "PAT sur un autre pattern");
            click(shownButton(juce::String::fromUTF8("▶ Écouter")), "Écouter");
            settle();
            const auto sentence = shown->cardSentence().toStdString();
            check(!proof_->trial().listening && sentence.find("mode PAT") != std::string::npos,
                  "refusée, et la carte le dit : « " + sentence + " »");
            static_cast<void>(bus_.execute(
                std::make_unique<domain::TransportSetMode>(transport.mode, transport.auditionedPattern)));
            while (depth() > run->depth && bus_.undo().ok())
                settle();
            check(written() == run->before, "le projet rendu");
        });

    add("« Garder » de la suite : comme Tab, une entrée, les notes dans la rangée ; Ctrl+Z à l'octet ; "
        "compté",
        [this, run, pressCard, canvas, rowNotes, written]
        {
            auto* view = canvas();
            const auto shown = view != nullptr ? view->suiteNotes().size() : std::size_t{0};
            const auto before = rowNotes();
            const auto kept = suite_ != nullptr && suite_->counts().count("markov.bass") > 0
                                  ? suite_->counts().at("markov.bass").kept
                                  : 0;
            pressCard(true);
            settle();
            check(view != nullptr && !view->suiteShown(), "les notes grises sont parties");
            check(depth() == run->depth + 1,
                  "une entrée d'historique : " + std::to_string(depth() - run->depth));
            check(rowNotes() == before + shown,
                  std::to_string(rowNotes() - before) + " notes écrites, " + std::to_string(shown) +
                      " montrées");
            const auto* pattern = state_.findPattern(run->pattern);
            check(pattern != nullptr && pattern->lengthBeats > 8.0, "le pattern s'est allongé sur la suite");
            check(suite_ != nullptr && suite_->counts().count("markov.bass") > 0 &&
                      suite_->counts().at("markov.bass").kept == kept + 1,
                  "gardée, comptée sur la machine (markov.bass)");
            static_cast<void>(bus_.undo());
            settle();
            check(written() == run->before, "un Ctrl+Z, et le projet est celui d'avant, à l'octet");
        });

    add(
        "« La suite » à nouveau, pour « Refuser »",
        [press, clickBlock]
        {
            clickBlock();
            press(Action::suite);
        },
        [proofPanel] { return proofPanel() != nullptr && proofPanel()->keepButton().isShowing(); });

    add("« Refuser » de la suite : les notes grises partent, rien n'est écrit ; compté",
        [this, run, pressCard, canvas, written]
        {
            const auto refused = suite_ != nullptr && suite_->counts().count("markov.bass") > 0
                                     ? suite_->counts().at("markov.bass").refused
                                     : 0;
            pressCard(false);
            settle();
            check(canvas() != nullptr && !canvas()->suiteShown(), "les notes grises sont parties");
            check(written() == run->before && depth() == run->depth, "rien n'est écrit");
            check(suite_ != nullptr && suite_->counts().count("markov.bass") > 0 &&
                      suite_->counts().at("markov.bass").refused == refused + 1,
                  "refusée, comptée sur la machine");
        });

    // A drum block has the door too: first, and its
    // card says hits, no key. The block laid in a group of its own, taken back after.
    add(
        "« La suite » sur un bloc de batterie : la première porte, des coups gris",
        [this, run, canvas, proofPanel, laneOf, press, written]
        {
            const auto file = folder_.getChildFile("proof-hat.wav");
            writeHit(file, 0.2);
            const auto sample = samples_.import(file);
            check(sample.ok(), "le sample entre dans le projet");
            if (!sample.ok())
                return;
            const auto track = domain::TrackId::generate();
            const auto pattern = domain::PatternId::generate();
            const auto row = domain::ClipId::generate();
            run->drums = domain::PlacementId::generate();
            std::vector<std::unique_ptr<domain::Command>> commands;
            commands.push_back(
                std::make_unique<domain::AddTrack>(track, "Hat", 0.0, domain::TrackId::generate()));
            commands.push_back(std::make_unique<domain::SetTrackSample>(track, sample.value()));
            commands.push_back(std::make_unique<domain::CreatePattern>(pattern, "Hat", 4.0));
            commands.push_back(std::make_unique<domain::AddPatternTrack>(pattern, row, track));
            for (const auto start : {0.0, 1.0, 2.0, 3.0, 3.5})
            {
                domain::Note note{};
                note.id = domain::NoteId::generate();
                note.pitch = 60;
                note.velocity = 100;
                note.startBeats = start;
                note.lengthBeats = 0.25;
                commands.push_back(std::make_unique<domain::AddNote>(row, note));
            }
            commands.push_back(std::make_unique<domain::PlacePattern>(run->drums, pattern, 0.0));
            run->before = written();
            run->depth = depth();
            domain::GroupOptions group;
            group.label = "un bloc de batterie";
            check(bus_.executeGroup(std::move(commands), group).ok(), "le bloc de batterie s'écrit");
            settle();
            auto* view = canvas();
            const auto* placement = state_.findPlacement(run->drums);
            if (view == nullptr || placement == nullptr)
                return check(false, "la toile et le bloc de batterie");
            handClick(*view, playlistBeat(laneOf(placement->laneId), placement->startBeats + 1.0));
            settle();
            auto* shown = proofPanel();
            if (shown == nullptr)
                return check(false, "le panneau Proof est là");
            check(shown->actionsShown() ==
                      std::vector<Action>{
                          Action::suite, Action::variation, Action::busier, Action::calmer, Action::humanize},
                  "la suite, une variation, plus chargé, plus calme, humaniser");
            press(Action::suite);
        },
        [proofPanel] { return proofPanel() != nullptr && proofPanel()->keepButton().isShowing(); });

    add("la carte de la suite de batterie dit des coups, sans tonalité ; « Refuser » ; le bloc retiré",
        [this, run, proofPanel, canvas, pressCard, written]
        {
            auto* shown = proofPanel();
            auto* view = canvas();
            if (shown == nullptr || view == nullptr)
                return check(false, "le panneau et la toile");
            const auto sentence = shown->cardSentence().toStdString();
            check(sentence.rfind("La suite : 1 mesure", 0) == 0 &&
                      sentence.find(" coup") != std::string::npos &&
                      sentence.find(", en ") == std::string::npos,
                  "sa phrase : « " + sentence + " »");
            const auto ghosts = view->suiteNotes();
            check(view->suiteShown() && !ghosts.empty() &&
                      std::all_of(ghosts.begin(),
                                  ghosts.end(),
                                  [](const domain::generation::GhostNote& ghost)
                                  { return ghost.startBeats >= 4.0 && ghost.startBeats < 8.0; }),
                  std::to_string(ghosts.size()) + " coups gris, tous dans la mesure 2");
            pressCard(false);
            settle();
            check(!view->suiteShown(), "les coups gris sont partis");
            check(depth() == run->depth + 1, "la suite n'a rien écrit");
            static_cast<void>(bus_.undo());
            settle();
            check(written() == run->before, "le bloc de batterie retiré, le projet à l'octet");
        });

    // The trial of Ctrl+H: written at once, one entry, its group kept.
    add(
        "« Humaniser » : l'essai de Ctrl+H sur les notes du bloc, écrit en une entrée",
        [this, run, press, clickBlock, written]
        {
            clickBlock();
            settle();
            run->before = written();
            run->depth = depth();
            run->mode = state_.transport().mode;
            run->auditioned = state_.transport().auditionedPattern;
            press(Action::humanize);
        },
        [proofPanel] { return proofPanel() != nullptr && proofPanel()->keepButton().isShowing(); });

    add("la carte de « Humaniser » : sa phrase, « Avant », « Après », sans variantes",
        [this, run, proofPanel, canvas, shownButton, click, written]
        {
            auto* shown = proofPanel();
            auto* view = canvas();
            check(view != nullptr && view->humanizing(), "l'essai de Ctrl+H est ouvert dans la toile");
            // The door brings the canvas out without passing it over the panel.
            const auto* panelWindow = view_.pageWindow("copilot");
            const auto* canvasWindow = view_.pageWindow("canvas");
            check(panelWindow != nullptr && canvasWindow != nullptr &&
                      view_.getIndexOfChildComponent(panelWindow) >
                          view_.getIndexOfChildComponent(canvasWindow),
                  "le panneau Proof reste devant la toile");
            check(shown != nullptr && shown->cardTitle().startsWith("Humaniser"),
                  "la carte : « " + (shown != nullptr ? shown->cardTitle().toStdString() : std::string{}) +
                      " »");
            check(shown != nullptr && shown->cardSentence().contains("notes"),
                  "sa phrase : « " +
                      (shown != nullptr ? shown->cardSentence().toStdString() : std::string{}) + " »");
            check(shownButton(juce::String::fromUTF8("▶")) == nullptr, "aucune variante à tirer");
            check(written() != run->before && depth() == run->depth + 1, "écrit aussitôt, une entrée");
            click(shownButton("Avant"), "Avant");
            settle();
            check(written() == run->before && depth() == run->depth && proof_ != nullptr &&
                      !proof_->trial().after,
                  "« Avant » : les notes d'avant, à l'octet");
            click(shownButton(juce::String::fromUTF8("Après")), "Après");
            settle();
            check(written() != run->before && depth() == run->depth + 1 && proof_ != nullptr &&
                      proof_->trial().after,
                  "« Après » : les notes humanisées");
        });

    add("« Garder » : une entrée ; un seul Ctrl+Z rend le projet à l'octet ; compté",
        [this, run, pressCard, canvas, written]
        {
            pressCard(true);
            settle();
            check(canvas() != nullptr && !canvas()->humanizing(), "l'essai est fermé");
            check(depth() == run->depth + 1,
                  "une entrée d'historique : " + std::to_string(depth() - run->depth));
            check(written() != run->before, "les notes ont bougé");
            check(proof_ != nullptr && proof_->kept().count("humanize") == 1 &&
                      proof_->kept().at("humanize") == 1,
                  "« Humaniser » gardé une fois, compté sur la machine");
            static_cast<void>(bus_.undo());
            check(written() == run->before, "un Ctrl+Z, et le projet est celui d'avant, à l'octet");
            // The trial played the pattern alone, as Ctrl+H does: the transport as it was.
            static_cast<void>(bus_.execute(std::make_unique<domain::TransportStop>()));
            static_cast<void>(
                bus_.execute(std::make_unique<domain::TransportSetMode>(run->mode, run->auditioned)));
        });

    add(
        "« Plus sombre » essayé, pour la toile",
        [this, run, press, clickBlock, written]
        {
            clickBlock();
            settle();
            run->before = written();
            run->depth = depth();
            press(Action::darker);
        },
        [proofPanel] { return proofPanel() != nullptr && proofPanel()->keepButton().isShowing(); });

    add("Tab dans la toile garde l'essai du panneau, la carte part ; Ctrl+Z",
        [this, run, canvas, proofPanel, written]
        {
            auto* view = canvas();
            if (view == nullptr)
                return check(false, "la toile est là");
            view->grabKeyboardFocus();
            static_cast<void>(handKey(juce::KeyPress{juce::KeyPress::tabKey}));
            settle();
            auto* shown = proofPanel();
            check(depth() == run->depth + 1,
                  "une entrée d'historique : " + std::to_string(depth() - run->depth));
            check(shown != nullptr && shown->cardTitle().isEmpty() && !shown->keepButton().isShowing(),
                  "la carte est partie");
            static_cast<void>(bus_.undo());
            check(written() == run->before, "un Ctrl+Z, à l'octet");
        });

    add(
        "« Des accords dessous », sans canal d'accords : des accords gris, aucun canal dans le projet",
        [this, run, press, clickBlock, written]
        {
            clickBlock();
            settle();
            run->before = written();
            run->depth = depth();
            press(Action::chordsBelow);
        },
        [proofPanel] { return proofPanel() != nullptr && proofPanel()->keepButton().isShowing(); });

    add(
        "pendant l'essai : ni canal, ni entrée d'historique ; refusés, rien à défaire",
        [this, run, canvas, pressCard, written]
        {
            const auto made = std::any_of(state_.tracks().begin(),
                                          state_.tracks().end(),
                                          [](const domain::Track& track) { return track.name == "Accords"; });
            check(!made, "aucun canal « Accords » dans le projet pendant l'essai");
            check(written() == run->before && depth() == run->depth, "le projet et l'historique, à l'octet");
            check(canvas() != nullptr && canvas()->ghostCount() > 0, "des accords gris dans la bande");
            // Heard on a voice of the engine, the channel still not in the project.
            if (proof_ != nullptr && proof_->canvas() != nullptr)
            {
                proof_->canvas()->listen();
                check(proof_->trial().listening, "« Écouter » : les accords s'entendent");
                check(written() == run->before, "l'écoute n'a rien écrit");
                proof_->canvas()->listen();
                check(!proof_->trial().listening, "« Écouter » de nouveau les arrête");
            }
            pressCard(false);
        },
        [this, run, written] { return written() == run->before && depth() == run->depth; });

    add(
        "« Des accords dessous » à nouveau, puis un changement à la main",
        [press, clickBlock]
        {
            clickBlock();
            press(Action::chordsBelow);
        },
        [proofPanel] { return proofPanel() != nullptr && proofPanel()->keepButton().isShowing(); });

    add("un changement à la main pendant l'essai : « Refuser » le laisse, sans canal ; Ctrl+Y n'est pas vidé",
        [this, run, pressCard, proofPanel, written]
        {
            check(bus_.execute(std::make_unique<domain::SetTrackMuted>(run->bass, true)).ok(),
                  "la 808 est coupée à la main");
            pressCard(false);
            settle();
            const auto chords =
                std::any_of(state_.tracks().begin(),
                            state_.tracks().end(),
                            [](const domain::Track& track) { return track.name == "Accords"; });
            const auto* bass = state_.findTrack(run->bass);
            check(!chords, "aucun canal « Accords »");
            check(bass != nullptr && bass->muted, "la 808 reste coupée");
            check(proofPanel() != nullptr && !proofPanel()->keepButton().isShowing(), "la carte est partie");
            check(depth() == run->depth + 1 && bus_.undo().ok(), "un Ctrl+Z défait le changement à la main");
            check(written() == run->before, "le projet rendu, à l'octet");
            check(bus_.redo().ok() && bus_.undo().ok(), "Ctrl+Y le refait : l'essai n'a rien vidé");
            check(written() == run->before, "à l'octet");
        });

    add(
        "gardés : le canal et ses accords en un groupe, un Ctrl+Z les retire, à l'octet",
        [this, run, press, clickBlock]
        {
            clickBlock();
            settle();
            press(Action::chordsBelow);
        },
        [proofPanel] { return proofPanel() != nullptr && proofPanel()->keepButton().isShowing(); });

    add("« Garder » : une entrée ; Ctrl+Z",
        [this, run, pressCard, written, proofPanel]
        {
            pressCard(true);
            settle();
            check(depth() == run->depth + 1,
                  "une entrée d'historique : " + std::to_string(depth() - run->depth));
            const auto chords =
                std::find_if(state_.tracks().begin(),
                             state_.tracks().end(),
                             [](const domain::Track& track) { return track.name == "Accords"; });
            const auto* pattern = state_.findPattern(run->pattern);
            const auto* row = chords != state_.tracks().end() && pattern != nullptr
                                  ? pattern->findClipForTrack(chords->id)
                                  : nullptr;
            check(row != nullptr && !row->notes.empty(),
                  "les accords sont dans le pattern de la 808, sur le canal « Accords »");
            if (row != nullptr && proof_ != nullptr)
            {
                // The chords chosen, as a click on them in the canvas does.
                ui::proof::Focus notes;
                notes.kind = Kind::notes;
                notes.placement = run->placement;
                notes.track = chords->id;
                notes.toBeats = pattern->lengthBeats;
                notes.count = static_cast<int>(row->notes.size());
                proof_->setFocus(notes);
            }
            static_cast<void>(bus_.undo());
            check(written() == run->before, "un Ctrl+Z retire le canal et les accords, à l'octet");
            settle();
            auto* shown = proofPanel();
            check(shown != nullptr && shown->headline().title == "Bloc « 808 »" &&
                      !shown->actionsShown().empty(),
                  "le bloc reste choisi, ses portes à l'écran : « " +
                      (shown != nullptr ? shown->headline().title : std::string{}) + " »");
        });

    add(
        "« Des accords dessous » avec un canal « Accords » : Ctrl+Y le rend, l'essai le prend",
        [this, press, clickBlock]
        {
            check(bus_.redo().ok(), "Ctrl+Y rend le canal et ses accords");
            settle();
            clickBlock();
            settle();
            press(Action::chordsBelow);
        },
        [proofPanel] { return proofPanel() != nullptr && proofPanel()->keepButton().isShowing(); });

    add("avec un canal : aucun canal neuf, les accords gris ; refusés, à l'octet ; Ctrl+Z rend le projet",
        [this, run, canvas, pressCard, written]
        {
            const auto channels =
                std::count_if(state_.tracks().begin(),
                              state_.tracks().end(),
                              [](const domain::Track& track) { return track.name == "Accords"; });
            check(channels == 1, "un seul canal « Accords » : " + std::to_string(channels));
            check(canvas() != nullptr && canvas()->ghostCount() > 0, "des accords gris dans la bande");
            const auto kept = written();
            pressCard(false);
            settle();
            check(written() == kept, "refusés : le projet d'avant l'essai, à l'octet");
            static_cast<void>(bus_.undo());
            check(written() == run->before, "Ctrl+Z retire le canal et les accords, à l'octet");
        });

    add("l'ordre : « Plus lumineux » gardé cinq fois passe en tête",
        [this, clickBlock, proofPanel]
        {
            if (proof_ == nullptr)
                return check(false, "le bureau de Proof est branché");
            for (int times = 0; times < 5; ++times)
                proof_->count("brighter");
            clickBlock();
            settle();
            auto* shown = proofPanel();
            check(shown != nullptr && shown->actionsShown().size() > 1 &&
                      shown->actionsShown().front() == Action::suite &&
                      shown->actionsShown()[1] == Action::brighter,
                  "« Plus lumineux » en tête après « La suite », qui reste première");
        });

    add("un clic sur la ligne de la 808 dans le rack : « Canal « 808 » »",
        [this, run, proofPanel]
        {
            static_cast<void>(view_.showPage("channel_rack", true));
            auto* rack = dynamic_cast<ui::ChannelRackPanel*>(panel("channel_rack"));
            const auto& tracks = state_.tracks();
            const auto found =
                std::find_if(tracks.begin(),
                             tracks.end(),
                             [run](const domain::Track& track) { return track.id == run->bass; });
            if (rack == nullptr || found == tracks.end())
                return check(false, "le rack et la 808");
            const auto row = static_cast<int>(found - tracks.begin());
            rack->frameChannel(run->bass);
            settle();
            const auto before = depth();
            // On its M: a click on the row that writes, taken back after.
            handClick(*rack, rack->partBounds(row, ui::ChannelRackPanel::Part::mute).getCentre());
            settle();
            auto* shown = proofPanel();
            check(shown != nullptr && shown->headline().title == "Canal « 808 »",
                  "« " + (shown != nullptr ? shown->headline().title : std::string{}) + " »");
            while (depth() > before && bus_.undo().ok())
            {
            }
            static_cast<void>(view_.showPage("copilot", true));
            settle();
        });

    add(
        "la toile fermée, « Humaniser » sur le canal du rack : la toile s'ouvre pour montrer l'essai",
        [this, run, canvas, press, written]
        {
            static_cast<void>(view_.showPage("canvas", false));
            settle();
            check(canvas() != nullptr && !canvas()->isShowing(), "la toile est fermée");
            run->before = written();
            // « Plus sombre » is no longer among the five: « Plus lumineux » was kept.
            press(Action::humanize);
        },
        [canvas, proofPanel]
        {
            return canvas() != nullptr && canvas()->isShowing() && proofPanel() != nullptr &&
                   proofPanel()->keepButton().isShowing();
        });

    add(
        "« Refuser » : rien n'est écrit",
        [pressCard] { pressCard(false); },
        [run, written, proofPanel]
        { return written() == run->before && !proofPanel()->keepButton().isShowing(); });

    add("un clic sur le clip audio : « Clip », séparer, en faire la référence, mixer comme lui",
        [this, clickClip, proofPanel]
        {
            clickClip();
            auto* shown = proofPanel();
            check(shown != nullptr && shown->headline().title.rfind("Clip", 0) == 0,
                  "« " + (shown != nullptr ? shown->headline().title : std::string{}) + " »");
            check(shown != nullptr && shown->actionsShown() == std::vector<Action>{Action::separateStems,
                                                                                   Action::transcribe,
                                                                                   Action::makeReference,
                                                                                   Action::mixLikeThis},
                  "ses quatre portes (« En faire des notes » comprise)");
        });

    add(
        "« Séparer en stems » : séparés, posés, puis la carte",
        [this, run, press, written]
        {
            run->before = written();
            run->depth = depth();
            press(Action::separateStems);
        },
        [this] { return stems_ != nullptr && stems_->laid(); },
        120000.0);

    add(
        "« Refuser » : les stems partent, le clip revient, à l'octet",
        [pressCard] { pressCard(false); },
        [this, run, written] { return written() == run->before; });

    add(
        "« Séparer en stems » à nouveau, pour un Ctrl+Z",
        [press, clickClip]
        {
            clickClip();
            press(Action::separateStems);
        },
        [this] { return stems_ != nullptr && stems_->laid(); },
        120000.0);

    add(
        "Ctrl+Z : les stems partent, et leur carte avec eux",
        [this] { static_cast<void>(bus_.undo()); },
        [this, run, written, proofPanel]
        {
            return written() == run->before && !stems_->laid() && proofPanel() != nullptr &&
                   !proofPanel()->keepButton().isShowing();
        });

    add(
        "« En faire la référence » : lue, puis la carte",
        [this, run, press, clickClip, written]
        {
            clickClip();
            run->before = written();
            press(Action::makeReference);
        },
        [this] { return direction_ != nullptr && direction_->referencePending(); },
        120000.0);

    add("« Garder » : la référence est dans le projet ; sa carte dit un tempo entier, un pluriel juste",
        [this, pressCard, proofPanel]
        {
            // « 107.182 BPM · Sib mineur · 1 sections » on the reference laptop.
            auto* shown = proofPanel();
            const auto said = shown != nullptr ? shown->cardSentence().toStdString() : std::string{};
            note("la carte : « " + said + " »");
            const auto bpm = said.find(" BPM");
            const auto start = bpm == std::string::npos ? bpm : said.rfind(' ', bpm - 1);
            const auto tempo =
                start == std::string::npos ? std::string{} : said.substr(start + 1, bpm - start - 1);
            // A voice alone may have no tempo: then the card says none, and that is right.
            if (bpm == std::string::npos)
                note("pas de tempo lu dans cette voix seule : la carte n'en dit pas");
            else
                check(!tempo.empty() && tempo.find_first_not_of("0123456789") == std::string::npos,
                      "le tempo sans décimales : « " + tempo + " »");
            check(said.find(" 1 sections") == std::string::npos, "« 1 section », au singulier");
            pressCard(true);
            settle();
            check(!state_.direction().empty(), "la direction a sa référence");
            const auto& references = state_.direction().references;
            const auto name = references.empty() ? std::string{} : references.back().reading.name;
            check(name == "voix.wav", "la référence porte le nom du clip : « " + name + " »");
            check(direction_ != nullptr && !direction_->referencePending(), "plus rien en attente");
        });

    // « Arranger comme la référence » from the panel, and the cards of the
    // arrangement and of the reference taken back by Ctrl+Z.
    add(
        "rien de choisi, la référence a des sections : « Arranger comme la référence », puis sa carte",
        [this, run, canvas, proofPanel, emptyClick, press, written]
        {
            auto* view = canvas();
            if (view == nullptr)
                return check(false, "la toile est là");
            // A voice alone gives no tempo, so no sections on bars: a reference read at 120 BPM, two
            // sections, beside it (one entry, taken back after).
            domain::direction::Reference read;
            read.reading.name = "reference.wav";
            read.reading.digest = std::string(64, 'f');
            read.reading.seconds = 32.0;
            read.reading.bpm = 120.0;
            for (const auto& [from, to, label] : {std::tuple{0.0, 16.0, 'A'}, std::tuple{16.0, 32.0, 'B'}})
            {
                domain::direction::Section section;
                section.fromSeconds = from;
                section.toSeconds = to;
                section.label = label;
                section.activity = {1.0, 1.0, 1.0, 1.0};
                section.loudnessDb = -10.0;
                read.reading.sections.push_back(section);
            }
            // In place of the voice: with it, one reference without a tempo, the two give none (never
            // averaged).
            auto direction = state_.direction();
            direction.references = {read};
            check(bus_.execute(std::make_unique<domain::SetDirection>(direction)).ok(),
                  "une référence à 120 BPM");
            emptyClick(*view);
            settle();
            auto* shown = proofPanel();
            const auto doors = shown != nullptr ? shown->actionsShown() : std::vector<Action>{};
            check(std::find(doors.begin(), doors.end(), Action::arrange) != doors.end(),
                  "« Arranger comme la référence » parmi les portes du morceau");
            run->before = written();
            press(Action::arrange);
            settle();
            if (shown != nullptr && shown->said().isNotEmpty())
                note("le panneau dit : « " + shown->said().toStdString() + " »");
        },
        [this] { return direction_ != nullptr && direction_->arrangementPending(); },
        10000.0);
    add(
        "Ctrl+Z : l'arrangement part, et sa carte avec lui",
        [this]
        {
            // Only the arrangement's group: none written, the reference kept before would go instead.
            if (direction_->arrangementPending())
                static_cast<void>(bus_.undo());
        },
        [this, run, written, proofPanel]
        {
            return written() == run->before && !direction_->arrangementPending() && proofPanel() != nullptr &&
                   !proofPanel()->keepButton().isShowing();
        });
    add(
        "« En faire la référence » encore : lue, sa carte",
        [this, run, press, clickClip, written]
        {
            // The reference at 120 BPM taken back: the direction of « voix.wav » alone, as before.
            static_cast<void>(bus_.undo());
            settle();
            clickClip();
            run->before = written();
            press(Action::makeReference);
        },
        [this] { return direction_->referencePending(); },
        120000.0);
    add(
        "Ctrl+Z : la référence lue part, et sa carte avec elle",
        [this] { static_cast<void>(bus_.undo()); },
        [this, run, written, proofPanel]
        {
            return written() == run->before && !direction_->referencePending() && proofPanel() != nullptr &&
                   !proofPanel()->keepButton().isShowing();
        });

    add(
        "« Mixer comme ce morceau » : le mixage vers le clip, par les règles, puis la carte",
        [this, run, press, clickClip, written]
        {
            clickClip();
            run->before = written();
            press(Action::mixLikeThis);
        },
        [this] { return mix_ != nullptr && mix_->stage() == ui::MixHost::Stage::ready; },
        120000.0);

    add(
        "« Refuser » : le mixage et la référence lue pour lui partent, rien n'est écrit",
        [this, proofPanel, pressCard]
        {
            auto* shown = proofPanel();
            check(shown != nullptr && shown->cardTitle().startsWith(juce::String::fromUTF8("Mixage")),
                  "la carte du mixage : « " +
                      (shown != nullptr ? shown->cardTitle().toStdString() : std::string{}) + " »");
            // « 0 réglages sur 0 tranches » when three tracks were measured.
            const auto said = shown != nullptr ? shown->cardSentence().toStdString() : std::string{};
            const auto nothing = mix_->proposal() != nullptr && mix_->proposal()->changes.empty();
            check(said.find("0 tranche") == std::string::npos &&
                      (!nothing || said.rfind("Rien à régler sur ", 0) == 0),
                  "« " + said + " »");
            check(direction_ != nullptr && direction_->referencePending(),
                  "la référence lue attend avec le mixage");
            pressCard(false);
        },
        // The clip was the reference already (step 18): the bytes alone cannot
        // tell a reference refused from one left waiting.
        [this, run, written]
        {
            return written() == run->before && mix_->stage() == ui::MixHost::Stage::idle &&
                   !direction_->referencePending();
        });

    add(
        "« Mixer comme ce morceau », puis « Annuler » pendant la lecture : la porte attend, rien ne se mixe",
        [this, run, press, clickClip, proofPanel, shownButton, click, written]
        {
            clickClip();
            run->before = written();
            press(Action::mixLikeThis);
            auto* shown = proofPanel();
            auto* door = shown != nullptr ? shown->actionButton(Action::mixLikeThis) : nullptr;
            check(door != nullptr && !door->isEnabled(), "« Mixer comme ce morceau » attend la lecture");
            click(shownButton("Annuler"), "Annuler");
        },
        [this]
        {
            return direction_->stage() != ui::DirectionHost::Stage::reading &&
                   mix_->stage() == ui::MixHost::Stage::idle;
        });

    add(
        "« En faire la référence » ensuite : lue, sa carte",
        [press] { press(Action::makeReference); },
        [this] { return direction_->referencePending(); },
        120000.0);

    add(
        "aucun mixage n'est parti avec elle ; « Refuser » n'écrit rien",
        [this, proofPanel, pressCard]
        {
            check(mix_->stage() == ui::MixHost::Stage::idle, "le mixage annulé ne repart pas");
            auto* shown = proofPanel();
            check(shown != nullptr && shown->cardTitle().startsWith(juce::String::fromUTF8("Référence")),
                  "la carte de la référence");
            pressCard(false);
        },
        [this, run, written] { return written() == run->before && !direction_->referencePending(); });

    // The strip chosen by the hand, on its name in the Mixer.
    add(
        "le nom de l'insert de la 808, cliqué dans le Mixer : le panneau dit l'insert",
        [this, run]
        {
            const auto* bass = state_.findTrack(run->bass);
            static_cast<void>(view_.showPage("mixer", true));
            settle();
            auto* mixer = dynamic_cast<ui::MixerPanel*>(panel("mixer"));
            // The strips are where a name is clicked; the Flux, shown first, has none.
            if (mixer != nullptr && bass != nullptr)
            {
                mixer->showView(ui::MixerPanel::View::strips);
                mixer->showStrip(bass->output);
                settle();
            }
            auto* strip = mixer != nullptr && bass != nullptr ? mixer->stripOf(bass->output) : nullptr;
            const auto* insert = bass != nullptr ? state_.findStrip(bass->output) : nullptr;
            juce::Label* name = nullptr;
            if (strip != nullptr && insert != nullptr)
                for (auto* child : strip->getChildren())
                    if (auto* label = dynamic_cast<juce::Label*>(child);
                        label != nullptr &&
                        label->getText().contains(juce::String::fromUTF8(insert->name.c_str())))
                        name = label;
            if (name == nullptr || !name->isShowing())
                return check(false, "le nom de l'insert est à l'écran dans le Mixer");
            handClick(*strip, name->getBounds().getCentre());
        },
        [this, proofPanel]
        {
            auto* shown = proofPanel();
            return shown != nullptr && shown->headline().title.rfind("Insert", 0) == 0;
        },
        3000.0);
    add(
        "une tranche choisie : « Mixer cette tranche », par les règles",
        [this, run, proofPanel, press, written]
        {
            if (auto* mixer = dynamic_cast<ui::MixerPanel*>(panel("mixer")); mixer != nullptr)
                mixer->showView(ui::MixerPanel::View::flux);
            static_cast<void>(view_.showPage("mixer", false));
            settle();
            auto* shown = proofPanel();
            check(shown != nullptr && shown->headline().title.rfind("Insert", 0) == 0,
                  "« " + (shown != nullptr ? shown->headline().title : std::string{}) + " »");
            run->before = written();
            press(Action::mixStrip);
        },
        [this] { return mix_ != nullptr && mix_->stage() == ui::MixHost::Stage::ready; },
        120000.0);

    add(
        "seule cette tranche est proposée, et encore quand la décision est refaite (les axes)",
        [this, run]
        {
            const auto* bass = state_.findTrack(run->bass);
            check(bass != nullptr && !mix_->isRefused(bass->output), "la tranche choisie est gardée");
            check(mix_->isRefused(state_.master().id), "le Master est refusé d'office");
            run->axes = mix_->axes();
            auto punchier = run->axes;
            punchier.punch = punchier.punch > 0.5 ? 0.0 : 1.0;
            mix_->setAxes(punchier);
        },
        [this, run]
        {
            const auto* bass = state_.findTrack(run->bass);
            return mix_->stage() == ui::MixHost::Stage::ready && bass != nullptr &&
                   !mix_->isRefused(bass->output) && mix_->isRefused(state_.master().id);
        },
        60000.0);

    // The other strips allowed again by hand stay allowed; only a new decision refuses
    // them again.
    add("les autres tranches réautorisées à la main le restent",
        [this, run]
        {
            const auto* bass = state_.findTrack(run->bass);
            std::vector<domain::TrackId> others;
            for (const auto& strip : state_.buses())
                if (bass == nullptr || strip.id != bass->output)
                    others.push_back(strip.id);
            others.push_back(state_.master().id);
            for (const auto id : others)
                mix_->refuseTrack(id, false);
            // The panel reads the mix again, as at any change of it.
            mix_->sendSynchronousChangeMessage();
            settle();
            check(std::none_of(others.begin(), others.end(), [this](auto id) { return mix_->isRefused(id); }),
                  "aucune n'est refusée de nouveau");
        });

    add(
        "« Refuser » n'écrit rien",
        [this, run, pressCard]
        {
            pressCard(false);
            mix_->setAxes(run->axes);
        },
        [this, run, written]
        { return written() == run->before && mix_->stage() == ui::MixHost::Stage::idle; });

    add(
        "« Mixer cette tranche » annulé, puis un mixage lancé par la page Mixer, jusqu'à sa carte",
        [this, run, press, shownButton, click]
        {
            const auto* bass = state_.findTrack(run->bass);
            if (proof_ == nullptr || bass == nullptr)
                return check(false, "le bureau de Proof et la 808");
            ui::proof::Focus strip;
            strip.kind = Kind::strip;
            strip.track = bass->output;
            proof_->setFocus(strip);
            settle();
            press(Action::mixStrip);
            click(shownButton("Annuler"), "Annuler");
            // The panel sees the cancel before the next mix, as between two clicks.
            mix_->dispatchPendingMessages();
            check(mix_->stage() == ui::MixHost::Stage::idle, "le mixage de la tranche est annulé");
            mix_->start();
        },
        [this] { return mix_->stage() == ui::MixHost::Stage::ready; },
        120000.0);

    add(
        "ce mixage ne refuse aucune tranche ; « Refuser »",
        [this, run, pressCard]
        {
            const auto* bass = state_.findTrack(run->bass);
            check(!mix_->isRefused(state_.master().id) && bass != nullptr && !mix_->isRefused(bass->output),
                  "la tranche annulée n'a rien laissé derrière elle");
            pressCard(false);
        },
        [this, run, written]
        { return written() == run->before && mix_->stage() == ui::MixHost::Stage::idle; });

    add(
        "une action longue reste en tête quand on choisit autre chose ; « Annuler » l'arrête",
        [this, run, press, canvas, clickBlock, proofPanel, emptyClick, shownButton, click, written]
        {
            auto* view = canvas();
            if (view == nullptr)
                return check(false, "la toile est là");
            emptyClick(*view);
            settle();
            run->before = written();
            press(Action::mixSong);
            clickBlock();
            settle();
            auto* shown = proofPanel();
            const auto measuring = mix_->stage() != ui::MixHost::Stage::idle;
            check(measuring, "le mixage tourne");
            check(shown != nullptr && shown->headline().title == "Bloc « 808 »", "le bloc est choisi");
            auto* cancel = shownButton("Annuler");
            check(cancel != nullptr, "la barre du mixage et son « Annuler » restent");
            click(cancel, "Annuler");
        },
        [this, run, written]
        { return mix_->stage() == ui::MixHost::Stage::idle && written() == run->before; },
        60000.0);

    add(
        "le mixage du morceau relancé, jusqu'à sa carte",
        [this, run, press, canvas, emptyClick, written]
        {
            if (auto* view = canvas(); view != nullptr)
                emptyClick(*view);
            settle();
            run->before = written();
            run->depth = depth();
            press(Action::mixSong);
        },
        [this] { return mix_->stage() == ui::MixHost::Stage::ready; },
        120000.0);

    // The two files are aligned off the message thread: « Avant » pressed before is heard
    // when they are.
    add(
        "« Avant », pressé pendant l'alignement, s'entend ensuite",
        [this, shownButton, click]
        {
            click(shownButton("Avant"), "Avant");
            settle();
        },
        [this] { return mix_->listening(); },
        15000.0);

    add("« Avant », « Après » : l'un, puis l'autre",
        [this, shownButton, click]
        {
            check(mix_->listening() && !mix_->listeningAfter(), "« Avant » s'entend");
            click(shownButton(juce::String::fromUTF8("Après")), "Après");
            settle();
            check(mix_->listening() && mix_->listeningAfter(), "« Après » s'entend");
        });

    // An « Avant » heard twice: the comparison is a second callback of the card,
    // summed with the song's. Each side is read where it sounds: the master's meter, the comparison's
    // own count.
    const auto master = engine::MeterTapPlugin::masterStrip.toStdString();
    add("Espace pendant l'écoute : l'écoute se tait, le morceau ne démarre pas",
        [this]
        {
            view_.grabKeyboardFocus();
            static_cast<void>(handKey(juce::KeyPress{juce::KeyPress::spaceKey}));
            settle();
            check(!mix_->listening(), "l'écoute s'est tue");
            check(!clock_.isPlaying() && !state_.transport().playing, "le morceau n'a pas démarré");
        });

    add(
        "Espace encore : le morceau joue",
        [this]
        {
            view_.grabKeyboardFocus();
            static_cast<void>(handKey(juce::KeyPress{juce::KeyPress::spaceKey}));
        },
        [this, master] { return clock_.isPlaying() && levelOf(master).peakDb > -60.0f; },
        8000.0);

    add(
        "« Avant » pendant que le morceau joue : le morceau s'arrête, un seul son",
        [this, shownButton, click] { click(shownButton("Avant"), "Avant"); },
        [this, master]
        {
            return mix_->listening() && !clock_.isPlaying() &&
                   levelOf(master).peakDb <= engine::StripLevel::floorDb + 1.0f;
        },
        8000.0);

    add("« Voir dans le Mixer » : le flux, la proposition dans le graphe ; « Tranches » ; « Proposition » la "
        "ramène",
        [this, shownButton, click]
        {
            click(shownButton("Voir dans le Mixer"), "Voir dans le Mixer");
            settle();
            auto* mixer = dynamic_cast<ui::MixerPanel*>(panel("mixer"));
            check(mixer != nullptr && mixer->isShowing(), "le Mixer est à l'écran");
            if (mixer == nullptr)
                return;
            // Under an open proposal, Flux and Tranches stayed empty.
            const ui::FluxPanel* flux = nullptr;
            for (auto* child : mixer->getChildren())
                if (auto* found = dynamic_cast<ui::FluxPanel*>(child); found != nullptr)
                    flux = found;
            check(mixer->view() == ui::MixerPanel::View::flux && !mixer->proposalShown(), "le flux, devant");
            check(flux != nullptr && flux->isShowing() && flux->showingProposal(),
                  "le graphe montre la proposition");
            mixer->showView(ui::MixerPanel::View::strips);
            settle();
            check(!mixer->proposalShown() && mixer->stripOf(state_.master().id) != nullptr &&
                      mixer->stripOf(state_.master().id)->isShowing(),
                  "« Tranches » : les tranches, devant");
            check(mixer->mixButton().getButtonText() == "Proposition", "« Proposition » pour revenir");
            handClick(mixer->mixButton(), mixer->mixButton().getLocalBounds().getCentre());
            settle();
            check(mixer->proposalShown() && mix_->stage() == ui::MixHost::Stage::ready,
                  "la proposition est revenue, toujours ouverte");
            mixer->showView(ui::MixerPanel::View::flux);
            static_cast<void>(view_.showPage("copilot", true));
            settle();
        });

    add("le mixage du morceau gardé : un groupe, au nom de qui a décidé ; Ctrl+Z",
        [this, run, pressCard, written]
        {
            const auto* proposal = mix_->proposal();
            check(proposal != nullptr, "une proposition à garder");
            const auto author = proposal != nullptr ? domain::mix::authorOf(*proposal) : domain::Actor::user;
            pressCard(true);
            settle();
            check(depth() == run->depth + 1,
                  "une entrée d'historique : " + std::to_string(depth() - run->depth));
            const auto journal = bus_.journal();
            const auto* origin = journal.empty() ? nullptr : journal.back().find("origin");
            const auto actor =
                origin != nullptr ? origin->stringAt("actor") : domain::Result<std::string>{""};
            check(actor && actor.value() == domain::describe(author), "au nom de qui a décidé");
            static_cast<void>(bus_.undo());
            check(written() == run->before, "un Ctrl+Z, à l'octet");
        });

    // A bar at the top and a short panel leave the terminal its place.
    add("une barre en tête, un panneau court : le terminal reste dans le panneau, rien ne se couvre",
        [this, clickBlock, proofPanel]
        {
            clickBlock();
            settle();
            auto* shown = proofPanel();
            if (shown == nullptr || mix_ == nullptr)
                return check(false, "le panneau Proof et le mixage sont là");
            mix_->start();
            settle();
            check(mix_->stage() != ui::MixHost::Stage::idle, "une barre en tête : le mixage mesure");
            const auto full = shown->getBounds();
            for (const auto height : {full.getHeight(), 520, 440, 380})
            {
                shown->setSize(full.getWidth(), std::min(height, full.getHeight()));
                const auto& terminal = shown->terminal();
                const auto at = std::to_string(shown->getHeight()) + " px";
                check(terminal.isVisible() && shown->getLocalBounds().contains(terminal.getBounds()) &&
                          !terminal.getBounds().isEmpty(),
                      at + " : le terminal dans le panneau");
                auto doors = 0;
                for (auto* child : shown->getChildren())
                {
                    if (child == &terminal || !child->isVisible() || child->getBounds().isEmpty())
                        continue;
                    check(!child->getBounds().intersects(terminal.getBounds()),
                          at + " : « " + child->getTitle().toStdString() + child->getName().toStdString() +
                              " » ne couvre pas le terminal");
                    doors += dynamic_cast<juce::Button*>(child) != nullptr && child->getY() < terminal.getY()
                                 ? 1
                                 : 0;
                }
                note(at + " : " + std::to_string(doors) + " boutons au-dessus du terminal");
            }
            mix_->cancel();
            shown->setSize(full.getWidth(), full.getHeight());
            settle();
            check(mix_->stage() == ui::MixHost::Stage::idle, "le mixage annulé");
        });

    // The sentence first: in a
    // short panel, an action that could not run is said, the last door giving way.
    add("un panneau court : la phrase d'une action qui n'a pas pu se faire passe avant la dernière porte",
        [this, proofPanel]
        {
            auto* shown = proofPanel();
            if (shown == nullptr)
                return check(false, "le panneau Proof est là");
            const auto full = shown->getBounds();
            const auto wanted = shown->actionsShown().size();
            const auto visible = [shown, wanted]
            {
                std::size_t count = 0;
                for (std::size_t index = 0; index < wanted; ++index)
                    if (auto* door = shown->actionButton(shown->actionsShown()[index]); door != nullptr)
                        ++count;
                return count;
            };
            // As short as the panel goes with every door shown: a fixed 380 px stopped
            // being short when the panel lost its head band.
            auto height = full.getHeight();
            while (height > 4)
            {
                shown->setSize(full.getWidth(), height - 4);
                if (visible() < wanted)
                    break;
                height -= 4;
            }
            shown->setSize(full.getWidth(), height);
            const auto before = visible();
            shown->sayForCheck(juce::String::fromUTF8(
                "Le son du clip ne se lit pas : glisse de nouveau son fichier sur la toile."));
            const auto after = visible();
            note(std::to_string(shown->getHeight()) + " px : " + std::to_string(before) +
                 " portes sans la phrase, " + std::to_string(after) + " avec, sur " + std::to_string(wanted));
            check(shown->saidShown(), "la phrase est dite");
            check(after < wanted, "une porte au moins lui a laissé sa place");
            check(after >= 1, "une porte reste");
            check(shown->getLocalBounds().contains(shown->terminal().getBounds()),
                  "le terminal dans le panneau");
            shown->sayForCheck({});
            check(!shown->saidShown() || wanted == 0, "la phrase partie, les portes reprennent la place");
            shown->setSize(full.getWidth(), full.getHeight());
            settle();
        });

    // The kit stops measuring later than it is asked to: until then its
    // bar heads the panel, and a short panel has no room for the fifth door.
    add(
        "« Un kit dans mes samples » ouvre la page Kit, sa mesure annulée",
        [this, press, canvas, emptyClick]
        {
            if (auto* view = canvas(); view != nullptr)
                emptyClick(*view);
            settle();
            press(Action::kit);
            settle();
            check(panel("kit") != nullptr && panel("kit")->isShowing(), "la page Kit est à l'écran");
            if (kitSession_ != nullptr)
                kitSession_->cancel();
        },
        [this] { return kitSession_ == nullptr || kitSession_->stage() != ui::KitHost::Stage::indexing; });

    // With the reference's sections, « Arranger » shows and « Proposer des inserts » falls past the fifth
    // door: the door is pressed on the song without a direction, then the
    // direction comes back.
    add("« Proposer des inserts » ouvre le Mixer, sur la vue des bus",
        [this, press, proofPanel]
        {
            static_cast<void>(view_.showPage("copilot", true));
            settle();
            auto* shown = proofPanel();
            const auto doors = shown != nullptr ? shown->actionsShown() : std::vector<Action>{};
            const auto arranges = std::find(doors.begin(), doors.end(), Action::arrange) != doors.end();
            if (arranges)
            {
                check(std::find(doors.begin(), doors.end(), Action::buses) == doors.end(),
                      "avec « Arranger », « Proposer des inserts » passe après la cinquième porte");
                check(
                    bus_.execute(std::make_unique<domain::SetDirection>(domain::direction::Direction{})).ok(),
                    "la direction retirée le temps de la porte");
                settle();
            }
            press(Action::buses);
            settle();
            auto* mixer = dynamic_cast<ui::MixerPanel*>(panel("mixer"));
            check(mixer != nullptr && mixer->isShowing() && mixer->view() == ui::MixerPanel::View::buses,
                  "le Mixer est à l'écran, sur la vue des bus");
            if (arranges)
                check(bus_.undo().ok(), "la direction revenue");
        });

    add("« Lire mon morceau », sans clé : les remarques des règles, dites dans le panneau",
        [this, press, proofPanel, written]
        {
            static_cast<void>(view_.showPage("copilot", true));
            settle();
            const auto before = written();
            press(Action::readSong);
            settle();
            auto* shown = proofPanel();
            check(shown != nullptr && shown->said().isNotEmpty(),
                  "le panneau dit : « " + (shown != nullptr ? shown->said().toStdString() : std::string{}) +
                      " »");
            check(written() == before, "une lecture n'écrit rien au journal");
        });

    // Nothing but the project tells the panel: no click, no card.
    add("un bloc choisi puis défait par Ctrl+Z : les portes du morceau reviennent",
        [this, run, proofPanel]
        {
            static_cast<void>(view_.showPage("copilot", true));
            const auto placed = domain::PlacementId::generate();
            std::vector<std::unique_ptr<domain::Command>> commands;
            commands.push_back(std::make_unique<domain::PlacePattern>(placed, run->pattern, 16.0));
            domain::GroupOptions group;
            group.label = "un second bloc";
            check(bus_.executeGroup(std::move(commands), group).ok(), "un second bloc de la 808");
            ui::proof::Focus chosen;
            chosen.kind = Kind::block;
            chosen.placement = placed;
            proof_->setFocus(chosen);
            settle();
            auto* shown = proofPanel();
            if (shown == nullptr)
                return check(false, "le panneau Proof est là");
            const auto has = [shown](Action action)
            { return std::ranges::find(shown->actionsShown(), action) != shown->actionsShown().end(); };
            check(!shown->actionsShown().empty() && shown->actionsShown().front() == Action::suite &&
                      shown->actionsShown().size() > 1,
                  "les portes du bloc, « La suite » en tête");
            static_cast<void>(bus_.undo());
            settle();
            check(shown->headline().title == "Le morceau", "« " + shown->headline().title + " »");
            check(has(Action::mixSong) && !has(Action::variation), "les portes du morceau");
        });

    // The voice not installed: « Installer l… » was cut
    // in the footer. Its button whole, above the state's line, and what it
    // downloads said under it.
    add("la voix absente : une ligne, « Installer (641 Mo) » au bout, ce qu'il télécharge dans son infobulle",
        [this, proofPanel]
        {
            auto* shown = proofPanel();
            if (shown == nullptr || voice_ == nullptr)
                return check(false, "le panneau Proof et la voix sont là");
            voice_->absentForTest(true);
            voice_->dispatchPendingMessages();
            settle();
            auto& talk = shown->talkButton();
            check(talk.isShowing() && talk.getButtonText() == juce::String::fromUTF8("Installer (641 Mo)"),
                  "le bouton : « " + talk.getButtonText().toStdString() + " »");
            const auto cuts = cutTexts(*shown);
            for (const auto& cut : cuts)
                note("texte coupé : " + cut);
            check(cuts.empty(), "aucun texte coupé dans le panneau (" + std::to_string(cuts.size()) + ")");
            const auto offer = shown->voiceOffer();
            check(offer.contains(juce::String::fromUTF8("641 Mo")) &&
                      offer.contains(juce::String::fromUTF8("ta machine")) && talk.getTooltip() == offer,
                  "l'infobulle dit la taille et où ça tourne : « " + talk.getTooltip().toStdString() + " »");
            const auto row = tokens_.integer("metric.history.rowHeight");
            check(talk.getHeight() <= row && talk.getX() > shown->getWidth() / 4,
                  "le bouton est au bout d'une ligne (" + talk.getBounds().toString().toStdString() + ")");
            voice_->absentForTest(false);
            voice_->dispatchPendingMessages();
            settle();
            check(shown->voiceOffer().isEmpty() || voice_->service().stage() == VoiceService::Stage::absent,
                  "installée, la phrase part");
        });

    addSampleProofSteps();
    addReplaceSteps();
}

} // namespace daw::app
