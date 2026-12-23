// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "GuideView.h"
#include "LivePlay.h"
#include "MixSession.h"
#include "NextCardView.h"
#include "Verification.h"
#include "daw/domain/commands/TransportCommands.h"
#include "daw/ui/model/FirstMelody.h"
#include "daw/ui/model/History.h"
#include "daw/ui/model/SuiteHost.h"
#include "daw/ui/panels/CanvasPanel.h"

#include <algorithm>
#include <cmath>
#include <memory>
#include <string>
#include <utility>
#include <vector>

// The chapter after « Ton premier beat », in
// --verify-proof, right after the beat the hand has just laid and before the Ctrl+Z that gives the project
// back to the byte (VerificationFrontDoor.cpp). The hand presses the cards' buttons, clicks where the ring
// is, writes the notes in the roll; no note is Proof's but the suite the hand keeps with Tab.

namespace daw::app
{
namespace
{

constexpr double heardDb = -60.0;

struct MelodyRun
{
    std::size_t depth{0};
    std::size_t keys{0}; // what the screen's keyboard had played before the note
    domain::TrackId piano;
    juce::Point<int> point; // where the hand holds the first note
    double since{0.0};
    double width{0.0}; // a beat's, before the hand zooms
    double held{0.0};  // where the hand leaves the view
};

} // namespace

void Verification::addMelodySteps()
{
    const auto run = std::make_shared<MelodyRun>();
    const auto canvas = [this] { return dynamic_cast<ui::CanvasPanel*>(panel("canvas")); };
    const auto card = [this]() -> NextCardView*
    {
        for (auto* child : shell_.getChildren())
            if (auto* found = dynamic_cast<NextCardView*>(child); found != nullptr)
                return found;
        return nullptr;
    };
    const auto offers = [card](ui::guide::Offer offer)
    {
        auto* shown = card();
        return shown != nullptr && shown->isShowing() &&
               shown->card().choices == ui::firstMelody::card(offer).choices;
    };
    const auto press = [this, card](std::size_t rank)
    {
        auto* shown = card();
        if (shown == nullptr || !shown->isShowing())
            return check(false, "la carte de la suite est à l'écran");
        auto& button = shown->button(rank);
        const auto words = button.getButtonText().toStdString();
        auto* hit = underHand(button, button.getLocalBounds().getCentre());
        check(hit == &button, "la main sur « " + words + " » le touche");
        handClick(button, button.getLocalBounds().getCentre());
        settle();
        check(!shown->isShowing(), "« " + words + " » pressé, la carte part");
    };
    const auto at = [this](std::size_t step)
    { return guide_ != nullptr && guide_->running() && guide_->stepIndex() == step; };
    const auto melody = [this]() -> const domain::Pattern*
    {
        for (const auto& pattern : state_.patterns())
            if (pattern.name == "Mélodie")
                return &pattern;
        return nullptr;
    };
    const auto notes = [melody]
    {
        const auto* pattern = melody();
        return pattern != nullptr && pattern->clips.size() == 1 ? pattern->clips.front().notes
                                                                : std::vector<domain::Note>{};
    };
    // Where the hand clicks for this pitch at this beat of the line's first block.
    const auto spot = [this, canvas, melody](double beat, int pitch) -> std::optional<juce::Point<int>>
    {
        auto* view = canvas();
        const auto* pattern = melody();
        if (view == nullptr || pattern == nullptr || state_.placementsOf(pattern->id).empty())
            return std::nullopt;
        return noteInSight(
            *view, state_.placementsOf(pattern->id).front()->id, pattern->clips.front().trackId, beat, pitch);
    };
    // Whether this beat of the line's first block, or of what would come after it, is on screen.
    const auto inView = [this, canvas, melody](double beat)
    {
        auto* view = canvas();
        const auto* pattern = melody();
        if (view == nullptr || pattern == nullptr || state_.placementsOf(pattern->id).empty())
            return false;
        const auto* block = state_.placementsOf(pattern->id).front();
        const auto x = [&](double at)
        { return view->notePointIn(block->id, pattern->clips.front().trackId, at, 69); };
        const auto first = x(0.1);
        const auto later = x(2.1);
        if (!first.has_value() || !later.has_value())
            return false;
        const auto at = first->getX() + (beat - 0.1) * (later->getX() - first->getX()) / 2.0;
        const auto area = view->timelineArea();
        return at >= area.getX() - 1 && at <= area.getRight() + 1;
    };
    const auto write = [this, canvas, spot](double beat, int pitch)
    {
        const auto point = spot(beat, pitch);
        if (!point.has_value())
            return check(false, "la rangée " + std::to_string(pitch) + " sous la main");
        handClick(*canvas(), *point);
        settle();
    };
    const auto space = [this]
    {
        view_.grabKeyboardFocus();
        handKey(juce::KeyPress{juce::KeyPress::spaceKey});
    };

    // What a card's button does is done once its click is over: each step waits for it, the next reads it.
    add(
        "le beat fini, une carte reste : « Ajouter ma mélodie » et « Plus tard », qui ne fait que le dire",
        [this, run, press, offers, space]
        {
            check(offers(ui::guide::Offer::melody), "la carte de la mélodie est là, le guide parti");
            check(!titleBar_.status().contains("SONG pour"), "SONG cliqué, la ligne du transport se tait");
            snapshot("melodie-carte");
            run->depth = depth();
            if (state_.transport().playing)
                space();
            press(1);
        },
        [this]
        {
            const auto lines = copilot_.transcript();
            return !lines.empty() && lines.back().text.rfind("La mélodie attend", 0) == 0;
        },
        4000.0);

    add(
        "« reprends » la ramène",
        [this] { copilot_.ask("reprends"); },
        [offers] { return offers(ui::guide::Offer::melody); },
        4000.0);

    add(
        "« Ajouter ma mélodie », pressé sur la carte revenue : le guide part",
        [run, press, this]
        {
            check(depth() == run->depth, "« Plus tard » n'a rien écrit");
            // Off in every verification (Verification::start): the chapter has its step only with it on.
            if (suite_ != nullptr)
                suite_->load(true, suite_->counts());
            press(0);
        },
        [this, at] { return at(0) && guide_->cardTitle().rfind("Ouvre ta mélodie", 0) == 0; },
        4000.0);

    add(
        "une ligne vide pour le piano, en une entrée, aucune note ; la main clique son nom, où l'anneau est",
        [run, this, canvas, melody, notes]
        {
            check(depth() == run->depth + 1, "en une entrée");
            const auto& entries = history_.entries();
            const auto* last = history_.cursor() > 0 ? &entries[history_.cursor() - 1] : nullptr;
            check(last != nullptr && last->actor == domain::Actor::generator,
                  "au nom de Proof, pas de la personne");
            const auto* pattern = melody();
            check(pattern != nullptr && state_.placementsOf(pattern->id).size() == 2,
                  "la ligne « Mélodie », posée deux fois");
            check(notes().empty(), "aucune note : c'est la personne qui écrit");
            check(state_.transport().mode == domain::PlayMode::song, "en SONG, comme la personne l'a laissé");
            auto* view = canvas();
            if (view == nullptr || guide_ == nullptr)
                return check(false, "la toile et le guide");
            handClick(*view, view->getLocalPoint(guide_, guide_->ringArea().getCentre()));
        },
        [at] { return at(1); },
        4000.0);

    add(
        "la première note, d'un clic sur le la, une rangée claire : le clic tenu, le morceau arrêté, le "
        "piano "
        "s'entend",
        [this, run, canvas, spot, melody]
        {
            auto* view = canvas();
            const auto point = spot(0.1, 69);
            if (view == nullptr || live_ == nullptr || !point.has_value() || melody() == nullptr)
                return check(false, "la toile, le jeu, la rangée du la");
            check(view->rollOpen(), "le roll déplié");
            const auto scale = view->effectiveScale();
            check(scale.has_value() && scale->tonic == 9, "la gamme de la mineur éclairée");
            check(guide_->ringArea().contains(guide_->getLocalPoint(view, *point)),
                  "le la, au début du bloc, est dans l'anneau");
            snapshot("melodie-premiere-note");
            run->piano = melody()->clips.front().trackId;
            run->keys = live_->keysPlayed().size();
            run->point = *point;
            run->depth = depth();
            handMove(*view, run->point);
            handMove(*view, run->point, juce::ModifierKeys{juce::ModifierKeys::leftButtonModifier});
        },
        [this, run] { return !clock_.isPlaying() && levelOf(run->piano.toString()).peakDb > heardDb; },
        4000.0);

    add(
        "le clic lâché : la note s'arrête ; une note, un la, une seule entrée d'historique",
        [this, run, canvas, notes]
        {
            if (canvas() == nullptr || live_ == nullptr)
                return check(false, "la toile, le jeu");
            handMove(*canvas(), run->point);
            settle();
            const auto& played = live_->keysPlayed();
            check(played.size() == run->keys + 2 && played.back() == std::pair{69, false},
                  "jouée, puis arrêtée");
            check(notes().size() == 1 && notes().front().pitch == 69, "une note, un la");
            check(depth() == run->depth + 1, "le son n'écrit rien : une entrée, la note");
            run->since = juce::Time::getMillisecondCounterHiRes();
        },
        // Two seconds without a gesture: the suite in grey would be there, kept for its step.
        [run, at] { return at(2) && juce::Time::getMillisecondCounterHiRes() - run->since > 2200.0; },
        6000.0);

    add(
        "deux secondes après, aucune suite en gris ; trois notes de plus : l'étape est faite",
        [this, canvas, write, notes]
        {
            check(canvas() != nullptr && !canvas()->suiteShown(), "la suite attend son étape");
            write(1.1, 72);
            check(guide_->cardTitle().rfind("Trois notes", 0) == 0,
                  "la carte ne dit pas « Pas encore » : « " + guide_->cardTitle() + " »");
            write(2.1, 76);
            write(3.1, 74);
            check(notes().size() == 4, "quatre notes : " + std::to_string(notes().size()));
        },
        // SONG is on already: its step is passed.
        [at] { return at(4); },
        4000.0);

    add(
        "Espace : le morceau joue, la mélodie sur la batterie",
        [space] { space(); },
        // The head past the notes' bar: the page would have turned.
        [this, at]
        { return at(5) && clock_.isPlaying() && clock_.positionBeats() > state_.beatsPerBar() + 1.0; },
        8000.0);

    add(
        "la tête partie plus loin, les notes sont toujours à l'écran ; la main en glisse une d'un ton",
        [this, canvas, inView, spot, notes]
        {
            check(inView(0.0) && inView(3.5), "la page n'a pas tourné avec la tête");
            // Its middle: a sixteenth's right end is the grip that lengthens it.
            const auto to = spot(3.0, 76);
            const auto from = spot(3.0, 74);
            if (!from.has_value() || !to.has_value())
                return check(false, "la note et la rangée au-dessus sous la main");
            handDrag(*canvas(), *from, *to);
            settle();
            const auto written = notes();
            check(std::any_of(written.begin(),
                              written.end(),
                              [](const domain::Note& note)
                              { return note.startBeats >= 2.9 && note.pitch == 76; }) &&
                      written.size() == 4,
                  "la dernière note montée");
        },
        [at] { return at(6); },
        4000.0);

    add(
        "encore une note, puis rien : la suite vient en gris",
        [write] { write(3.6, 72); },
        [canvas] { return canvas() != nullptr && canvas()->suiteShown(); },
        8000.0);

    add(
        "Tab la garde : des notes dans la deuxième mesure ; le morceau joue encore, le chapitre est fini",
        [this, canvas, inView, notes]
        {
            snapshot("melodie-suite");
            check(inView(0.0) && inView(2.0 * state_.beatsPerBar() - 0.5),
                  "la suite, dans la deuxième mesure, est à l'écran");
            static_cast<void>(handKey(juce::KeyPress{juce::KeyPress::tabKey}));
            settle();
            check(canvas() != nullptr && !canvas()->suiteShown(), "la suite n'est plus en gris");
            const auto written = notes();
            check(std::any_of(written.begin(),
                              written.end(),
                              [this](const domain::Note& note)
                              { return note.startBeats >= state_.beatsPerBar(); }),
                  "des notes dans la deuxième mesure : " + std::to_string(written.size()) + " en tout");
        },
        [offers] { return offers(ui::guide::Offer::after); },
        8000.0);

    // The scroll bar: the song still plays, the hand zooms, then takes the bar. The
    // page turned back to the playhead at every image, under the hand.
    add(
        "le morceau joue encore ; la molette sur la règle zoome",
        [this, run, canvas]
        {
            auto* view = canvas();
            if (view == nullptr)
                return check(false, "la toile");
            check(clock_.isPlaying(), "le morceau joue");
            run->width = view->beatWidth();
            const auto ruler = view->rulerBounds();
            wheel(*view, {ruler.getX() + ruler.getWidth() / 8, ruler.getCentreY()}, 2.0f);
        },
        [run, canvas] { return canvas() != nullptr && canvas()->beatWidth() >= 1.5 * run->width; },
        4000.0);

    add(
        "la barre du bas tirée loin de la tête : la vue reste où la main l'a mise",
        [this, run, canvas]
        {
            auto* view = canvas();
            if (view == nullptr)
                return check(false, "la toile");
            auto& bar = view->horizontalBar();
            const auto shown = bar.getCurrentRangeSize();
            const auto head = clock_.positionBeats();
            // Clear of the playhead, at one end of the bar or the other: it is not in sight while the step
            // waits.
            const auto far = bar.getMaximumRangeLimit() - shown;
            const auto start = head >= shown + 2.0 ? 0.0 : far;
            check(start == 0.0 || far >= head + 2.0, "la barre va assez loin de la tête");
            bar.setCurrentRangeStart(start, juce::sendNotificationSync);
            run->held = view->firstBeat();
            check(std::abs(run->held - start) < 0.01, "la vue a suivi la barre");
            run->since = juce::Time::getMillisecondCounterHiRes();
        },
        [run] { return juce::Time::getMillisecondCounterHiRes() - run->since > 700.0; },
        4000.0);

    add(
        "sept dixièmes de seconde après, la vue n'a pas bougé ; la molette la rend entière",
        [this, run, canvas]
        {
            auto* view = canvas();
            if (view == nullptr)
                return check(false, "la toile");
            check(clock_.isPlaying(), "le morceau joue toujours");
            check(std::abs(view->firstBeat() - run->held) < 0.01,
                  "la vue est à " + std::to_string(view->firstBeat()) + ", la main l'avait mise à " +
                      std::to_string(run->held));
            const auto ruler = view->rulerBounds();
            wheel(*view, {ruler.getX() + ruler.getWidth() / 8, ruler.getCentreY()}, -4.0f);
        },
        [run, canvas] { return canvas() != nullptr && canvas()->beatWidth() <= run->width + 0.01; },
        4000.0);

    add(
        "la carte « Et maintenant ? » reste ; « Mixer le morceau » ouvre le Mixer et mesure",
        [this, card, press, space]
        {
            snapshot("melodie-et-maintenant");
            if (suite_ != nullptr)
                suite_->load(false, suite_->counts());
            if (state_.transport().playing)
                space();
            check(card() != nullptr && card()->card().title == "Et maintenant ?", "« Et maintenant ? »");
            press(0);
        },
        [this]
        {
            return view_.frontPage() == "mixer" && mix_ != nullptr &&
                   mix_->stage() != ui::MixHost::Stage::idle && mix_->stage() != ui::MixHost::Stage::failed;
        },
        4000.0);

    add("le mixage annulé, la toile rendue, le roll replié",
        [this, canvas]
        {
            if (mix_ != nullptr)
                mix_->cancel();
            static_cast<void>(view_.showPage("mixer", false));
            static_cast<void>(view_.showPage("canvas", true));
            // The roll folded again, as the steps after found it.
            if (auto* view = canvas(); view != nullptr)
            {
                view->grabKeyboardFocus();
                for (int turn = 0; turn < 3 && view->rollOpen(); ++turn)
                    static_cast<void>(handKey(juce::KeyPress{juce::KeyPress::escapeKey}));
                check(!view->rollOpen(), "le roll replié");
            }
        });
}

} // namespace daw::app
