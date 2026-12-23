// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "CopilotBridge.h"
#include "LivePlay.h"
#include "NotesService.h"
#include "Verification.h"
#include "daw/domain/command/CommandEnvelope.h"
#include "daw/domain/commands/AddNote.h"
#include "daw/domain/commands/LaneCommands.h"
#include "daw/domain/commands/PatternCommands.h"
#include "daw/domain/commands/TrackCommands.h"
#include "daw/domain/commands/TransportCommands.h"
#include "daw/domain/generation/Learning.h"
#include "daw/domain/serialization/Json.h"
#include "daw/ui/model/SuiteCount.h"
#include "daw/ui/panels/CanvasPanel.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <tuple>
#include <vector>

namespace daw::app
{

namespace
{

using Ghosts = std::vector<domain::generation::GhostNote>;

struct SuiteRun
{
    domain::TrackId track{};
    domain::PatternId pattern{};
    domain::ClipId row{};
    domain::LaneId lane{};
    domain::PlacementId block{};
    std::string before;   // the project before the run, written
    std::size_t depth{0}; // the history before the run
    std::string written;  // the project once the hand wrote its note
    std::size_t depthWritten{0};
    double handAt{0.0}; // when the hand last let go, by this clock
    Ghosts first;       // the first suite shown, and the second
    Ghosts second;
    ui::suite::Count counted{}; // markov.melody before the run
};

[[nodiscard]] double nowMs()
{
    return juce::Time::getMillisecondCounterHiRes();
}

[[nodiscard]] bool inRange(const Ghosts& ghosts, double from, double to)
{
    return std::all_of(ghosts.begin(),
                       ghosts.end(),
                       [from, to](const domain::generation::GhostNote& ghost)
                       { return ghost.startBeats >= from && ghost.startBeats < to; });
}

// The message thread's pulse while a service is killed or slow: the longest gap between two
// ticks of a 10 ms timer. A canvas that waited for the service would show it.
struct Pulse final : juce::Timer
{
    static constexpr int tickMs = 10;
    double last{0.0};
    double longest{0.0};
    void restart()
    {
        last = nowMs();
        longest = 0.0;
        startTimer(tickMs);
    }
    void timerCallback() override
    {
        const auto now = nowMs();
        longest = std::max(longest, now - last);
        last = now;
    }
};

// The model of notes asked by the suite: the service this run starts, the source
// the suite had before, and what the steps measure.
struct ServiceRun
{
    std::unique_ptr<NotesService> service;
    ServiceSource* source{nullptr}; // the source the suite asks, owned by the suite host
    std::function<std::unique_ptr<domain::generation::NoteSource>(
        std::shared_ptr<const domain::generation::StyleModel>)>
        before;
    Pulse pulse;
    double since{0.0}; // the kill, or the request asked
    Ghosts shown;
    std::string written;
    std::size_t depth{0};
    ui::suite::Count counted{};
};

[[nodiscard]] ui::suite::Count countOf(const ui::SuiteHost* host, const std::string& key)
{
    if (host == nullptr)
        return {};
    const auto found = host->counts().find(key);
    return found != host->counts().end() ? found->second : ui::suite::Count{};
}

[[nodiscard]] Ghosts sorted(Ghosts ghosts)
{
    std::sort(ghosts.begin(),
              ghosts.end(),
              [](const auto& a, const auto& b)
              { return std::tie(a.startBeats, a.pitch) < std::tie(b.startBeats, b.pitch); });
    return ghosts;
}

} // namespace

// The suite in grey, played by the hand through the
// window: the pause after a note written in the unfolded roll, and not before; never while the
// hand holds or a take goes on; Alt + wheel, Space, Tab in one entry and Ctrl+Z to the byte, Escape
// and a click that write nothing; the switch, by Alt+S and by a click; the count read back from the
// disk. The run starts with the suite off (Verification::start), and leaves it off.
void Verification::addSuiteSteps()
{
    const auto canvas = [this] { return dynamic_cast<ui::CanvasPanel*>(panel("canvas")); };
    // JUCE's timer counts whole milliseconds of another clock than the one the canvas measures with: it fires
    // a few ms early (1498 ms seen in a full --verify). A pause cut short stays far below.
    constexpr double pauseAtLeast = ui::CanvasPanel::suitePauseMs - 16.0;
    auto run = std::make_shared<SuiteRun>();
    const auto written = [this] { return domain::json::write(state_.toValue()); };
    const auto rowNotes = [this, run]
    {
        const auto* clip = state_.findClip(run->row);
        return clip != nullptr ? clip->notes : std::vector<domain::Note>{};
    };
    const auto melody = [this]
    {
        if (suite_ == nullptr)
            return ui::suite::Count{};
        const auto found = suite_->counts().find("markov.melody");
        return found != suite_->counts().end() ? found->second : ui::suite::Count{};
    };
    // A click of the hand on a pitch at a beat of the block, in the unfolded roll.
    const auto clickAt = [this, canvas, run](double beats, int pitch, juce::ModifierKeys mods = {})
    {
        auto* view = canvas();
        const auto at = view != nullptr ? noteInSight(*view, run->block, run->track, beats, pitch)
                                        : std::optional<juce::Point<int>>{};
        check(at.has_value(), "le temps " + std::to_string(beats) + " de Lead est à l'écran");
        if (at.has_value())
            handClick(*view, *at, mods);
        settle();
        return at;
    };
    // The note on beat 2 clicked, then the empty on beat 3: the note written lasts as long as it
    // (a click on a note gives its length to the next), half a beat, and ends in the first bar.
    const auto writeOnThree = [this, run, clickAt]
    {
        static_cast<void>(clickAt(2.1, 76));
        static_cast<void>(clickAt(3.1, 74));
        run->handAt = nowMs();
    };
    const auto waited = [run](double ms) { return [run, ms] { return nowMs() - run->handAt >= ms; }; };
    const auto shown = [canvas] { return canvas() != nullptr && canvas()->suiteShown(); };

    add("Suite : un canal Lead, trois notes dans la première mesure ; son piano-roll déplié ; la suite "
        "rallumée",
        [this, canvas, run, written, melody]
        {
            if (clock_.isPlaying())
                static_cast<void>(bus_.execute(std::make_unique<domain::TransportStop>()));
            press("SONG");
            run->before = written();
            run->depth = depth();
            run->counted = melody();

            run->track = domain::TrackId::generate();
            run->pattern = domain::PatternId::generate();
            run->row = domain::ClipId::generate();
            run->lane = domain::LaneId::generate();
            run->block = domain::PlacementId::generate();
            std::vector<std::unique_ptr<domain::Command>> commands;
            commands.push_back(std::make_unique<domain::AddTrack>(run->track, "Lead", 0.0));
            commands.push_back(std::make_unique<domain::CreatePattern>(run->pattern, "Lead", 4.0));
            commands.push_back(std::make_unique<domain::AddPatternTrack>(run->pattern, run->row, run->track));
            for (const auto& [pitch, start] :
                 std::vector<std::pair<int, double>>{{69, 0.0}, {72, 1.0}, {76, 2.0}})
            {
                domain::Note note{};
                note.id = domain::NoteId::generate();
                note.pitch = pitch;
                note.velocity = 96;
                note.startBeats = start;
                note.lengthBeats = 0.5;
                commands.push_back(std::make_unique<domain::AddNote>(run->row, note));
            }
            commands.push_back(std::make_unique<domain::CreateLane>(run->lane, "Lead", 0));
            commands.push_back(
                std::make_unique<domain::PlacePattern>(run->block, run->pattern, 0.0, run->lane));
            domain::GroupOptions group{};
            group.label = "suite : un canal et trois notes";
            check(bus_.executeGroup(std::move(commands), group).ok(), "Lead et ses trois notes sont écrits");
            selection_.selectPattern(run->pattern);
            selection_.selectTrack(run->track);
            static_cast<void>(view_.showPage("canvas", true));
            settle();

            auto* view = canvas();
            if (view == nullptr || suite_ == nullptr)
                return check(false, "la toile et la suite");
            view->frameBlock(run->block);
            settle();
            if (const auto band = noteInSight(*view, run->block, run->track, 0.5, 69); band.has_value())
                handDoubleClick(*view, *band);
            settle();
            check(view->rollOpen() && view->rollTrack() == run->track, "le piano-roll de Lead est déplié");
            check(!suite_->on(), "la suite est coupée au départ de la vérification");
            suite_->setOn(true);
            const auto chip = view->suiteSwitchBounds();
            const auto gamme = view->scaleButtonBounds();
            check(suite_->on() && chip.has_value() && gamme.has_value() &&
                      chip->getCentreY() == gamme->getCentreY() && chip->getX() > gamme->getRight(),
                  "rallumée ; « Suite · Alt+S » dans la rangée des outils, après « Gamme »");
        });

    add(
        "Suite : une note écrite à la main sur le temps 4 ; la pause attend, rien n'est montré",
        [this, canvas, run, rowNotes, written, writeOnThree]
        {
            writeOnThree();
            auto* view = canvas();
            check(rowNotes().size() == 4, std::to_string(rowNotes().size()) + " notes dans la rangée");
            check(view != nullptr && view->suiteWaiting() && !view->suiteShown(), "la pause attend");
            run->written = written();
            run->depthWritten = depth();
        },
        // Half a second: the settle ticks and the step's capture add about as much before the next check,
        // which must fall well before the 1.5 s pause.
        waited(500.0));

    add(
        "Suite : à une seconde, toujours rien ; puis la suite paraît",
        [this, canvas, run]
        {
            // Its sweep goes on the clock; the steps after it read the state.
            ui::FrameTicker::holdStill(false);
            auto* view = canvas();
            check(view != nullptr && !view->suiteShown() && view->suiteWaiting(),
                  "pas de suite avant la pause (" + std::to_string(std::lround(nowMs() - run->handAt)) +
                      " ms après la main)");
        },
        shown);

    add("Suite : montrée 1,5 s après la main lâchée, en gris, dans la mesure qui suit ; rien n'est écrit ; "
        "comptée",
        [this, canvas, run, written, melody]
        {
            ui::FrameTicker::holdStill(true);
            auto* view = canvas();
            if (view == nullptr)
                return;
            check(view->suiteSweeps() > 0, "elle est arrivée par son balayage, de gauche à droite");
            const auto ms = view->suiteWaitedMs();
            check(ms >= pauseAtLeast,
                  "la pause mesurée par la toile : " + std::to_string(std::lround(ms)) + " ms");
            const auto range = view->suiteRange();
            check(range.has_value() && range->fromBeats == 4.0 && range->toBeats == 8.0,
                  "la plage de la suite : la deuxième mesure");
            run->first = view->suiteNotes();
            check(!run->first.empty() && inRange(run->first, 4.0, 8.0),
                  std::to_string(run->first.size()) + " notes grises, toutes dans la deuxième mesure");
            check(written() == run->written && depth() == run->depthWritten, "rien n'est écrit");
            check(melody().shown == run->counted.shown + 1, "montrée, comptée (markov.melody)");
            snapshot("suite-grise");
        });

    add("Suite : Alt + molette sur elle en montre une autre ; dans l'autre sens, la première revient, la "
        "même ; rien n'est écrit",
        [this, canvas, run, written]
        {
            auto* view = canvas();
            const auto at = view != nullptr ? noteInSight(*view, run->block, run->track, 5.0, 69)
                                            : std::optional<juce::Point<int>>{};
            if (!at.has_value())
                return check(false, "la suite est à l'écran");
            wheel(*view, *at, -0.1f, false, false, true);
            settle();
            run->second = view->suiteNotes();
            check(view->suiteShown() && view->suiteRank() == 1 && run->second != run->first &&
                      inRange(run->second, 4.0, 8.0),
                  "une autre suite, de rang " + std::to_string(view->suiteRank()));
            wheel(*view, *at, 0.1f, false, false, true);
            settle();
            check(view->suiteRank() == 0 && view->suiteNotes() == run->first, "la première revient, la même");
            check(written() == run->written && depth() == run->depthWritten, "rien n'est écrit");
        });

    add("Suite : Espace la fait entendre avec la rangée ; Espace l'arrête, la suite reste ; rien n'est écrit",
        [this, canvas, run, written]
        {
            auto* view = canvas();
            if (view == nullptr)
                return;
            check(handKey(juce::KeyPress{juce::KeyPress::spaceKey}) && view->listeningToSuite(),
                  "Espace : elle s'entend");
            settle();
            check(handKey(juce::KeyPress{juce::KeyPress::spaceKey}) && !view->listeningToSuite(),
                  "Espace : elle s'arrête");
            check(view->suiteShown() && !clock_.isPlaying(), "la suite reste, le transport arrêté");
            check(written() == run->written && depth() == run->depthWritten, "rien n'est écrit");
        });

    add("Suite : Tab la garde en une entrée ; la longueur du pattern refaite comme à la main ; comptée",
        [this, canvas, run, rowNotes, melody]
        {
            auto* view = canvas();
            if (view == nullptr)
                return;
            ui::FrameTicker::holdStill(false);
            check(handKey(juce::KeyPress{juce::KeyPress::tabKey}), "Tab est pris par la toile");
            check(view->suiteGreyLeaving(), "du gris à la couleur : le gris part sur les notes écrites");
            ui::FrameTicker::holdStill(true);
            settle();
            check(!view->suiteShown(), "les notes grises sont parties");
            check(depth() == run->depthWritten + 1,
                  "une entrée d'historique : " + std::to_string(depth() - run->depthWritten));
            const auto notes = rowNotes();
            check(notes.size() == 4 + run->first.size(),
                  std::to_string(notes.size()) + " notes, 4 et " + std::to_string(run->first.size()) +
                      " gardées");
            const auto kept =
                std::all_of(run->first.begin(),
                            run->first.end(),
                            [&notes](const domain::generation::GhostNote& ghost)
                            {
                                return std::any_of(notes.begin(),
                                                   notes.end(),
                                                   [&ghost](const domain::Note& note)
                                                   {
                                                       return note.pitch == ghost.pitch &&
                                                              note.startBeats == ghost.startBeats &&
                                                              note.lengthBeats == ghost.lengthBeats &&
                                                              note.velocity == ghost.velocity;
                                                   });
                            });
            check(kept, "les notes écrites sont celles montrées");
            domain::generation::MachineNotes machine;
            machine.read(bus_.journal());
            check(std::none_of(notes.begin(),
                               notes.end(),
                               [&machine](const domain::Note& note)
                               { return machine.notes().count(note.id.toString()) > 0; }),
                  "écrites comme les tiennes : l'apprentissage du style les lit");
            double end = 0.0;
            for (const auto& note : notes)
                end = std::max(end, note.startBeats + note.lengthBeats);
            const auto* pattern = state_.findPattern(run->pattern);
            check(pattern != nullptr && std::abs(pattern->lengthBeats - std::max(4.0, end)) < 1e-9,
                  "le pattern dure jusqu'à la fin de sa dernière note : " +
                      (pattern != nullptr ? std::to_string(pattern->lengthBeats) : std::string{"aucun"}));
            check(melody().kept == run->counted.kept + 1, "gardée, comptée");
        });

    add("Suite : Ctrl+Z la retire, le projet est celui de la note écrite, à l'octet",
        [this, run, written]
        {
            check(handKey(juce::KeyPress{'z', juce::ModifierKeys::ctrlModifier, 0}), "Ctrl+Z est pris");
            settle();
            check(written() == run->written && depth() == run->depthWritten, "à l'octet");
        });

    add(
        "Suite : la note retirée puis écrite de nouveau au même endroit ; la même suite revient",
        [this, run, written, writeOnThree]
        {
            check(handKey(juce::KeyPress{'z', juce::ModifierKeys::ctrlModifier, 0}), "Ctrl+Z retire la note");
            settle();
            writeOnThree();
            run->depthWritten = depth();
            run->written = written();
        },
        shown,
        6000.0);

    add("Suite : la même, et Alt + molette donne la même deuxième : une suite ne dépend que des notes",
        [this, canvas, run]
        {
            auto* view = canvas();
            if (view == nullptr)
                return;
            check(view->suiteNotes() == run->first, "la première suite est la même");
            const auto at = noteInSight(*view, run->block, run->track, 5.0, 69);
            if (!at.has_value())
                return check(false, "la suite est à l'écran");
            wheel(*view, *at, -0.1f, false, false, true);
            settle();
            check(view->suiteNotes() == run->second, "la deuxième aussi");
        });

    add(
        "Suite : un clic qui écrit ailleurs l'efface sans l'écrire, et attend une nouvelle pause",
        [this, canvas, run, rowNotes, melody, clickAt]
        {
            const auto refused = melody().refused;
            static_cast<void>(clickAt(1.6, 71));
            run->handAt = nowMs();
            auto* view = canvas();
            check(view != nullptr && !view->suiteShown(), "la suite est effacée");
            check(rowNotes().size() == 5, "seule la note du clic est écrite");
            check(view != nullptr && view->suiteWaiting(), "une nouvelle pause attend");
            check(melody().refused == refused + 1, "refusée, comptée");
        },
        shown,
        6000.0);

    add("Suite : Échap l'efface ; rien n'est écrit ; le piano-roll reste déplié ; comptée",
        [this, canvas, written, melody]
        {
            auto* view = canvas();
            if (view == nullptr)
                return;
            const auto before = written();
            const auto history = depth();
            const auto refused = melody().refused;
            check(handKey(juce::KeyPress{juce::KeyPress::escapeKey}), "Échap est pris");
            settle();
            check(!view->suiteShown(), "la suite est effacée");
            check(written() == before && depth() == history, "rien n'est écrit");
            check(view->rollOpen(), "le piano-roll reste déplié (un second Échap le replie)");
            check(melody().refused == refused + 1, "refusée, comptée");
        });

    // A note written by a press the hand holds: no pause while it holds, nor while it drags the note.
    const auto held = std::make_shared<juce::Point<int>>();
    add(
        "Suite : une note écrite par un appui que la main tient deux secondes",
        [this, canvas, run, held, rowNotes]
        {
            auto* view = canvas();
            const auto at = view != nullptr ? noteInSight(*view, run->block, run->track, 0.6, 73)
                                            : std::optional<juce::Point<int>>{};
            if (!at.has_value())
                return check(false, "le temps 0.6 de Lead est à l'écran");
            *held = *at;
            handMove(*view, *at, juce::ModifierKeys{juce::ModifierKeys::leftButtonModifier});
            settle();
            run->handAt = nowMs();
            check(rowNotes().size() == 6, "l'appui écrit la note");
        },
        waited(2000.0));

    add(
        "Suite : rien pendant l'appui ; la note glissée d'un pas, la main lâchée, la pause commence",
        [this, canvas, run, held]
        {
            auto* view = canvas();
            if (view == nullptr || *held == juce::Point<int>{})
                return check(false, "la main tient une note");
            check(!view->suiteShown(), "aucune suite pendant que la main tient");
            const auto to = held->translated(static_cast<int>(std::lround(view->beatWidth() / 4.0)), 0);
            handMove(*view, to, juce::ModifierKeys{juce::ModifierKeys::leftButtonModifier});
            check(!view->suiteShown(), "ni pendant qu'elle glisse");
            handMove(*view, to);
            settle();
            run->handAt = nowMs();
            check(view->suiteWaiting(), "la main lâchée, la pause attend");
        },
        shown,
        6000.0);

    // The generation window opened on it: Tab and Escape are the window's, the suite leaves.
    add("Suite : montrée 1,5 s après la main lâchée, pas après l'appui ; Ctrl+G ouvre la génération et "
        "l'efface, refusée ; Échap ferme la fenêtre",
        [this, canvas, run, written, melody]
        {
            auto* view = canvas();
            if (view == nullptr)
                return;
            const auto ms = view->suiteWaitedMs();
            check(ms >= pauseAtLeast,
                  "la pause, de la main lâchée : " + std::to_string(std::lround(ms)) + " ms");
            const auto before = written();
            const auto refused = melody().refused;
            check(handKey(juce::KeyPress{'g', juce::ModifierKeys::ctrlModifier, 0}) &&
                      view->generationBar().isVisible(),
                  "Ctrl+G ouvre la fenêtre de génération");
            settle();
            check(!view->suiteShown(), "la suite est effacée");
            check(melody().refused == refused + 1, "refusée, comptée");
            static_cast<void>(handKey(juce::KeyPress{juce::KeyPress::escapeKey}));
            settle();
            check(!view->generationBar().isVisible(), "Échap ferme la fenêtre");
            check(written() == before, "rien n'est écrit");
        });

    // A take started during the pause, as ● does: the pause ends on nothing.
    add(
        "Suite : une note écrite, puis ● ; la pause passe pendant la prise",
        [this, run, clickAt, rowNotes]
        {
            if (live_ == nullptr)
                return check(false, "le jeu est branché");
            static_cast<void>(clickAt(3.6, 72));
            run->handAt = nowMs();
            check(rowNotes().size() == 7, std::to_string(rowNotes().size()) + " notes : la note est écrite");
            run->depthWritten = depth();
            live_->toggleRecording();
            check(live_->recording() != ui::LiveHost::Recording::idle, "la prise est en cours");
        },
        waited(2500.0));

    add(
        "Suite : aucune suite pendant la prise, et pourquoi ; ● l'arrête sans rien écrire",
        [this, canvas]
        {
            auto* view = canvas();
            if (view == nullptr || live_ == nullptr)
                return;
            check(!view->suiteShown() && !view->suiteWaiting(), "aucune suite");
            check(view->suiteRefusal() == "une prise est en cours", "« " + view->suiteRefusal() + " »");
            check(view->suiteSaid() == juce::String::fromUTF8(u8"Pas pendant une prise"),
                  "le roll le dit, là où elle viendrait : « " + view->suiteSaid().toStdString() + " »");
            live_->toggleRecording();
        },
        [this] { return live_ == nullptr || live_->recording() == ui::LiveHost::Recording::idle; },
        8000.0);

    add("Suite : la prise n'a rien écrit ; le transport arrêté",
        [this, run]
        {
            note(live_ != nullptr ? live_->recordingSaid() : std::string{});
            if (clock_.isPlaying())
                static_cast<void>(bus_.execute(std::make_unique<domain::TransportStop>()));
            check(depth() == run->depthWritten, "rien d'écrit par la prise");
        });

    // D2: the loop going, the suite comes and is heard in place; one the loop never reaches says
    // so.
    add(
        "Suite pendant la lecture : la boucle sur deux mesures, Lecture ; une note écrite, la pause passe",
        [this, run, clickAt]
        {
            check(bus_.execute(
                          std::make_unique<domain::TransportSetLoop>(true, 0.0, 2.0 * state_.beatsPerBar()))
                      .ok(),
                  "la boucle sur deux mesures");
            check(bus_.execute(std::make_unique<domain::TransportPlay>()).ok(), "Lecture");
            // The card's blocks counted from here: the suite rewrites the clips while they play.
            if (audio_ != nullptr)
                audio_->resetTiming();
            run->depthWritten = depth();
            static_cast<void>(clickAt(2.6, 79)); // an empty place: 3.1 on 74 is a note of writeOnThree
            run->handAt = nowMs();
            check(depth() == run->depthWritten + 1, "la note est écrite");
        },
        waited(2500.0));
    add(
        "Suite pendant la lecture : dans la boucle, montrée et entendue, la boucle et la lecture laissées",
        [this, canvas]
        {
            auto* view = canvas();
            if (view == nullptr)
                return;
            check(view->suiteShown(), "la suite est montrée pendant la lecture");
            check(view->listeningToSuite(), "elle s'entend, sans qu'on le demande");
            check(clock_.isPlaying(), "la lecture continue");
            const auto& transport = state_.transport();
            check(transport.looping && transport.loopStartBeats == 0.0 &&
                      transport.loopEndBeats == 2.0 * state_.beatsPerBar(),
                  "la boucle est la sienne");
            check(view->suiteSaid().isEmpty(), "rien à dire : « " + view->suiteSaid().toStdString() + " »");
        },
        waited(4000.0)); // two turns of the loop with the suite in them
    add(
        "Suite pendant la lecture : la carte sans une coupure pendant que la suite s'entend ; Échap ; la "
        "boucle sur "
        "la première mesure ; une autre note, la pause passe",
        [this, canvas, run, clickAt]
        {
            auto* view = canvas();
            if (view == nullptr)
                return;
            if (audio_ != nullptr)
            {
                const auto timing = audio_->timing();
                check(timing.blocks > 0, "la carte joue");
                check(timing.late == 0,
                      std::to_string(timing.late) + " décrochages sur " + std::to_string(timing.blocks) +
                          " blocs, le pire " +
                          std::to_string(static_cast<int>(timing.worstSeconds * 1000.0)) + " ms entre deux");
            }
            check(handKey(juce::KeyPress{juce::KeyPress::escapeKey}) && !view->suiteShown(),
                  "Échap l'efface");
            check(bus_.execute(std::make_unique<domain::TransportSetLoop>(true, 0.0, state_.beatsPerBar()))
                      .ok(),
                  "la boucle sur la première mesure");
            static_cast<void>(clickAt(3.6, 76));
            run->handAt = nowMs();
        },
        waited(2500.0));
    add("Suite pendant la lecture : hors de la boucle, le roll le dit",
        [this, canvas]
        {
            auto* view = canvas();
            if (view == nullptr)
                return;
            check(view->suiteShown() && view->listeningToSuite(),
                  "montrée, et mise dans ce que joue le moteur");
            check(view->suiteSaid().startsWith("Hors de la boucle"),
                  "le roll dit pourquoi elle ne s'entend pas : « " + view->suiteSaid().toStdString() + " »");
        });
    add("Suite pendant la lecture : Espace arrête la lecture, la suite reste ; Échap l'efface ; la note "
        "retirée",
        [this, canvas, run]
        {
            auto* view = canvas();
            if (view == nullptr)
                return;
            check(handKey(juce::KeyPress{juce::KeyPress::spaceKey}), "Espace est pris");
            settle();
            check(!clock_.isPlaying() && !state_.transport().playing, "la lecture s'arrête");
            check(view->suiteShown() && !view->listeningToSuite(), "la suite reste, plus entendue");
            check(handKey(juce::KeyPress{juce::KeyPress::escapeKey}) && !view->suiteShown(),
                  "Échap l'efface");
            static_cast<void>(
                bus_.execute(std::make_unique<domain::TransportSetLoop>(false, 0.0, state_.beatsPerBar())));
            while (depth() > run->depthWritten && bus_.undo().ok())
                settle();
            check(depth() == run->depthWritten, "la note retirée");
        });

    add(
        "Suite : Alt+S la coupe, la machine le garde ; une note écrite, sa pause passe sans suite",
        [this, canvas, run, clickAt]
        {
            auto* view = canvas();
            if (view == nullptr || suite_ == nullptr)
                return;
            view->grabKeyboardFocus();
            check(handKey(juce::KeyPress{'s', juce::ModifierKeys::altModifier, 0}) && !suite_->on(),
                  "Alt+S coupe la suite");
            check(suiteSetting_ && suiteSetting_("suite.on") == "0", "la machine garde « coupée »");
            static_cast<void>(clickAt(1.1, 77));
            run->handAt = nowMs();
            check(!view->suiteWaiting(), "aucune pause n'attend");
        },
        waited(2000.0));

    add("Suite : rien n'est montré ; un clic sur « Suite coupée · Alt+S » la rallume, la machine le garde ; "
        "Alt+S la recoupe",
        [this, canvas]
        {
            auto* view = canvas();
            if (view == nullptr || suite_ == nullptr)
                return;
            check(!view->suiteShown(), "aucune suite, coupée");
            const auto line = view->suiteSwitchBounds();
            check(line.has_value(), "la ligne de l'interrupteur est à l'écran");
            if (line.has_value())
                handClick(*view, line->getCentre());
            settle();
            check(suite_->on(), "le clic la rallume");
            check(suiteSetting_ && suiteSetting_("suite.on") == "1", "la machine garde « allumée »");
            check(handKey(juce::KeyPress{'s', juce::ModifierKeys::altModifier, 0}) && !suite_->on(),
                  "Alt+S la recoupe");
        });

    // The two suites of playback count with the others, each refused by Échap.
    add("Suite : le compte relu sur le disque, par source et rôle : 6 montrées, 1 gardée, 5 refusées",
        [this, run, melody]
        {
            const auto onDisk =
                suiteSetting_ ? ui::suite::read(suiteSetting_("suite.counts")) : ui::suite::Counts{};
            note("sur le disque : « " + (suiteSetting_ ? suiteSetting_("suite.counts") : std::string{}) +
                 " »");
            check(suite_ != nullptr && onDisk == suite_->counts(),
                  "le disque dit ce que la machine a compté");
            const auto found = onDisk.find("markov.melody");
            const auto now = found != onDisk.end() ? found->second : ui::suite::Count{};
            check(now.shown == run->counted.shown + 6 && now.kept == run->counted.kept + 1 &&
                      now.refused == run->counted.refused + 5,
                  "markov.melody : +" + std::to_string(now.shown - run->counted.shown) + " montrées, +" +
                      std::to_string(now.kept - run->counted.kept) + " gardée, +" +
                      std::to_string(now.refused - run->counted.refused) + " refusées");
            check(melody() == now, "et ce que la mémoire tient");
        });

    // The suite from a process of notes: the fake
    // service, which writes the unit again; then a slow one killed in the middle of a request, then
    // relaunched and slower than the deadline. Each time the Markov chain answers at once, and the
    // message thread never stops.
    auto service = std::make_shared<ServiceRun>();
    const auto served = [service](const std::string& model, double delay)
    {
        service->service = std::make_unique<NotesService>(CopilotBridge::servicesFolder(), model, delay);
        service->service->start();
    };
    const auto loaded = [service]
    { return service->service == nullptr || service->service->stage() != NotesService::Stage::starting; };
    const auto asking = [service] { return service->service != nullptr && service->service->waiting() > 0; };
    const auto markov = [this] { return countOf(suite_, "markov.melody"); };
    const auto fake = [this] { return countOf(suite_, "fake.melody"); };

    add(
        "Service de notes : la rangée ramenée dans sa première mesure ; « daw-services notes --model fake » "
        "lancé ; la suite le demande ; rallumée",
        [this, run, service, served, rowNotes]
        {
            if (suite_ == nullptr)
                return check(false, "la suite");
            // The note of the take step ends past the bar line: its suite would start a bar later.
            const auto crosses = [&rowNotes]
            {
                const auto notes = rowNotes();
                return std::any_of(notes.begin(),
                                   notes.end(),
                                   [](const domain::Note& note)
                                   { return note.startBeats + note.lengthBeats > 4.0 + 1e-9; });
            };
            while (crosses() && depth() > run->depth && bus_.undo().ok())
                settle();
            check(!crosses(), "les notes de la rangée finissent dans la première mesure");
            service->before = suite_->makeSource;
            served("fake", 0.0);
            suite_->makeSource = [service](std::shared_ptr<const domain::generation::StyleModel> model)
                -> std::unique_ptr<domain::generation::NoteSource>
            {
                auto made = std::make_unique<ServiceSource>(*service->service, std::move(model));
                service->source = made.get();
                return made;
            };
            suite_->setOn(true);
            check(suite_->on(), "la suite est rallumée");
        },
        loaded,
        30000.0);

    add(
        "Service de notes : chargé ; une note écrite à la main",
        [this, run, service, clickAt, rowNotes, written, fake]
        {
            check(service->service->stage() == NotesService::Stage::ready,
                  "le service est prêt (« " + service->service->why() + " »)");
            service->counted = fake();
            const auto before = rowNotes().size();
            static_cast<void>(clickAt(2.6, 77));
            run->handAt = nowMs();
            check(rowNotes().size() == before + 1, "la note est écrite");
            service->written = written();
            service->depth = depth();
        },
        shown,
        6000.0);

    add("Service de notes : la suite grise est celle du factice, l'unité écrite reprise dans la mesure qui "
        "suit ; comptée « fake.melody » ; rien n'est écrit",
        [this, canvas, service, rowNotes, written, fake]
        {
            auto* view = canvas();
            if (view == nullptr)
                return;
            const auto range = view->suiteRange();
            check(range.has_value() && range->fromBeats == 4.0 && range->toBeats == 8.0 &&
                      range->unitBars == 1,
                  "la plage : la deuxième mesure, l'unité d'une mesure");
            // The fake service's answer (services/src/daw_services/notes/__init__.py): the unit's
            // notes, a unit later.
            Ghosts expected;
            for (const auto& note : rowNotes())
                if (note.startBeats < 4.0)
                    expected.push_back(domain::generation::GhostNote{
                        note.pitch, note.velocity, note.startBeats + 4.0, note.lengthBeats});
            service->shown = view->suiteNotes();
            check(sorted(service->shown) == sorted(expected),
                  std::to_string(service->shown.size()) + " notes grises : les " +
                      std::to_string(expected.size()) + " de la première mesure, une mesure plus loin");
            check(view->suiteSource() == "fake", "répondue par « " + view->suiteSource() + " »");
            check(fake().shown == service->counted.shown + 1, "montrée, comptée");
            check(written() == service->written && depth() == service->depth, "rien n'est écrit");
        });

    add(
        "Service de notes : Alt + molette en demande une autre au service",
        [this, canvas, run]
        {
            auto* view = canvas();
            const auto at = view != nullptr ? noteInSight(*view, run->block, run->track, 5.0, 69)
                                            : std::optional<juce::Point<int>>{};
            if (!at.has_value())
                return check(false, "la suite est à l'écran");
            wheel(*view, *at, -0.1f, false, false, true);
        },
        [canvas] { return canvas() != nullptr && canvas()->suiteRank() == 1; },
        6000.0);

    add("Service de notes : la deuxième, du service, autre et dans la mesure ; la première revient, la même",
        [this, canvas, run, service]
        {
            auto* view = canvas();
            if (view == nullptr)
                return;
            const auto second = view->suiteNotes();
            check(view->suiteRank() == 1 && second != service->shown && inRange(second, 4.0, 8.0) &&
                      view->suiteSource() == "fake",
                  "rang " + std::to_string(view->suiteRank()) + ", " + std::to_string(second.size()) +
                      " notes, de « " + view->suiteSource() + " »");
            const auto at = noteInSight(*view, run->block, run->track, 5.0, 69);
            if (at.has_value())
                wheel(*view, *at, 0.1f, false, false, true);
            settle();
            check(view->suiteRank() == 0 && view->suiteNotes() == service->shown, "la première revient");
        });

    add("Service de notes : Tab la garde en une entrée, comptée ; Ctrl+Z la retire, à l'octet",
        [this, canvas, service, rowNotes, written, fake]
        {
            auto* view = canvas();
            if (view == nullptr)
                return;
            const auto before = rowNotes().size();
            check(handKey(juce::KeyPress{juce::KeyPress::tabKey}), "Tab est pris par la toile");
            settle();
            check(!view->suiteShown() && depth() == service->depth + 1 &&
                      rowNotes().size() == before + service->shown.size(),
                  "une entrée, " + std::to_string(rowNotes().size() - before) + " notes gardées");
            check(fake().kept == service->counted.kept + 1, "gardée, comptée");
            check(handKey(juce::KeyPress{'z', juce::ModifierKeys::ctrlModifier, 0}), "Ctrl+Z est pris");
            settle();
            check(written() == service->written && depth() == service->depth, "à l'octet");
        });

    add(
        "Service de notes : le factice lent (9 s par suite) lancé à sa place",
        [service, served]
        {
            service->service.reset();
            served("fake-lent", 9.0);
        },
        loaded,
        30000.0);

    add(
        "Service de notes : prêt ; une note écrite ; à 1,5 s, la suite demandée au service, qui n'a pas "
        "répondu",
        [this, run, service, clickAt]
        {
            check(service->service->stage() == NotesService::Stage::ready, "le service lent est prêt");
            static_cast<void>(clickAt(0.1, 75));
            run->handAt = nowMs();
        },
        asking,
        6000.0);

    // The pulse stops when the suite is shown: what follows is the verification taking its own
    // snapshot, 1920 by 1080 at 100 %, not the canvas waiting.
    const auto shownStill = [shown, service]
    {
        const auto done = shown();
        if (done)
            service->pulse.stopTimer();
        return done;
    };

    add(
        "Service de notes : le processus tué en pleine demande",
        [this, canvas, service, markov]
        {
            check(canvas() != nullptr && !canvas()->suiteShown(), "rien n'est montré");
            service->counted = markov();
            service->pulse.restart();
            service->since = nowMs();
            service->service->killForTest();
        },
        shownStill,
        5000.0);

    add("Service de notes : la suite vient du Markov aussitôt, comptée « markov.melody » ; la toile n'a pas "
        "attendu ; Échap l'efface",
        [this, canvas, service, markov]
        {
            service->pulse.stopTimer();
            auto* view = canvas();
            if (view == nullptr)
                return;
            const auto after = nowMs() - service->since;
            check(after < 1000.0,
                  "montrée " + std::to_string(std::lround(after)) + " ms après la mort du service");
            check(view->suiteSource() == "markov" && inRange(view->suiteNotes(), 4.0, 8.0),
                  "répondue par « " + view->suiteSource() + " »");
            check(markov().shown == service->counted.shown + 1, "comptée « markov.melody »");
            check(service->pulse.longest < 250.0,
                  "le fil des messages n'a jamais arrêté plus de " +
                      std::to_string(std::lround(service->pulse.longest)) + " ms");
            check(service->service->stage() == NotesService::Stage::stopped, "le service est arrêté");
            static_cast<void>(handKey(juce::KeyPress{juce::KeyPress::escapeKey}));
            settle();
            check(!view->suiteShown(), "effacée");
        });

    add(
        "Service de notes : une note écrite ; la suite le relance",
        [run, clickAt]
        {
            static_cast<void>(clickAt(1.1, 75));
            run->handAt = nowMs();
        },
        shown,
        6000.0);

    add(
        "Service de notes : tant qu'il charge, la suite vient du Markov ; Échap l'efface",
        [this, canvas, service]
        {
            auto* view = canvas();
            if (view == nullptr)
                return;
            check(view->suiteSource() == "markov", "répondue par « " + view->suiteSource() + " »");
            check(service->service->stage() == NotesService::Stage::starting ||
                      service->service->stage() == NotesService::Stage::ready,
                  "le service est relancé");
            static_cast<void>(handKey(juce::KeyPress{juce::KeyPress::escapeKey}));
            settle();
        },
        loaded,
        30000.0);

    add(
        "Service de notes : relancé, prêt ; une note écrite ; la suite demandée au service lent",
        [this, run, service, clickAt]
        {
            check(service->service->stage() == NotesService::Stage::ready, "le service est prêt");
            static_cast<void>(clickAt(3.1, 75));
            run->handAt = nowMs();
        },
        asking,
        6000.0);

    add(
        "Service de notes : l'échéance attendue",
        [service, markov]
        {
            service->counted = markov();
            service->since = nowMs();
            service->pulse.restart();
        },
        shownStill,
        8000.0);

    add("Service de notes : à 4 s, la suite vient du Markov ; la toile n'a pas attendu",
        [this, canvas, service, markov, fake]
        {
            service->pulse.stopTimer();
            auto* view = canvas();
            if (view == nullptr)
                return;
            // From the request to the Markov chain's answer: the step began after the request,
            // and a timer fired early by up to 80 ms made 3 896 ms of a step that wanted 3 900 (step 297);
            // read when the step ran, it also counted how long the list took to see the suite.
            const auto fellBack = service->source != nullptr ? service->source->lastFallbackMs() : 0.0;
            const auto after = fellBack - service->service->lastAskedMs();
            check(after >= ServiceSource::deadlineMs && after < ServiceSource::deadlineMs + 600.0,
                  "montrée " + std::to_string(std::lround(after)) + " ms après la demande");
            check(view->suiteSource() == "markov", "répondue par « " + view->suiteSource() + " »");
            check(markov().shown == service->counted.shown + 1, "comptée « markov.melody »");
            check(service->pulse.longest < 250.0,
                  "le fil des messages n'a jamais arrêté plus de " +
                      std::to_string(std::lround(service->pulse.longest)) + " ms");
            service->shown = view->suiteNotes();
            service->counted = fake();
        });

    // A service still on the suite past its deadline is not asked again; the next suite
    // would wait behind it, and come from the Markov chain 4 s later anyway.
    add(
        "Service de notes : encore occupé, une autre note : la suite vient du Markov aussitôt",
        [this, run, service, clickAt, markov]
        {
            check(service->service->waiting() == 1, "le service est encore sur la suite d'avant");
            static_cast<void>(handKey(juce::KeyPress{juce::KeyPress::escapeKey}));
            settle();
            service->counted = markov();
            service->since = service->service->lastAskedMs();
            static_cast<void>(clickAt(2.6, 72));
            run->handAt = nowMs();
        },
        shown,
        6000.0);
    add(
        "Service de notes : sans attendre l'échéance ; le service n'a reçu qu'une demande",
        [this, canvas, run, service, markov, fake]
        {
            auto* view = canvas();
            if (view == nullptr)
                return;
            const auto after = nowMs() - run->handAt;
            check(after < ui::CanvasPanel::suitePauseMs + 1000.0,
                  "montrée " + std::to_string(std::lround(after)) + " ms après la main");
            check(view->suiteSource() == "markov", "répondue par « " + view->suiteSource() + " »");
            check(markov().shown == service->counted.shown + 1, "comptée « markov.melody »");
            check(service->service->waiting() == 1 && service->service->lastAskedMs() == service->since,
                  "aucune demande de plus au service");
            service->shown = view->suiteNotes();
            service->counted = fake(); // what the late answer must not move
        },
        [service] { return service->service == nullptr || service->service->waiting() == 0; },
        10000.0);

    add("Service de notes : la réponse du service, venue après, ignorée ; Échap efface la suite ; le service "
        "arrêté, la suite recoupée",
        [this, canvas, service, fake]
        {
            auto* view = canvas();
            if (view == nullptr || suite_ == nullptr)
                return;
            check(service->service->waiting() == 0, "le service a répondu, après l'échéance");
            check(view->suiteShown() && view->suiteRank() == 0 && view->suiteNotes() == service->shown &&
                      view->suiteSource() == "markov",
                  "la suite montrée est la même, du Markov");
            check(fake() == service->counted, "rien de compté pour le service");
            static_cast<void>(handKey(juce::KeyPress{juce::KeyPress::escapeKey}));
            settle();
            suite_->makeSource = service->before;
            service->service.reset();
            suite_->setOn(false);
            check(!view->suiteShown() && !suite_->on(), "effacée, la suite coupée");
        });

    add("Suite : le piano-roll replié, le projet rendu à l'octet",
        [this, canvas, run, written]
        {
            auto* view = canvas();
            if (view != nullptr && view->rollOpen())
                static_cast<void>(handKey(juce::KeyPress{juce::KeyPress::escapeKey}));
            while (depth() > run->depth && bus_.undo().ok())
                settle();
            check(written() == run->before, "le projet est rendu à l'octet");
            check(suite_ != nullptr && !suite_->on(),
                  "la suite reste coupée pour la suite de la vérification");
            if (view != nullptr)
                view->showWholeSong();
        });
}

} // namespace daw::app
