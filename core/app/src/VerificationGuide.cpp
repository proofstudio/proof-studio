// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "GuideView.h"
#include "Verification.h"
#include "daw/domain/commands/AddNote.h"
#include "daw/domain/commands/PatternCommands.h"
#include "daw/domain/commands/SetTrackVolume.h"
#include "daw/domain/commands/TrackCommands.h"
#include "daw/domain/serialization/Json.h"
#include "daw/ui/FrameTicker.h"
#include "daw/ui/model/Guide.h"
#include "daw/ui/panels/CanvasPanel.h"
#include "daw/ui/panels/ChannelRackPanel.h"

#include <array>
#include <memory>
#include <string>
#include <utility>

// --verify-montre-moi: « Montre-moi »
// played by the hand of the window on a project it builds. The copilot, from a
// table, shows how to unfold the roll and slips in a command: the ring is on the
// line's name, the gesture is F1's, nothing is applied. The hand clicks the name:
// the step is seen done. Then without the copilot, F1 and a route written by hand:
// a step already done is passed, a gesture of another kind is said and not undone,
// Échap leaves without folding the roll, « reprends » takes up, the hand writes the
// note. A page closed lights « Fenêtres ». The project ends as it began.

namespace daw::app
{
namespace
{

struct GuideRun
{
    domain::TrackId lead;
    domain::TrackId bass; // a second channel: a step says which one it waits for
    domain::PatternId pattern;
    domain::ClipId row;
    std::string before; // the project, written, before the guide
    std::size_t notes{0};
};

constexpr const char* showMe = "montre-moi comment déplier le piano-roll du lead";

} // namespace

void Verification::buildGuide()
{
    auto run = std::make_shared<GuideRun>();
    const auto canvas = [this] { return dynamic_cast<ui::CanvasPanel*>(panel("canvas")); };
    const auto rack = [this] { return dynamic_cast<ui::ChannelRackPanel*>(panel("channel_rack")); };
    const auto written = [this] { return domain::json::write(state_.toValue()); };
    const auto showing = [this] { return guide_ != nullptr && guide_->running(); };
    const auto said = [this](const std::string& words)
    {
        for (const auto& line : copilot_.transcript())
            if (line.text.find(words) != std::string::npos)
                return true;
        return false;
    };
    // The last Montre-moi steps in the conversation: how many, and the one reached.
    const auto pastilles = [this]() -> std::pair<std::size_t, std::size_t>
    {
        const auto lines = copilot_.transcript();
        for (auto line = lines.rbegin(); line != lines.rend(); ++line)
            if (line->from == ui::CopilotHost::Line::From::guide)
                return {line->steps.size(), line->reached};
        return {0, 0};
    };
    const auto notesOfLead = [this, run]
    {
        const auto* pattern = state_.findPattern(run->pattern);
        const auto* row = pattern != nullptr ? pattern->findClipForTrack(run->lead) : nullptr;
        return row != nullptr ? row->notes.size() : std::size_t{0};
    };
    // Where the ring is, in a panel's pixels: what the hand aims at.
    const auto ringIn = [this](juce::Component& target)
    { return target.getLocalPoint(guide_, guide_->ringArea().getCentre()); };

    add(
        "un projet : une ligne « Lead » et ses notes ; la toile et le rack à l'écran ; le copilote d'une "
        "table",
        [this, run, written]
        {
            if (guide_ == nullptr)
                return check(false, "Montre-moi est dans la fenêtre");
            run->lead = domain::TrackId::generate();
            run->pattern = domain::PatternId::generate();
            run->row = domain::ClipId::generate();
            std::vector<std::unique_ptr<domain::Command>> commands;
            commands.push_back(
                std::make_unique<domain::AddTrack>(run->lead, "Lead", 0.0, domain::TrackId::generate()));
            run->bass = domain::TrackId::generate();
            commands.push_back(
                std::make_unique<domain::AddTrack>(run->bass, "Basse", 0.0, domain::TrackId::generate()));
            commands.push_back(std::make_unique<domain::CreatePattern>(run->pattern, "Lead", 8.0));
            commands.push_back(std::make_unique<domain::AddPatternTrack>(run->pattern, run->row, run->lead));
            for (const auto& [pitch, start] :
                 std::array<std::pair<int, double>, 4>{{{76, 0.0}, {74, 1.0}, {72, 2.0}, {69, 3.0}}})
            {
                domain::Note note{};
                note.id = domain::NoteId::generate();
                note.pitch = pitch;
                note.velocity = 100;
                note.startBeats = start;
                note.lengthBeats = 0.75;
                commands.push_back(std::make_unique<domain::AddNote>(run->row, note));
            }
            commands.push_back(
                std::make_unique<domain::PlacePattern>(domain::PlacementId::generate(), run->pattern, 0.0));
            domain::GroupOptions group;
            group.label = "le projet de --verify-montre-moi";
            check(bus_.executeGroup(std::move(commands), group).ok(), "le projet s'écrit");
            bus_.clearHistory();
            static_cast<void>(view_.showPage("canvas", true));
            static_cast<void>(view_.showPage("channel_rack", true));
            static_cast<void>(view_.showPage("copilot", true));
            static_cast<void>(view_.showPage("mixer", false));

            // The copilot shows, and slips in a command: the step is the person's, never applied.
            const auto table = juce::String::fromUTF8(R"({")") + juce::String::fromUTF8(showMe) +
                               juce::String::fromUTF8(R"(": {"text": "Je te montre.", "commands": [
                {"name": "guide.show", "arguments": {"steps": [
                    {"target": "canvas.line_name", "subject": "Lead", "phrase": "Clique sur le nom « Lead »"}]}},
                {"name": "track.add", "arguments": {"trackId": "$new:intrus", "name": "Intrus", "volumeDb": 0.0}}]}})");
            check(folder_.getChildFile("copilote-table.json").replaceWithText(table), "la table du copilote");
            run->before = written();
            run->notes = 4;
            settle();
        },
        [this] { return copilot_.status() == ui::CopilotHost::Status::ready; },
        60000.0);

