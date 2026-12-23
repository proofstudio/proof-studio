// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "GuideView.h"
#include "TerminalSession.h"
#include "Verification.h"
#include "daw/domain/commands/AddNote.h"
#include "daw/domain/commands/PatternCommands.h"
#include "daw/domain/commands/TrackCommands.h"
#include "daw/domain/serialization/Json.h"
#include "daw/ui/panels/CanvasPanel.h"
#include "daw/ui/panels/CopilotPanel.h"

#include <array>
#include <cmath>
#include <memory>
#include <string>
#include <utility>

// The Proof panel (redone), played by the hand of the window: the cards of an empty
// project; a card that is a sentence, laid in the terminal for the person's AI and never sent; then what a
// request did, « Fait : … », over the terminal, « Refuser » to the byte, « Garder » that changes nothing, and
// Ctrl+Z. The request is answered from a table: no model, no key; the AI itself is --verify-ia's.

namespace daw::app
{

void Verification::buildCopilot()
{
    struct Run
    {
        domain::TrackId kick;
        domain::TrackId lead;
        std::string before;
        std::size_t lines{0};
    };
    auto run = std::make_shared<Run>();
    const auto proofPanel = [this] { return dynamic_cast<ui::CopilotPanel*>(panel("copilot")); };
    const auto canvas = [this] { return dynamic_cast<ui::CanvasPanel*>(panel("canvas")); };
    const auto written = [this] { return domain::json::write(state_.toValue()); };
    const auto table = [this] { return folder_.getChildFile("copilote-table.json"); };
    const auto click = [this](juce::Button* button, const std::string& what)
    {
        check(button != nullptr && button->isShowing(), "« " + what + " » est à l'écran");
        if (button != nullptr && button->isShowing())
            handClick(*button, button->getLocalBounds().getCentre());
    };
    // An answer has come once the transcript grew and the copilot is ready again.
    const auto answered = [this, run]
    {
        return copilot_.transcript().size() > run->lines + 1 &&
               copilot_.status() == ui::CopilotHost::Status::ready;
    };
    const auto lastFait = [this]
    {
        const auto lines = copilot_.transcript();
        for (auto at = lines.rbegin(); at != lines.rend(); ++at)
            if (at->from == ui::CopilotHost::Line::From::daw && at->text.rfind("Fait : ", 0) == 0)
                return *at;
        return ui::CopilotHost::Line{};
    };

    add(
        "un projet vide, le panneau Proof à l'écran, le copilote par une table",
        [this, table]
        {
            check(table().replaceWithText("{}"), "la table écrite");
            static_cast<void>(view_.showPage("copilot", true));
            settle();
        },
        [this, proofPanel]
        {
            return proofPanel() != nullptr && proofPanel()->isShowing() &&
                   copilot_.status() == ui::CopilotHost::Status::ready;
        },
        60000.0);

    add("le panneau s'ouvre sur ses cartes, le terminal dessous ; « Fais-moi un beat » et « Ton premier beat "
        "» en tête",
        [this, proofPanel]
        {
            auto* shown = proofPanel();
            if (shown == nullptr)
                return check(false, "le panneau Proof");
            check(shown->terminal().isShowing(), "le terminal sous les cartes");
            const auto& prompts = shown->promptsShown();
            check(prompts.size() >= 2 && prompts[0].kind == ui::proof::Prompt::Kind::beat &&
                      prompts[1].kind == ui::proof::Prompt::Kind::firstBeat,
                  "les deux cartes d'un projet vide, en tête");
            check(prompts.size() <= ui::proof::promptsAtMost,
                  std::to_string(prompts.size()) + " cartes, " + std::to_string(ui::proof::promptsAtMost) +
                      " au plus");
            for (const auto* title : {"Fais-moi un beat", "Ton premier beat"})
            {
                auto* card = shown->promptButton(title);
                check(card != nullptr && card->isShowing(), std::string{"« "} + title + " » à l'écran");
            }
        });

    add(
        "un morceau sans basse : un kick et une mélodie ; rien de choisi, la carte « Ajoute une basse »",
        [this, run, canvas, table]
        {
            run->kick = domain::TrackId::generate();
            run->lead = domain::TrackId::generate();
            const auto pattern = domain::PatternId::generate();
            const auto row = domain::ClipId::generate();
            std::vector<std::unique_ptr<domain::Command>> commands;
            commands.push_back(
                std::make_unique<domain::AddTrack>(run->kick, "Kick", 0.0, domain::TrackId::generate()));
            commands.push_back(
                std::make_unique<domain::AddTrack>(run->lead, "Lead", 0.0, domain::TrackId::generate()));
            commands.push_back(std::make_unique<domain::SetTrackRole>(run->lead, domain::MixRole::melody));
            commands.push_back(std::make_unique<domain::CreatePattern>(pattern, "Lead", 4.0));
            commands.push_back(std::make_unique<domain::AddPatternTrack>(pattern, row, run->lead));
            const std::array<std::pair<int, double>, 4> notes{{{72, 0.0}, {74, 1.0}, {76, 2.0}, {79, 3.0}}};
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
            commands.push_back(
                std::make_unique<domain::PlacePattern>(domain::PlacementId::generate(), pattern, 0.0));
            domain::GroupOptions group;
            group.label = "le projet de --verify-copilote";
            check(bus_.executeGroup(std::move(commands), group).ok(), "le projet s'écrit");
            bus_.clearHistory();

            // The test copilot's answers: the lead lowered, by the card's sentence and by a typed one.
            const auto lowered = [this, run](double db)
            {
                return juce::String{
                           R"({"text": "Le lead baissé.", "commands": [{"name": "track.set_volume", )"
                           R"("arguments": {"trackId": ")"} +
                       juce::String{run->lead.toString()} + R"(", "volumeDb": )" + juce::String{db, 1} +
                       "}}]}";
            };
            check(table().replaceWithText(juce::String{R"({")"} +
                                          juce::String::fromUTF8("Ajoute une basse au morceau.") + R"(": )" +
                                          lowered(-3.0) + R"(, "baisse le lead": )" + lowered(-2.0) + "}"),
                  "la table écrite");
            if (auto* view = canvas(); view != nullptr)
            {
                handClick(*view, view->toolArea(3).getCentre());
                handClick(*view, playlistBeat(0, 60.0));
            }
            settle();
        },
        [proofPanel]
        {
            auto* shown = proofPanel();
            auto* card = shown != nullptr ? shown->promptButton("Ajoute une basse") : nullptr;
            return card != nullptr && card->isShowing();
        },
        8000.0);

    add(
        "sans IA sur la machine, « Ajoute une basse » dit où en trouver une, rien ne change",
        [this, run, proofPanel, written, click]
        {
            auto* shown = proofPanel();
            if (shown == nullptr)
                return check(false, "le panneau Proof");
            check(shown->promptButton("Fais-moi un beat") == nullptr, "plus de beat sur un projet qui joue");
            run->before = written();
            run->lines = copilot_.transcript().size();
            click(shown->promptButton("Ajoute une basse"), "Ajoute une basse");
        },
        [proofPanel] { return proofPanel() != nullptr && proofPanel()->terminal().offersShown(); },
        8000.0);
    add(
        "une IA là : la même carte ouvre le terminal, et la phrase attend son champ",
        [this, proofPanel, click]
        {
            installAssistant("claude.cmd", "claude");
            terminal_->end(); // looks for it again
            settle();
            if (auto* shown = proofPanel(); shown != nullptr)
                click(shown->promptButton("Ajoute une basse"), "Ajoute une basse");
        },
        [this] { return terminalShows("\nFAUX-CONFIANCE"); },
        60000.0);
    add(
        "le dossier accepté, la phrase de la carte est dans le champ",
        [this, proofPanel]
        {
            check(terminal_->phraseWaits(), "elle attendait");
            static_cast<void>(proofPanel()->terminal().keyPressed(juce::KeyPress{juce::KeyPress::returnKey}));
        },
        [this] { return terminalShows("\n> Ajoute une basse au morceau."); },
        60000.0);
    add(
        "rien n'est parti sans la personne ; une demande faite, son reçu au-dessus du terminal",
        [this, run, written]
        {
            check(!terminalShows("FAUX-ENVOI=") && written() == run->before, "le projet à l'octet");
            terminal_->end();
            copilot_.ask("Ajoute une basse au morceau.");
        },
        answered,
        30000.0);

    add("« Fait : … » écrit par Proof, au groupe de la réponse ; « Garder » et « Refuser » dessous",
        [this, run, proofPanel, lastFait]
        {
            auto* shown = proofPanel();
            if (shown == nullptr)
                return check(false, "le panneau Proof");
            const auto fait = lastFait();
            note("ligne : « " + fait.text + " »");
            check(!fait.group.empty() && bus_.undoGroup().has_value() &&
                      fait.group == bus_.undoGroup()->toString(),
                  "« Fait : … » porte le groupe appliqué");
            check(shown->doneLine().toStdString() == fait.text, "le reçu la dit, mot pour mot");
            check(!shown->promptsShown().empty(), "les cartes restent là");
            check(shown->keepAnswerButton().isShowing() && shown->refuseAnswerButton().isShowing(),
                  "« Garder » et « Refuser » sous la réponse");
            const auto* lead = state_.findTrack(run->lead);
            check(lead != nullptr && std::abs(lead->volumeDb + 3.0) < 1e-6, "le lead à −3 dB");
        });

    add("« Refuser » : la réponse défaite, le projet rendu à l'octet, les boutons partis",
        [this, run, proofPanel, written, click]
        {
            auto* shown = proofPanel();
            if (shown == nullptr)
                return check(false, "le panneau Proof");
            click(&shown->refuseAnswerButton(), "Refuser");
            settle();
            check(written() == run->before, "le projet d'avant la demande, à l'octet");
            check(!shown->keepAnswerButton().isVisible() && !shown->refuseAnswerButton().isVisible(),
                  "« Garder » et « Refuser » partis");
        });

    add(
        "une autre demande, le kick à +3 dB",
        [this, run, written]
        {
            run->before = written();
            run->lines = copilot_.transcript().size();
            copilot_.ask("monte Kick de 3 dB");
        },
        answered,
        30000.0);

    add("« Fait : … » ; « Garder » signe sans rien changer",
        [this, run, proofPanel, written, click, lastFait]
        {
            auto* shown = proofPanel();
            if (shown == nullptr)
                return check(false, "le panneau Proof");
            const auto* kick = state_.findTrack(run->kick);
            check(kick != nullptr && std::abs(kick->volumeDb - 3.0) < 1e-6, "le kick à +3 dB");
            check(!lastFait().group.empty(), "« Fait : … » porte son groupe");
            const auto after = written();
            click(&shown->keepAnswerButton(), "Garder");
            settle();
            check(written() == after, "« Garder » ne change rien au projet");
            check(!shown->keepAnswerButton().isVisible() && !shown->refuseAnswerButton().isVisible(),
                  "« Garder » et « Refuser » partis");
        });

    add(
        "Ctrl+Z défait la demande gardée, à l'octet",
        [this] { key(juce::KeyPress{'z', juce::ModifierKeys::ctrlModifier, 0}); },
        [this, run, written] { return written() == run->before; },
        4000.0);

    // The guide stopped by Échap: said in the panel, and a card takes it up (no field any more
    // to write « reprends » in).
    add(
        "un guide commencé",
        [this] { check(copilot_.showWritten("ton premier beat"), "le parcours répond"); },
        [this] { return guide_ != nullptr && guide_->running(); },
        5000.0);
    add(
        "Échap l'arrête : le panneau le dit et propose « Reprendre le guide » en tête",
        [this] { static_cast<void>(handKey(juce::KeyPress{juce::KeyPress::escapeKey})); },
        [this, proofPanel]
        {
            auto* shown = proofPanel();
            return !guide_->running() && shown != nullptr && !shown->promptsShown().empty() &&
                   shown->promptsShown().front().title == "Reprendre le guide" &&
                   shown->told().startsWith(juce::String::fromUTF8("Arrêté à l'étape"));
        },
        5000.0);
    add(
        "la carte le reprend, et s'en va",
        [proofPanel, click]
        { click(proofPanel()->promptButton("Reprendre le guide"), "Reprendre le guide"); },
        [this, proofPanel]
        { return guide_->running() && proofPanel()->promptButton("Reprendre le guide") == nullptr; },
        5000.0);
    add(
        "Échap encore",
        [this] { static_cast<void>(handKey(juce::KeyPress{juce::KeyPress::escapeKey})); },
        [this] { return !guide_->running(); },
        5000.0);
}

} // namespace daw::app
