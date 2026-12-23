// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

// The suite in grey.
//
// A pause of 1.5 s after a note written by hand in the unfolded roll, nothing
// else done: the canvas asks the generator of SuiteHost for what comes after
// the row (domain::generation::continueRow, the Markov chain today) and draws
// it in grey at its place, past the block if need be. Tab writes it in one
// entry, Alt + wheel shows another variant, Space listens to it with the rest,
// Escape, a click or a change of the row erases it without writing anything.
// Alt+S switches it off and on, a setting of this machine.
//
// Never during a take, the transport playing, a drag, a trial of Humaniser, a
// generation or a rework on screen, nor when a suite is shown in either canvas.
// The Proof panel's door « La suite » shows the same suite on the block chosen.

#include "daw/domain/Tr.h"
#include "daw/domain/commands/AddNote.h"
#include "daw/domain/rights/Rights.h"
#include "daw/ui/model/PatternFit.h"
#include "daw/ui/model/StyleLearning.h"
#include "daw/ui/model/StyleSource.h"
#include "daw/ui/panels/CanvasPanel.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace daw::ui
{
namespace
{

// Variants that come back the same as one drawn are skipped, this many times at most.
constexpr int suiteTries = 8;
// Said in the roll, where the suite is.
constexpr const char* noSuite = trKey("Aucune suite pour ces notes : écris-en une ou deux de plus.");
constexpr const char* suiteOutOfLoop = trKey("Hors de la boucle : elle ne s'entend pas");

[[nodiscard]] std::string spelled(domain::generation::Letter letter)
{
    switch (letter)
    {
    case domain::generation::Letter::aVaried:
        return "A'";
    case domain::generation::Letter::b:
        return "B";
    case domain::generation::Letter::a:
    case domain::generation::Letter::aReturn:
    default:
        return "A";
    }
}

[[nodiscard]] std::string barsSaid(int bars)
{
    return tr("{1}{1| mesure| mesures}", bars);
}

} // namespace

// --- the pause -------------------------------------------------------------------

void CanvasPanel::armSuite(domain::PlacementId placement, domain::ClipId row, domain::NoteId note)
{
    // The pause starts when the hand lets go (suiteMouseUp): a press held is no pause.
    if (suiteHost_.on())
        suiteWait_ = SuiteWait{0, placement, row, note};
}

bool CanvasPanel::suiteMouseDown(juce::Point<int> point)
{
    suiteWait_.reset();
    if (suiteSaid_.has_value())
    {
        suiteSaid_.reset(); // said until the next gesture
        repaint();
    }
    if (const auto line = suiteSwitchBounds(); line.has_value() && line->contains(point))
    {
        suiteHost_.setOn(!suiteHost_.on());
        if (!suiteHost_.on())
            eraseSuite();
        repaint();
        return true;
    }
    // The click also does what it does: a note it writes starts another pause.
    eraseSuite();
    return false;
}

void CanvasPanel::suiteMouseUp()
{
    // A note written, then dragged to its place, is written by hand too: the pause starts here.
    if (!suiteWait_.has_value() || suiteWait_->ticket != 0)
        return;
    suiteWait_->ticket = ++suiteTickets_;
    suiteArmedAtMs_ = juce::Time::getMillisecondCounterHiRes();
    juce::Component::SafePointer<CanvasPanel> safe{this};
    juce::Timer::callAfterDelay(suitePauseMs,
                                [safe, ticket = suiteWait_->ticket]
                                {
                                    if (safe != nullptr)
                                        safe->suiteDue(ticket);
                                });
}

void CanvasPanel::suiteDue(std::uint64_t ticket)
{
    if (!suiteWait_.has_value() || suiteWait_->ticket != ticket)
        return;
    // JUCE's timer thread counts from its last wake: callAfterDelay comes up to 80 ms early. The rest
    // of the pause is waited, on the same ticket.
    if (const auto left = suitePauseMs - (juce::Time::getMillisecondCounterHiRes() - suiteArmedAtMs_);
        left >= 1.0)
    {
        juce::Component::SafePointer<CanvasPanel> safe{this};
        juce::Timer::callAfterDelay(static_cast<int>(std::ceil(left)),
                                    [safe, ticket]
                                    {
                                        if (safe != nullptr)
                                            safe->suiteDue(ticket);
                                    });
        return;
    }
    const auto wait = *suiteWait_;
    suiteWait_.reset();

    // The note the pause followed is still there: nothing undid it.
    const auto* clip = state_.findClip(wait.row);
    if (clip == nullptr || std::none_of(clip->notes.begin(),
                                        clip->notes.end(),
                                        [&wait](const domain::Note& note) { return note.id == wait.note; }))
    {
        suiteRefusal_ = tr("la note écrite n'est plus là");
        return;
    }
    suiteRefusal_ = openSuite(wait.placement, wait.row, false);
    if (!suiteRefusal_.empty())
    {
        juce::Logger::writeToLog(juce::String::fromUTF8(("suite : pas de suite, " + suiteRefusal_).c_str()));
        saySuiteRefusal(wait.placement, wait.row, suiteRefusal_);
    }
}

void CanvasPanel::saySuiteRefusal(domain::PlacementId placement, domain::ClipId row, const std::string& why)
{
    // What the hand can do something about; a drag, a trial or a suite already shown pass by themselves.
    const auto said = why == tr("Pas de place après la dernière note.").view()
                          ? tr("Pas de place après la dernière note · tire le bord du bloc")
                      : why == tr(noSuite).view()                  ? tr("Écris une ou deux notes de plus")
                      : why == tr("une prise est en cours").view() ? tr("Pas pendant une prise")
                      : why == tr(suiteOutOfLoop).view()           ? tr(suiteOutOfLoop)
                                                                   : juce::String{};
    const auto* block = state_.findPlacement(placement);
    const auto* clip = state_.findClip(row);
    const auto lane = block != nullptr ? shownLaneIndex(block->laneId) : std::nullopt;
    if (said.isEmpty() || clip == nullptr || clip->notes.empty() || !lane.has_value())
        return;
    // At the bar line after the last note, where the suite starts.
    auto end = 0.0;
    for (const auto& note : clip->notes)
        end = std::max(end, note.startBeats + note.lengthBeats);
    const auto bar = barBeats();
    suiteSaid_ = SuiteSaid{static_cast<int>(lane.value()),
                           clip->trackId,
                           block->startBeats - block->offsetBeats + std::ceil(end / bar - 1e-9) * bar,
                           said};
    repaint();
}

void CanvasPanel::paintSuiteSaid(juce::Graphics& g, juce::Rectangle<int> grid) const
{
    if (!suiteSaid_.has_value() || rollOn(suiteSaid_->lane) != suiteSaid_->track)
        return;
    for (const auto& area : bandAreas(suiteSaid_->lane))
    {
        if (area.band.track != suiteSaid_->track)
            continue;
        const auto font = lookAndFeel_.typography().sans("font.size.caption", "font.weight.regular");
        const auto height = static_cast<int>(std::ceil(font.getHeight()));
        const auto line =
            juce::Rectangle<int>{xForBeat(suiteSaid_->beat) + tokens_.integer("space.sm"),
                                 area.area.getCentreY() - height / 2,
                                 juce::GlyphArrangement::getStringWidthInt(font, suiteSaid_->text),
                                 height}
                .getIntersection(grid);
        g.setFont(font);
        g.setColour(tokens_.colour("color.text.tertiary"));
        g.drawText(suiteSaid_->text, line, juce::Justification::centredLeft, false);
        return;
    }
}

std::string CanvasPanel::suiteBlocked() const
{
    if (!domain::rights::allows(domain::rights::Feature::generation))
        return domain::rights::refusal(domain::rights::Feature::generation);
    if (live_.recording() != LiveHost::Recording::idle)
        return tr("une prise est en cours");
    // The loop going is no refusal: the suite is heard at its next pass.
    if (noteDrag_.has_value() || brush_.has_value() || velocityStroke_.has_value() || move_.has_value() ||
        blockStroke_.has_value() || edgeDrag_.has_value() || laneDrag_.has_value() || pan_.has_value() ||
        juce::ModifierKeys::currentModifiers.isAnyMouseButtonDown())
        return tr("un glisser est en cours");
    if (humanize_.has_value())
        return tr("un essai d'Humaniser est ouvert");
    if (bandGen_.has_value() || zone_.has_value() || bar_.isVisible())
        return tr("une génération est ouverte");
    if (suite_.has_value())
        return tr("une suite est déjà montrée");
    return {};
}

// --- the suite -------------------------------------------------------------------

std::string CanvasPanel::openSuite(domain::PlacementId placement, domain::ClipId row, bool fromProof)
{
    if (!fromProof && !suiteHost_.on())
        return tr("la suite est coupée (Alt+S)");
    if (!fromProof && suiteHost_.held())
        return tr("Montre-moi la garde pour plus tard");
    if (auto why = suiteBlocked(); !why.empty())
        return why;

    const auto* block = state_.findPlacement(placement);
    const auto* clip = state_.findClip(row);
    const auto* pattern = block != nullptr ? state_.findPattern(block->patternId) : nullptr;
    if (clip == nullptr || pattern == nullptr || pattern->findClipForTrack(clip->trackId) != clip)
        return tr("Rien à continuer ici.");
    if (!fromProof && rollOn(laneOf(Item{false, placement.toString()})) != clip->trackId)
        return tr("le piano-roll est replié");

    // The room the row leaves after its last note, and a length fixed by hand.
    const auto bar = state_.beatsPerBar();
    auto range = domain::generation::suiteRange(clip->notes, bar, std::numeric_limits<double>::max());
    if (!range.has_value())
        return tr("Rien à continuer ici.");
    auto room = stepRoomOf(pattern->id, range->fromBeats);
    if (pattern->lengthFixed)
        room = std::min(room, pattern->lengthBeats);
    range = domain::generation::suiteRange(clip->notes, bar, room);
    if (!range.has_value())
        return tr("Pas de place après la dernière note.");
    auto request =
        domain::generation::suiteRequest(state_, pattern->id, clip->trackId, *range, stems_.unkeptTracks());
    if (!request)
        return request.error().message;
    if (!suiteHost_.claim(this))
        return tr("une suite est montrée dans l'autre toile");

    const auto& base = styleModel();
    auto* learning = styleLearning();
    auto model = learning != nullptr ? learning->model(state_, base)
                                     : std::shared_ptr<const domain::generation::StyleModel>{
                                           std::shared_ptr<const domain::generation::StyleModel>{}, &base};

    Suite suite;
    suite.placement = placement;
    suite.pattern = pattern->id;
    suite.track = clip->trackId;
    suite.row = row;
    suite.written = clip->notes;
    suite.request = std::move(request).value();
    suite.source = suiteHost_.source(std::move(model));
    suite.fromProof = fromProof;
    suite_ = std::move(suite);
    askSuite(0, 0);

    // A source that answered before returning, with nothing: no suite (closed already when
    // it ran out of tries).
    if (!suite_.has_value() || (!suite_->pending && suite_->drawn.empty()))
    {
        closeSuite();
        return tr(noSuite);
    }
    if (fromProof)
        grabKeyboardFocus();
    return {};
}

void CanvasPanel::askSuite(int variant, int tries)
{
    auto request = suite_->request;
    request.variant = variant;
    // A ticket no suite had before: the answer to a suite gone never lands on the next one.
    const auto ticket = ++suiteTickets_;
    suite_->asked = ticket;
    suite_->pending = true;
    juce::Component::SafePointer<CanvasPanel> safe{this};
    // Held here: a source that answers before returning may see its suite closed in its answer.
    const auto source = suite_->source;
    // A source that answers later answers once, on the message thread; a suite gone, or
    // asked again since, ignores it.
    source->suite(
        request,
        [safe, ticket, variant, tries](domain::Result<std::vector<domain::generation::GhostNote>> answer)
        {
            if (safe == nullptr || !safe->suite_.has_value() || safe->suite_->asked != ticket)
                return;
            auto& suite = *safe->suite_;
            suite.pending = false;
            // A process of notes is a trust boundary: a note outside the suite's range is no suite.
            const auto& range = suite.request.range;
            const auto inRange =
                answer.ok() && std::all_of(answer.value().begin(),
                                           answer.value().end(),
                                           [&range](const domain::generation::GhostNote& note) {
                                               return note.startBeats >= range.fromBeats &&
                                                      note.startBeats < range.toBeats;
                                           });
            const auto fresh =
                inRange && !answer.value().empty() &&
                std::find(suite.drawn.begin(), suite.drawn.end(), answer.value()) == suite.drawn.end();
            if (!fresh)
            {
                if (tries + 1 < suiteTries)
                    safe->askSuite(variant + 1, tries + 1);
                else if (suite.drawn.empty())
                    safe->closeSuite(); // nothing to show: the claim and the card leave with it
                return;
            }
            suite.drawn.push_back(std::move(answer).value());
            suite.sources.emplace_back(suite.source->name()); // read now: who answered this one
            suite.variants.push_back(variant);
            suite.rank = static_cast<int>(suite.drawn.size()) - 1;
            suite.nextVariant = variant + 1;
            safe->suiteChanged(suite.drawn.size() == 1);
        });
}

void CanvasPanel::suiteChanged(bool first)
{
    if (first)
    {
        suiteShownAtMs_ = juce::Time::getMillisecondCounterHiRes();
        if (FrameTicker::animates())
        {
            suiteSweep_ = Glide{0.0,
                                1.0,
                                FrameTicker::nowMs(),
                                static_cast<double>(tokens_.integer("motion.duration.suite"))};
            ++suiteSweeps_;
        }
        suiteHost_.count(
            suite_->sources.front(), suite_->request.constraints.role.value, suite::Outcome::shown);
        juce::Logger::writeToLog("suite: " + juce::String(static_cast<int>(suite_->drawn.front().size())) +
                                 " notes, " + juce::String{suite_->sources.front()});
    }
    if (listeningSuite_)
    {
        stopSuiteListening();
        toggleSuiteListening();
    }
    else if (first && state_.transport().playing)
    {
        // The person's loop going: heard at the playhead's next pass over it, the loop and
        // the playhead untouched; a suite the loop never reaches says so.
        toggleSuiteListening();
        const auto& transport = state_.transport();
        const auto* block = state_.findPlacement(suite_->placement);
        const auto at = block != nullptr ? block->startBeats - block->offsetBeats : 0.0;
        if (transport.looping && block != nullptr &&
            (at + suite_->request.range.fromBeats >= transport.loopEndBeats ||
             at + suite_->request.range.toBeats <= transport.loopStartBeats))
            saySuiteRefusal(suite_->placement, suite_->row, tr(suiteOutOfLoop));
    }
    publishTrial();
    repaint();
}

void CanvasPanel::shiftSuite(int delta)
{
    if (!suiteShown())
        return;
    if (delta > 0 && suite_->rank + 1 >= static_cast<int>(suite_->drawn.size()))
    {
        askSuite(suite_->nextVariant, 0);
        return;
    }
    const auto rank = std::clamp(suite_->rank + delta, 0, static_cast<int>(suite_->drawn.size()) - 1);
    if (rank == suite_->rank)
        return;
    suite_->rank = rank;
    suiteChanged(false);
}

void CanvasPanel::keepSuite()
{
    if (!suiteShown())
        return;
    const auto row = suite_->row;
    const auto notes = suite_->drawn[static_cast<std::size_t>(suite_->rank)];
    const auto source = suite_->sources[static_cast<std::size_t>(suite_->rank)];
    const auto role = suite_->request.constraints.role.value;
    const auto placement = suite_->placement;
    const auto track = suite_->track;
    const auto toBeats = suite_->request.range.toBeats;
    closeSuite();

    // The identifiers drawn now, by the caller; the pattern's length redone as for a note
    // written by hand. Written as the person's notes: a suite kept is chosen, and the style
    // learning reads it as theirs.
    // The group's name still says it was the suite.
    std::vector<std::unique_ptr<domain::Command>> commands;
    for (const auto& ghost : notes)
    {
        domain::Note note{};
        note.id = domain::NoteId::generate();
        note.pitch = ghost.pitch;
        note.velocity = ghost.velocity;
        note.startBeats = ghost.startBeats;
        note.lengthBeats = ghost.lengthBeats;
        commands.push_back(std::make_unique<domain::AddNote>(row, note));
    }
    patternFit::fitLengths(state_, commands);
    domain::GroupOptions group{};
    group.label = tr("la suite : {1}{1| note| notes}", notes.size());
    if (bus_.executeGroup(std::move(commands), group).ok())
    {
        suiteHost_.count(source, role, suite::Outcome::kept);
        // From grey to colour: the notes are written, the grey leaves off them.
        if (FrameTicker::animates())
            suiteGrey_ = SuiteGrey{placement,
                                   track,
                                   toBeats,
                                   notes,
                                   Glide{1.0,
                                         0.0,
                                         FrameTicker::nowMs(),
                                         static_cast<double>(tokens_.integer("motion.duration.leave"))}};
    }
    pickedNotes_.clear();
    forgetHand();
    repaint();
}

void CanvasPanel::eraseSuite()
{
    if (!suite_.has_value())
        return;
    if (suiteShown())
        suiteHost_.count(suiteSource(), suite_->request.constraints.role.value, suite::Outcome::refused);
    closeSuite();
}

void CanvasPanel::closeSuite()
{
    if (!suite_.has_value())
        return;
    stopSuiteListening();
    suiteHost_.release(this);
    suite_.reset();
    publishTrial();
    repaint();
}

void CanvasPanel::followSuite()
{
    if (!suite_.has_value())
        return;
    // A note written, moved or taken back on the row, an undo: the suite is erased.
    const auto* clip = state_.findClip(suite_->row);
    if (clip == nullptr || clip->notes != suite_->written ||
        state_.findPlacement(suite_->placement) == nullptr)
        eraseSuite();
}

// --- listening -------------------------------------------------------------------

void CanvasPanel::toggleSuiteListening()
{
    if (listeningSuite_)
    {
        stopSuiteListening();
        publishTrial();
        repaint();
        return;
    }
    if (!suiteShown())
        return;
    // From the unit imitated to the end of the suite: what Tab would leave in the row.
    const auto& range = suite_->request.range;
    std::vector<domain::generation::GhostNote> heard;
    for (const auto& note : suite_->written)
        heard.push_back({note.pitch, note.velocity, note.startBeats, note.lengthBeats});
    const auto& shown = suite_->drawn[static_cast<std::size_t>(suite_->rank)];
    heard.insert(heard.end(), shown.begin(), shown.end());
    ListeningHost::Line line{suite_->track, suite_->pattern, range.unitFromBeats, range.toBeats, heard};
    line.inPlace = true;
    if (const auto refused = listening_.listen({line}); !refused.empty())
    {
        suiteRefusal_ = refused;
        juce::Logger::writeToLog(juce::String::fromUTF8(("suite : pas d'écoute, " + refused).c_str()));
        publishTrial();
        return;
    }
    suiteRefusal_.clear();
    listeningSuite_ = true;
    listening_.onEnded = [this]
    {
        listeningSuite_ = false;
        listening_.onEnded = nullptr;
        publishTrial();
        repaint();
    };
    publishTrial();
    repaint();
}

void CanvasPanel::stopSuiteListening()
{
    if (!listeningSuite_)
        return;
    listeningSuite_ = false;
    listening_.onEnded = nullptr;
    listening_.stop();
}

// --- keys and wheel --------------------------------------------------------------

bool CanvasPanel::suiteKey(const juce::KeyPress& key)
{
    // Alt+S: the suite switched, wherever the canvas has the keys.
    if (key == juce::KeyPress{'s', juce::ModifierKeys::altModifier, 0})
    {
        suiteWait_.reset();
        suiteHost_.setOn(!suiteHost_.on());
        if (!suiteHost_.on())
            eraseSuite();
        repaint();
        return true;
    }

    suiteWait_.reset(); // a key: the pause is over
    if (suiteSaid_.has_value())
    {
        suiteSaid_.reset();
        repaint();
    }
    if (!suiteShown())
        return false;
    if (key == juce::KeyPress{juce::KeyPress::tabKey})
    {
        keepSuite();
        return true;
    }
    if (key == juce::KeyPress{juce::KeyPress::escapeKey})
    {
        eraseSuite();
        return true;
    }
    // While the person's playback goes, Space stops it, as always; the suite stays.
    if (key == juce::KeyPress{juce::KeyPress::spaceKey} && !state_.transport().playing)
    {
        toggleSuiteListening();
        return true;
    }
    return false;
}

bool CanvasPanel::suiteWheel(const juce::MouseEvent& event, const juce::MouseWheelDetails& wheel)
{
    if (!suiteShown() || !event.mods.isAltDown() || wheel.deltaY == 0.0f)
        return false;
    const auto spot = spotAt(event.getPosition());
    const auto& range = suite_->request.range;
    if (!spot.has_value() || spot->placement != suite_->placement || spot->band.band.track != suite_->track ||
        spot->beats < range.fromBeats || spot->beats >= range.toBeats)
        return false;
    shiftSuite(wheel.deltaY > 0.0f ? -1 : +1);
    return true;
}

// --- what the verification reads ------------------------------------------------

std::vector<domain::generation::GhostNote> CanvasPanel::suiteNotes() const
{
    return suiteShown() ? suite_->drawn[static_cast<std::size_t>(suite_->rank)]
                        : std::vector<domain::generation::GhostNote>{};
}

std::optional<domain::generation::SuiteRange> CanvasPanel::suiteRange() const
{
    if (!suite_.has_value())
        return std::nullopt;
    return suite_->request.range;
}

std::string CanvasPanel::suiteSentence() const
{
    if (!suiteShown())
        return {};
    const auto& range = suite_->request.range;
    const auto letter =
        domain::generation::suiteLetter(suite_->request.constraints.role.value,
                                        range.unitsWritten,
                                        suite_->variants[static_cast<std::size_t>(suite_->rank)]);
    const auto written = range.unitBars * range.unitsWritten;
    const auto bars = static_cast<int>(
        std::lround((range.toBeats - range.fromBeats) / std::max(1.0, suite_->request.context.beatsPerBar)));
    std::string sentence =
        tr("La suite : {1}, {2} de tes {3}", barsSaid(std::max(1, bars)), spelled(letter), barsSaid(written));
    const auto drums = suite_->request.constraints.role.value == domain::generation::Role::rhythm;
    if (!drums) // drums have no key to say
        sentence += tr(", en {1}", domain::generation::describe(suite_->request.constraints.key.value));
    const auto count = static_cast<int>(suiteNotes().size());
    const std::string word = drums ? tr(" coup") : tr(" note");
    sentence += " (" + std::to_string(count) + word + (count == 1 ? "" : "s") + ").";
    return sentence;
}

// --- painting --------------------------------------------------------------------

void CanvasPanel::paintGhosts(juce::Graphics& g,
                              juce::Rectangle<int> grid,
                              const domain::PlacementId& id,
                              const domain::TrackId& track,
                              double toBeats,
                              const std::vector<domain::generation::GhostNote>& notes,
                              float alpha,
                              double reveal) const
{
    const auto* placement = state_.findPlacement(id);
    if (placement == nullptr)
        return;
    const auto lane = laneOf(Item{false, placement->id.toString()});
    if (lane < 0)
        return;

    std::vector<juce::Rectangle<int>> rects;
    juce::Rectangle<int> whole;
    for (const auto& area : bandAreas(lane))
    {
        if (area.band.track != track)
            continue;
        for (const auto& ghost : notes)
        {
            if (ghost.pitch < area.band.low || ghost.pitch > area.band.high)
                continue;
            domain::Note shown{};
            shown.pitch = ghost.pitch;
            shown.startBeats = ghost.startBeats;
            shown.lengthBeats = ghost.lengthBeats;
            rects.push_back(noteRect(area, originOf(*placement), toBeats, shown));
            whole = whole.getUnion(rects.back());
        }
    }
    suiteDrawn_ = whole;

    g.saveState();
    g.reduceClipRegion(grid);
    if (reveal < 1.0)
        g.reduceClipRegion(whole.withWidth(juce::roundToInt(whole.getWidth() * reveal)));
    const auto hairline = tokens_.integer("stroke.hairline");
    const auto fill = tokens_.colour("color.note.ghost").withMultipliedAlpha(alpha);
    const auto outline = tokens_.colour("color.note.ghostOutline").withMultipliedAlpha(alpha);
    for (const auto& rect : rects)
    {
        g.setColour(fill);
        g.fillRect(rect);
        g.setColour(outline);
        g.drawRect(rect, hairline);
    }
    g.restoreState();
}

void CanvasPanel::paintSuite(juce::Graphics& g, juce::Rectangle<int> grid) const
{
    const auto now = FrameTicker::nowMs();
    if (suiteGrey_.has_value())
        paintGhosts(g,
                    grid,
                    suiteGrey_->placement,
                    suiteGrey_->track,
                    suiteGrey_->toBeats,
                    suiteGrey_->notes,
                    static_cast<float>(suiteGrey_->fade.at(now)),
                    1.0);
    if (suiteShown())
        paintGhosts(g,
                    grid,
                    suite_->placement,
                    suite_->track,
                    suite_->request.range.toBeats,
                    suiteNotes(),
                    1.0f,
                    suiteSweep_.has_value() && FrameTicker::animates() ? suiteSweep_->at(now) : 1.0);
}

void CanvasPanel::moveSuite()
{
    const auto now = FrameTicker::nowMs();
    if (suiteSweep_.has_value())
    {
        repaint(suiteDrawn_);
        if (!suiteShown() || suiteSweep_->done(now))
            suiteSweep_.reset();
    }
    if (suiteGrey_.has_value())
    {
        repaint(suiteDrawn_);
        if (suiteGrey_->fade.done(now))
            suiteGrey_.reset();
    }
}

std::optional<juce::Rectangle<int>> CanvasPanel::suiteSwitchBounds() const
{
    // In the roll's bar, after « Gamme ».
    if (!rollShown())
        return std::nullopt;
    const auto chip = rollBarLayout(rollBarSpace()).suite;
    return chip.isEmpty() ? std::nullopt : std::optional{chip};
}

juce::String CanvasPanel::suiteLabel() const
{
    const auto said = suiteShown()      ? tr("Suite · Tab garde")
                      : suiteHost_.on() ? tr("Suite · Alt+S")
                                        : tr("Suite coupée · Alt+S");
    return said;
}

int CanvasPanel::suiteChipWidth() const
{
    if (suiteChip_ > 0)
        return suiteChip_;
    const auto font = lookAndFeel_.typography().sans("font.size.caption", "font.weight.regular");
    auto widest = 0;
    for (const auto said : {tr("Suite · Tab garde"), tr("Suite · Alt+S"), tr("Suite coupée · Alt+S")})
        widest = std::max(widest, juce::GlyphArrangement::getStringWidthInt(font, juce::String{said}));
    suiteChip_ = widest + 2 * tokens_.integer("space.sm");
    return suiteChip_;
}

int CanvasPanel::suiteChipLeast() const
{
    const auto font = lookAndFeel_.typography().sans("font.size.caption", "font.weight.regular");
    return juce::GlyphArrangement::getStringWidthInt(font, juce::String{tr("Suite")}) +
           2 * tokens_.integer("space.sm");
}

void CanvasPanel::paintSuiteSwitch(juce::Graphics& g, juce::Rectangle<int> chip) const
{
    // A chip: its words in the accent while the suite is on.
    g.setColour(tokens_.colour("color.control.rest"));
    g.fillRoundedRectangle(chip.toFloat(), tokens_.number("radius.sm"));
    g.setColour(tokens_.colour(suiteHost_.on() ? "color.accent.primary" : "color.text.tertiary"));
    g.setFont(lookAndFeel_.typography().sans("font.size.caption", "font.weight.regular"));
    g.drawText(suiteLabel(), chip, juce::Justification::centred, true);
}

} // namespace daw::ui