    add(
        "le copilote montre : l'anneau sur le nom « Lead », le geste de F1, et rien de fait à sa place",
        [this] { copilot_.ask(showMe); },
        [this, showing] { return showing() && copilot_.status() == ui::CopilotHost::Status::ready; },
        30000.0);
    add("ce que le guide dit et où il est",
        [this, run, canvas, written, said, ringIn, pastilles]
        {
            auto* view = canvas();
            if (view == nullptr || guide_ == nullptr)
                return check(false, "la toile et le guide");
            check(guide_->stepCount() == 1, "une étape : " + std::to_string(guide_->stepCount()));
            check(guide_->cardGesture() == "clic sur le nom d'une ligne",
                  "le geste de F1, mot pour mot : « " + guide_->cardGesture() + " »");
            check(guide_->cardTitle() == "Clique sur le nom « Lead »", "« " + guide_->cardTitle() + " »");
            const auto lane = state_.laneIndex(domain::ProjectState::laneOfPattern(run->pattern));
            const auto at = ringIn(*view);
            const auto row = view->pointFor(lane ? static_cast<int>(lane.value()) : 0, 0.0);
            check(at.x < view->timelineArea().getX(), "l'anneau est dans la colonne des noms");
            check(std::abs(at.y - row.y) <= 6,
                  "l'anneau est sur la ligne « Lead » : " + std::to_string(at.y) + " pour " +
                      std::to_string(row.y));
            check(!guide_->cardArea().intersects(guide_->ringArea()), "la carte est à côté, jamais dessus");
            check(written() == run->before, "rien n'est appliqué : ni « Intrus », ni autre chose");
            check(said("Je te montre, tu fais"), "le DAW dit les étapes dans la conversation");
            check(pastilles() == std::pair<std::size_t, std::size_t>{1, 0},
                  "une pastille, allumée : " + std::to_string(pastilles().first) + " étapes, à la " +
                      std::to_string(pastilles().second + 1));
            check(said("Je te montre."), "la phrase du copilote");
        });

    add(
        "la main clique sur le nom « Lead » : l'étape est vue faite, le piano-roll déplié",
        [this, canvas, ringIn]
        {
            if (auto* view = canvas(); view != nullptr)
                handClick(*view, ringIn(*view));
        },
        [this, showing] { return !showing() || guide_->cardTitle() == "Fait"; },
        5000.0);
    add("le roll est celui de « Lead », par la main",
        [this, run, canvas]
        {
            auto* view = canvas();
            check(view != nullptr && view->rollTrack() == run->lead, "le piano-roll de « Lead » est déplié");
        });
    add("le guide fini le dit, et s'en va", [] {}, [showing] { return !showing(); }, 6000.0);
    add("« Montre-moi : fait » dans la conversation",
        [this, said, pastilles]
        {
            check(said("Montre-moi : fait, 1 sur 1."), "le guide fini est dit");
            check(pastilles().second == 1, "la pastille cochée");
        });

    // A command step waits for its command on its subject, not on any channel.
    constexpr const char* bassVolume = "montre-moi le volume de la basse";
    add(
        "« montre-moi le volume de la basse » : une étape sur le volume de « Basse »",
        [this]
        {
            const auto table = juce::String::fromUTF8(R"({")") + juce::String::fromUTF8(bassVolume) +
                               juce::String::fromUTF8(R"(": {"text": "Je te montre.", "commands": [
                {"name": "guide.show", "arguments": {"steps": [
                    {"target": "rack.volume", "subject": "Basse", "phrase": "Baisse le volume de « Basse »"}]}}]}})");
            check(folder_.getChildFile("copilote-table.json").replaceWithText(table), "la table du copilote");
            // « Réduire les animations », the ring laid at once; the screen let go
            // (a verification holds it still), so that only the setting decides.
            ui::FrameTicker::holdStill(false);
            ui::FrameTicker::setReduced(true);
            copilot_.ask(bassVolume);
        },
        [this, showing] { return showing() && copilot_.status() == ui::CopilotHost::Status::ready; },
        30000.0);
    add("le volume d'un autre canal ne fait pas l'étape ; celui de « Basse » la fait",
        [this, run, showing]
        {
            check(guide_ != nullptr && guide_->ringTraceMs() == 0.0,
                  "animations réduites : l'anneau posé d'un coup");
            ui::FrameTicker::setReduced(false);
            ui::FrameTicker::holdStill(true);
            static_cast<void>(bus_.execute(std::make_unique<domain::SetTrackVolume>(run->lead, -3.0)));
            settle();
            check(showing() && guide_->cardTitle().rfind("Pas encore", 0) == 0,
                  "le volume de « Lead » : « " + guide_->cardTitle() + " »");
            static_cast<void>(bus_.execute(std::make_unique<domain::SetTrackVolume>(run->bass, -3.0)));
            settle();
            check(!showing() || guide_->cardTitle() == "Fait",
                  "le volume de « Basse » : « " + (showing() ? guide_->cardTitle() : std::string{"fini"}) +
                      " »");
            static_cast<void>(bus_.undo());
            static_cast<void>(bus_.undo());
        });
    add("le guide du volume fini s'en va", [] {}, [showing] { return !showing(); }, 6000.0);

    // A note says its row, not its channel: a step on the steps of a channel is done by a note in its row.
    constexpr const char* leadSteps = "montre-moi les pas du lead";
    add(
        "« montre-moi les pas du lead » : une étape sur les pas de « Lead »",
        [this]
        {
            const auto table = juce::String::fromUTF8(R"({")") + juce::String::fromUTF8(leadSteps) +
                               juce::String::fromUTF8(R"(": {"text": "Je te montre.", "commands": [
                {"name": "guide.show", "arguments": {"steps": [
                    {"target": "rack.steps", "subject": "Lead", "phrase": "Allume un pas de « Lead »"}]}}]}})");
            check(folder_.getChildFile("copilote-table.json").replaceWithText(table), "la table du copilote");
            copilot_.ask(leadSteps);
        },
        [this, showing] { return showing() && copilot_.status() == ui::CopilotHost::Status::ready; },
        30000.0);
    add("une note dans la rangée de « Lead » fait l'étape",
        [this, run, showing]
        {
            domain::Note note{};
            note.id = domain::NoteId::generate();
            note.pitch = 60;
            note.velocity = 100;
            note.startBeats = 6.0;
            note.lengthBeats = 0.25;
            static_cast<void>(bus_.execute(std::make_unique<domain::AddNote>(run->row, note)));
            settle();
            check(!showing() || guide_->cardTitle() == "Fait",
                  "la note de « Lead » : « " + (showing() ? guide_->cardTitle() : std::string{"fini"}) +
                      " »");
            static_cast<void>(bus_.undo());
        });
    add("le guide des pas fini s'en va", [] {}, [showing] { return !showing(); }, 6000.0);

    // Without the copilot, as without a key: F1's words and the routes written by hand.
    add(
        "le copilote arrêté, comme sans clé",
        [this]
        {
            if (killCopilot_)
                killCopilot_();
        },
        [this]
        {
            return copilot_.status() == ui::CopilotHost::Status::stopped ||
                   copilot_.status() == ui::CopilotHost::Status::failed;
        },
        20000.0);
    add(
        "« montre-moi comment écrire une mélodie » : le parcours écrit, l'étape déjà faite sautée",
        [this] { copilot_.ask("montre-moi comment écrire une mélodie"); },
        showing,
        4000.0);
    add("l'anneau sur les rangées du roll",
        [this, canvas, ringIn, pastilles]
        {
            auto* view = canvas();
            if (view == nullptr || guide_ == nullptr)
                return check(false, "la toile et le guide");
            check(guide_->stepCount() == 2 && guide_->stepIndex() == 1,
                  "deux étapes, la première passée (le roll déjà déplié) : " +
                      std::to_string(guide_->stepIndex() + 1) + " sur " +
                      std::to_string(guide_->stepCount()));
            check(pastilles() == std::pair<std::size_t, std::size_t>{2, 1},
                  "deux pastilles, la première cochée : " + std::to_string(pastilles().first) + ", à la " +
                      std::to_string(pastilles().second + 1));
            const auto parts = view->rollParts();
            check(parts.has_value() && parts->rows.contains(ringIn(*view)), "l'anneau est sur le roll");
            check(guide_->cardGesture() == "piano-roll : clic, glisser une note",
                  "« " + guide_->cardGesture() + " »");
        });

    add(
        "la main fait autre chose (M du canal « Lead ») : la carte le dit, rien n'est défait",
        [this, run, rack]
        {
            auto* view = rack();
            if (view == nullptr)
                return check(false, "le rack est là");
            const auto row = state_.trackIndex(run->lead);
            const auto mute =
                view->partBounds(row ? static_cast<int>(row.value()) : 0, ui::ChannelRackPanel::Part::mute);
            handClick(*view, mute.getCentre());
        },
        [this] { return guide_ != nullptr && guide_->cardTitle().rfind("Pas encore", 0) == 0; },
        4000.0);
    add("le geste de la personne reste",
        [this, run]
        {
            const auto* track = state_.findTrack(run->lead);
            check(track != nullptr && track->muted, "« Lead » est muet : le guide n'a rien défait");
            check(guide_->cardLine().find("Ctrl+Z") != std::string::npos, "« " + guide_->cardLine() + " »");
            static_cast<void>(bus_.undo());
        });

    auto focusedAt = std::make_shared<double>(0.0);
    add(
        "les touches sur la toile, où Échap seul replierait le roll",
        [canvas, focusedAt]
        {
            if (auto* view = canvas(); view != nullptr)
                view->grabKeyboardFocus();
            *focusedAt = juce::Time::getMillisecondCounterHiRes();
        },
        // The guide follows the keys at its own pace (a tenth of a second): three of them.
        [focusedAt] { return juce::Time::getMillisecondCounterHiRes() - *focusedAt > 300.0; },
        2000.0);
    add(
        "Échap sort du guide, et ne fait rien d'autre : le piano-roll reste déplié",
        [this] { handKey(juce::KeyPress{juce::KeyPress::escapeKey}); },
        [showing] { return !showing(); },
        3000.0);
    add("arrêté, dit, et repris plus tard",
        [this, run, canvas, said]
        {
            auto* view = canvas();
            check(view != nullptr && view->rollTrack() == run->lead,
                  "le roll n'est pas replié par cet Échap");
            check(guide_->resumable(), "le guide arrêté se reprend");
            check(said("Arrêté à l'étape 2 sur 2"), "l'arrêt est dit");
        });
    add("« reprends » : le guide reprend à l'étape 2", [this] { copilot_.ask("reprends"); }, showing, 3000.0);
    add("à l'étape 2",
        [this] { check(guide_->stepIndex() == 1, "étape " + std::to_string(guide_->stepIndex() + 1)); });

    add(
        "la main écrit une note dans le roll : l'étape est vue faite",
        [this, canvas]
        {
            // Near the ring's top right, where the Lead has no note: its centre fell on one once the roll
            // showed two octaves, and a click on a note writes none.
            const auto ring = guide_->ringArea();
            if (auto* view = canvas(); view != nullptr)
                handClick(
                    *view,
                    view->getLocalPoint(
                        guide_, ring.getTopRight().translated(-ring.getWidth() / 8, ring.getHeight() / 8)));
        },
        [this, showing] { return !showing() || guide_->cardTitle() == "Fait"; },
        5000.0);
    add("la note est celle de la main",
        [this, run, notesOfLead]
        { check(notesOfLead() == run->notes + 1, "une note de plus : " + std::to_string(notesOfLead())); });
    add("le guide fini s'en va", [] {}, [showing] { return !showing(); }, 6000.0);

    add(
        "une page fermée : « montre-moi comment mettre une réverbe » allume « Fenêtres »",
        [this] { copilot_.ask("montre-moi comment mettre une réverbe"); },
        showing,
        3000.0);
    add("le Mixer est fermé : la carte dit de l'ouvrir, l'anneau est sur « Fenêtres »",
        [this]
        {
            check(guide_->cardTitle().rfind("Ouvre le Mixer", 0) == 0, "« " + guide_->cardTitle() + " »");
            auto& windows = titleBar_.windowsButton();
            const auto area = guide_->getLocalArea(&windows, windows.getLocalBounds());
            check(guide_->ringArea().contains(area.getCentre()), "l'anneau est sur « Fenêtres »");
            // The person opens it, as F10 does.
            static_cast<void>(view_.showPage("mixer", true));
        });
    add(
        "le Mixer ouvert : l'étape passe sur lui",
        [] {},
        [this] { return guide_->cardTitle().rfind("Ouvre", 0) != 0; },
        3000.0);
    add("l'anneau est dans le Mixer, Échap sort",
        [this]
        {
            auto* mixer = panel("mixer");
            check(mixer != nullptr && !guide_->ringArea().isEmpty() &&
                      guide_->getLocalArea(mixer, mixer->getLocalBounds()).intersects(guide_->ringArea()),
                  "l'anneau est dans le Mixer");
            handKey(juce::KeyPress{juce::KeyPress::escapeKey});
            static_cast<void>(view_.showPage("mixer", false));
        });

    // The wheel at the window's edge was cut off; a page brought
    // over the step's by the wheel froze the guide (its ring lit the page above, the click went there); the
    // card beside a wide ring left the window.
    const auto tabHeld = std::make_shared<bool>(false);
    const auto wheelTo = [this, tabHeld](std::size_t sector)
    {
        // A brief press: the wheel stays, a click chooses (as VerificationGestures plays it).
        *tabHeld = true;
        view_.setTabDownForTest([tabHeld] { return *tabHeld; });
        static_cast<void>(handKey(juce::KeyPress{juce::KeyPress::tabKey}));
        *tabHeld = false;
        view_.releaseRadial();
        auto& radial = view_.radial();
        if (radial.isOpen())
            handClick(view_, radial.sectorCentre(sector));
    };
    add("la roue ouverte au bord de la fenêtre : entière, la main amenée à son centre",
        [this, tabHeld]
        {
            auto moved = std::make_shared<std::optional<juce::Point<int>>>();
            view_.setPointerMoverForTest([moved](juce::Point<int> to) { *moved = to; });
            handMove(view_, {2, view_.getHeight() - 2});
            *tabHeld = true;
            view_.setTabDownForTest([tabHeld] { return *tabHeld; });
            check(handKey(juce::KeyPress{juce::KeyPress::tabKey}), "Tab est pris");
            auto& radial = view_.radial();
            const auto radius = tokens_.integer("metric.radial.radius");
            const auto disc = juce::Rectangle<int>{2 * radius, 2 * radius}.withCentre(radial.centre());
            check(radial.isOpen() && view_.getLocalBounds().contains(disc),
                  "la roue est entière : centre " + radial.centre().toString().toStdString());
            check(moved->has_value() && **moved == radial.centre(), "la main est amenée au centre");
            *tabHeld = false;
            view_.releaseRadial();
            check(radial.isOpen(), "relâchée aussitôt, au centre : elle reste, aucune page choisie");
            check(handKey(juce::KeyPress{juce::KeyPress::escapeKey}) && !radial.isOpen(), "Échap la ferme");
            view_.setPointerMoverForTest([](juce::Point<int>) {});
        });

    auto rackWas = std::make_shared<juce::Rectangle<int>>();
    add(
        "« montre-moi comment écrire une mélodie » : l'étape de la note, sur la toile",
        [this] { copilot_.ask("montre-moi comment écrire une mélodie"); },
        [this, showing] { return showing() && guide_->stepIndex() == 1; },
        4000.0);
    add(
        "le rack posé sur la toile, puis mis devant par la roue : la carte le dit, l'anneau sur « Fenêtres »",
        [this, canvas, rackWas, wheelTo]
        {
            auto* rackPage = view_.pageWindow("channel_rack");
            auto* canvasPage = view_.pageWindow("canvas");
            if (rackPage == nullptr || canvasPage == nullptr || canvas() == nullptr)
                return check(false, "la toile et le rack");
            *rackWas = rackPage->getBounds();
            view_.movePage("channel_rack", canvasPage->getBounds());
            wheelTo(1);
        },
        [this] { return guide_->cardTitle().find("est sous une autre page") != std::string::npos; },
        3000.0);
    add("la page couverte dite, rien n'attend un clic qui irait au rack",
        [this]
        {
            check(view_.frontPage() == "channel_rack", "le rack est devant : " + view_.frontPage());
            check(guide_->cardTitle().find("Tab") != std::string::npos, "« " + guide_->cardTitle() + " »");
            auto& windows = titleBar_.windowsButton();
            check(guide_->ringArea().contains(
                      guide_->getLocalArea(&windows, windows.getLocalBounds()).getCentre()),
                  "l'anneau est sur « Fenêtres »");
            check(guide_->getLocalBounds().contains(guide_->cardArea()),
                  "la carte est entière dans la fenêtre");
        });
    add(
        "la toile ramenée devant par la roue : l'étape reprend, sur le roll",
        [wheelTo] { wheelTo(0); },
        [this] { return guide_->cardGesture() == "piano-roll : clic, glisser une note"; },
        3000.0);
    add("l'étape reprise, la carte entière ; Échap sort, le rack rendu à sa place",
        [this, canvas, ringIn, rackWas]
        {
            auto* view = canvas();
            const auto parts = view != nullptr ? view->rollParts() : std::nullopt;
            check(parts.has_value() && parts->rows.contains(ringIn(*view)), "l'anneau est sur le roll");
            check(guide_->getLocalBounds().contains(guide_->cardArea()),
                  "la carte est entière dans la fenêtre");
            handKey(juce::KeyPress{juce::KeyPress::escapeKey});
            view_.movePage("channel_rack", *rackWas);
        });
    add("le guide de la mélodie fermé par Échap", [] {}, [showing] { return !showing(); }, 3000.0);

    // « Ton premier beat »: the route written by hand that the fourth departure starts, never the
    // model. The departure lays the kit (--verify-proof plays it): typed in this
    // project, which has no « Kick », the guide says so and where it comes from, without « plus là ».
    add(
        "« Ton premier beat » : le parcours écrit, sans le modèle",
        [this] { check(copilot_.showWritten("ton premier beat"), "le parcours répond"); },
        showing,
        3000.0);
    add("« Ton premier beat » sans kick : la carte le dit et nomme le départ ; Échap sort",
        [this]
        {
            check(guide_->stepCount() == ui::guide::route("ton premier beat")->steps.size(),
                  "les étapes du parcours : " + std::to_string(guide_->stepCount()));
            check(guide_->cardTitle() == "« Kick » n'est pas dans ce projet",
                  "« " + guide_->cardTitle() + " »");
            handKey(juce::KeyPress{juce::KeyPress::escapeKey});
        });
    add("« Ton premier beat » fermé par Échap", [] {}, [showing] { return !showing(); }, 3000.0);

    add("à la fin, le projet est celui du début",
        [this, run, written]
        {
            static_cast<void>(bus_.undo()); // the note the hand wrote
            check(written() == run->before, "le projet est revenu à l'octet");
        });
}

} // namespace daw::app
