// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

// The canvas: the playlist, zoomed on into the notes.
//
// Each line unfolds into bands, one per track its blocks play, framed on what
// the track plays there (CanvasBands). The zoom grows both axes at once: a
// sixteenth and a row reach the size of a note that can be aimed at together.
// On the way there the grid of each band fades in and the notes take their
// colour, so what can be grabbed is seen before it is clicked.
//
// Past the threshold, in a block, under its name:
//   click on nothing             writes a sixteenth there, in that band's track,
//                                once its piano roll is unfolded (double-click)
//   in a sampler's band          no unfolding: a click writes a step, a drag
//                                paints one at each sixteenth crossed, a right
//                                drag takes them away; one entry per stroke
//   drag a note                  moves it, in time and pitch, one history entry
//   drag its right edge          stretches it, and the picked notes by as much
//   right-click a note           removes it
//   Ctrl + click                 picks a note, or takes it out of the picking
//   Ctrl + drag                  a band that picks every note it touches, across
//                                blocks and lines (Shift keeps the picking); above
//                                the threshold the band picks blocks, as in the
//                                playlist, and which it is is decided when it starts
//   Delete                       removes the picked notes
//   Ctrl+C                       copies the picked notes, by value, the gaps
// between them kept in song time
//   Ctrl+V                       pastes them in the block under the hand, at the
//                                sixteenth under the hand, each row on its track;
//                                what falls past the pattern is left out, and the
//                                history entry says how many
//   Ctrl+B                       duplicates them right after themselves, in their
//                                pattern, lengthened to the bar (one pattern only)
//   in the velocity strip        under the band of the channel chosen in the rack
//                                (or by touching a note), at the scale of notes
//                                only: a click sets the stems under it, a drag
//                                draws a line over them, sent as one entry on
//                                release; two picked notes or more: only those
//   Alt + wheel on a note        its velocity, finely; one entry per gesture
//   Ctrl+Q                       quantises the picked notes to the sixteenth
//   Up, Down                     transposes them a semitone; with Ctrl, an octave.
//                                A note pushed off the keyboard refuses it all
//   drag the edge of a band      adds rows above or below, for this screen
//   double-click the name strip  frames the block
//   F                            frames the selected blocks, else the block
//                                under the hand; Shift+F shows the song
//   Escape                       lets go of the picked notes
// The name strip keeps the block's own gestures: move it, select it, remove it.
//
// A note belongs to the pattern, not to the block: while the hand is on a
// block, the other blocks of its pattern are lit, and they change with it.
//
// Nothing here is state of the project: the zoom, the rows added by hand and
// the picked notes are the screen's. Every edit leaves as a command.

#include "daw/domain/Numbers.h"
#include "daw/domain/Tr.h"
#include "daw/domain/commands/AddNote.h"
#include "daw/domain/commands/NoteCommands.h"
#include "daw/domain/commands/NoteEditCommands.h"
#include "daw/domain/commands/TransportCommands.h"
#include "daw/ui/Icons.h"
#include "daw/ui/model/Magnet.h"
#include "daw/ui/model/NoteArrows.h"
#include "daw/ui/model/NoteClipboard.h"
#include "daw/ui/model/PatternEditing.h"
#include "daw/ui/model/PatternFit.h"
#include "daw/ui/model/StepBrush.h"
#include "daw/ui/model/ViewFraming.h"
#include "daw/ui/panels/CanvasPanel.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <memory>
#include <string>

namespace daw::ui
{
namespace
{

// One sixteenth, the grid the piano roll snaps to.
constexpr double stepBeats = 0.25;
constexpr int defaultVelocity = 100;

// A framed block leaves this much of the width free on its left.
constexpr double frameMargin = 0.05;

// Alt + wheel on a note: the gesture ends when the wheel has rested this long.
constexpr juce::uint32 velocityWheelRestMs = 600;

// A block drawn once and laid many times: up to four megapixels an image, a
// few hundred images kept. Past that, the block is drawn where it lies.
constexpr std::int64_t canvasImagePixels = 4'000'000;
constexpr std::size_t canvasImageCount = 256;

[[nodiscard]] bool isBlackKey(int pitch) noexcept
{
    switch (((pitch % 12) + 12) % 12)
    {
    case 1:
    case 3:
    case 6:
    case 8:
    case 10:
        return true;
    default:
        return false;
    }
}

[[nodiscard]] std::pair<std::string, std::string> keyOf(domain::LaneId lane, domain::TrackId track)
{
    return {lane.toString(), track.toString()};
}

} // namespace

// --- the scale -----------------------------------------------------------------

canvas::Scale CanvasPanel::canvasScale() const
{
    canvas::Scale scale{};
    scale.grabRow = static_cast<double>(tokens_.number("metric.canvas.rowGrab"));
    scale.grabStep = static_cast<double>(tokens_.number("metric.canvas.stepGrab"));
    scale.maxRow = static_cast<double>(tokens_.number("metric.canvas.rowMax"));
    scale.approachRow = static_cast<double>(tokens_.number("metric.canvas.rowApproach"));
    return scale;
}

double CanvasPanel::canvasRow() const
{
    return canvas::rowHeight(beatWidth(), canvasScale());
}

int CanvasPanel::canvasChrome() const
{
    return tokens_.integer("metric.playlist.blockInset") * 2 +
           tokens_.integer("metric.playlist.labelHeight") + tokens_.integer("stroke.hairline");
}

bool CanvasPanel::notesGrabbable() const
{
    return canvas::grabbable(beatWidth(), canvasRow(), canvasScale());
}

// --- the pattern mode ---------------------------------------------------------------

std::optional<domain::Placement> CanvasPanel::shownPlacement(domain::PlacementId placementId) const
{
    if (const auto* placement = state_.findPlacement(placementId); placement != nullptr)
        return *placement;
    return std::nullopt;
}

double CanvasPanel::rollStep(juce::ModifierKeys mods) const
{
    return mods.isAltDown() ? magnet::none : magnet::choiceOf(rollMagnet_, magnet::rollDefault).beats;
}

double CanvasPanel::dragTolerance(double step) const
{
    return noteDrag_->freed ? magnet::sameWithin(magnet::none) : magnet::sameWithin(step);
}

double CanvasPanel::keyStep() const
{
    const auto step = rollStep({});
    return step > 0.0 ? step : stepBeats;
}

double CanvasPanel::roomOf(const domain::Placement& placement) const
{
    if (placement.lengthBeats.has_value() || placement.offsetBeats > 0.0)
        return placement.offsetBeats + state_.playedLength(placement);
    return std::max(state_.playedLength(placement), gapAfter(placement));
}

double CanvasPanel::gapAfter(const domain::Placement& placement) const
{
    // shortcut: past the last block of a line, 64 bars; more when a song asks.
    auto next = placement.startBeats + 64.0 * state_.beatsPerBar();
    for (const auto& other : state_.arrangement())
        if (other.laneId == placement.laneId && other.startBeats > placement.startBeats)
            next = std::min(next, other.startBeats);
    for (const auto& clip : state_.audioClips())
        if (clip.laneId == placement.laneId && clip.startBeats > placement.startBeats)
            next = std::min(next, clip.startBeats);
    return next - placement.startBeats;
}

double CanvasPanel::stepRoomOf(domain::PatternId pattern, double noteStart) const
{
    // The rule of each block is noteArrows::roomOf; the note has the least of those of the
    // blocks that show it (the left half of a cut does not show a note after the cut).
    std::vector<noteArrows::Block> blocks;
    for (const auto* block : state_.placementsOf(pattern))
        blocks.push_back({block->offsetBeats, block->lengthBeats, gapAfter(*block)});
    return noteArrows::shortestRoom(blocks, noteStart);
}

bool CanvasPanel::executeNotes(std::vector<std::unique_ptr<domain::Command>> commands,
                               const std::string& label)
{
    patternFit::fitLengths(state_, commands);
    if (commands.size() == 1)
        return bus_.execute(std::move(commands.front())).ok();
    domain::GroupOptions group{};
    group.label = label;
    return bus_.executeGroup(std::move(commands), group).ok();
}

void CanvasPanel::fitDraggedNote()
{
    if (!noteDrag_->changed)
        return;
    const auto* clip = state_.findClip(noteDrag_->clip);
    if (clip == nullptr)
        return;
    const auto owner = state_.patternOfClip(clip->id);
    const auto* pattern = owner ? state_.findPattern(owner.value()) : nullptr;
    if (pattern == nullptr)
        return;
    const auto note = std::find_if(clip->notes.begin(),
                                   clip->notes.end(),
                                   [this](const domain::Note& n) { return n.id == noteDrag_->note; });
    if (note == clip->notes.end() ||
        std::abs(patternFit::fittedLength(*pattern, state_.beatsPerBar()) - pattern->lengthBeats) < 1e-9)
        return;

    const auto moved = *note;
    const auto clipId = clip->id;
    if (!bus_.undo().ok())
        return;
    std::vector<std::unique_ptr<domain::Command>> commands;
    if (noteDrag_->resize)
        commands.push_back(std::make_unique<domain::ResizeNote>(clipId, moved.id, moved.lengthBeats));
    else
        commands.push_back(
            std::make_unique<domain::MoveNote>(clipId, moved.id, moved.pitch, moved.startBeats));
    static_cast<void>(executeNotes(std::move(commands),
                                   noteDrag_->resize ? tr("allonger une note") : tr("déplacer une note")));
}

std::optional<int> CanvasPanel::shownLaneIndex(domain::LaneId laneId) const
{
    const auto index = state_.laneIndex(laneId);
    return index ? std::optional<int>{static_cast<int>(index.value())} : std::nullopt;
}

domain::LaneId CanvasPanel::lineId(int lane) const
{
    return state_.lanes()[static_cast<std::size_t>(lane)].id;
}

// --- the lines -----------------------------------------------------------------

const std::vector<int>& CanvasPanel::laneEdges() const
{
    const auto width = beatWidth();
    // The page maximised with the roll unfolded: the same zoom, more rows.
    const auto height = gridArea().getHeight();
    if (!edges_.empty() && edgesVersion_ == version_ && edgesWidth_ == width && edgesHeight_ == height)
        return edges_;

    const auto all = lanes();
    edges_.assign(all.size() + 1, 0);
    for (std::size_t lane = 0; lane < all.size(); ++lane)
        edges_[lane + 1] = edges_[lane] + computedLaneHeight(static_cast<int>(lane), all[lane]);
    edgesVersion_ = version_;
    edgesWidth_ = width;
    edgesHeight_ = height;
    return edges_;
}

bool CanvasPanel::thinStrip(int lane) const
{
    return rollShown() && lane >= 0 && lane < freeLaneCount() && lineId(lane) != roll_->lane &&
           laneHeightOf(lane) < tokens_.integer("metric.canvas.stackStrip");
}

int CanvasPanel::stackStripOf(int lane) const
{
    // How many lines are nearer the roll than this one: those above it first, at the same distance.
    const auto rolled = *shownLaneIndex(roll_->lane);
    const auto distance = std::abs(lane - rolled);
    const auto above = rolled;
    const auto below = freeLaneCount() - rolled - 1;
    const auto nearer = std::min(distance - 1, above) + std::min(distance - 1, below) +
                        (lane > rolled && distance <= above ? 1 : 0);
    return tokens_.integer(nearer < tokens_.integer("metric.canvas.stackStripsNamed")
                               ? "metric.canvas.stackStrip"
                               : "metric.canvas.stackStripThin");
}

int CanvasPanel::computedLaneHeight(int lane, const Lane& entry) const
{
    const auto base = tokens_.integer("metric.playlist.laneHeight");
    // « + Nouvelle ligne » under an unfolded roll: a strip as the others.
    if (entry.kind == Lane::Kind::fresh && rollShown())
        return tokens_.integer("metric.canvas.stackStrip");
    if (entry.kind != Lane::Kind::line)
        return base;
    // A roll unfolded on another line: this one, empty or not, is a strip, its
    // name and its blocks' names, and the roll has the height.
    if (rollShown() && lineId(lane) != roll_->lane)
        return stackStripOf(lane);
    const auto bands = bandsOfLane(lane);
    if (bands.empty())
        return base;
    const auto chrome = canvasChrome() + velocityStripOf(bands) + addBandOf(lane, bands);
    if (rollOn(lane).has_value())
    {
        // The roll's rows, and the stack's strips over it: its rows in sight and its counter.
        const auto others = otherBands(lane, bands);
        return chrome + rollRows(lane, others) * rollRowShown(lane, others) +
               others * tokens_.integer("metric.canvas.stackStrip");
    }
    return canvas::lineHeight(canvas::rowCount(bands), canvasRow(), chrome, base);
}

// The strip opens under the band of the chosen track, at the scale of notes:
// one at a time on a line, so it costs its height once.
int CanvasPanel::velocityStripOf(const std::vector<CanvasBand>& bands) const
{
    if (!notesGrabbable() || selection_.track().isNil())
        return 0;
    const auto chosen =
        std::any_of(bands.begin(),
                    bands.end(),
                    [this](const CanvasBand& band) { return band.track == selection_.track(); });
    if (!chosen)
        return 0;
    // The roll's own, as tall as the hand pulled it.
    return roll_.has_value() && selection_.track() == roll_->track
               ? rollVelocityHeight()
               : tokens_.integer("metric.canvas.velocityStrip");
}

int CanvasPanel::keptVelocityHeight() const
{
    const auto kept = scaleHost_.velocityHeight();
    return kept > 0 ? kept : tokens_.integer("metric.canvas.rollVelocity");
}

int CanvasPanel::rollVelocityOf(int height) const
{
    // Half the roll's room at most: the canvas less a strip above and below and the block's chrome. On a
    // small window its least gives way too, down to rollVelocityFloor.
    const auto room =
        gridArea().getHeight() - 2 * tokens_.integer("metric.canvas.stackStrip") - canvasChrome();
    const auto least = std::max(tokens_.integer("metric.canvas.rollVelocityFloor"),
                                std::min(tokens_.integer("metric.canvas.rollVelocityMin"), room / 2));
    return std::clamp(height, least, std::max(least, room / 2));
}

int CanvasPanel::rollVelocityHeight() const
{
    const auto lane = roll_.has_value() ? shownLaneIndex(roll_->lane) : std::nullopt;
    if (!lane.has_value())
        return rollVelocityOf(velocityHeight_);
    return rollVelocityHeight(*lane, otherBands(*lane, bandsOfLane(*lane)));
}

int CanvasPanel::rollVelocityHeight(int lane, int others) const
{
    const auto height = rollVelocityOf(velocityHeight_);
    // Under a pile, the velocities give way by what the roll lacks of its two octaves, down to their floor
    // (the page's taller head took the last pixels of a small canvas). No bands read here:
    // bandsOfLane asks rollRoom, which asks this.
    if (others == 0)
        return height;
    const auto lacking =
        tokens_.integer("metric.canvas.rollLeastRows") * tokens_.integer("metric.canvas.rollRowMin") -
        (rollRoomWithVelocities(lane, others) - height);
    const auto floor = std::min(height, tokens_.integer("metric.canvas.rollVelocityFloor"));
    return std::max(floor, height - std::max(0, lacking));
}

std::optional<juce::Rectangle<int>> CanvasPanel::velocityEdge() const
{
    if (!rollShown())
        return std::nullopt;
    const auto lane = shownLaneIndex(roll_->lane);
    if (!lane.has_value())
        return std::nullopt;
    const auto grip = tokens_.integer("metric.canvas.bandHandle");
    const auto header = headerArea();
    for (const auto& area : bandAreas(*lane))
    {
        if (area.band.track != roll_->track || area.velocity.isEmpty())
            continue;
        // Under the keys too, where « Vélocité » is written.
        const auto edge = juce::Rectangle<int>{header.getX(),
                                               area.velocity.getY() - grip,
                                               area.velocity.getRight() - header.getX(),
                                               2 * grip}
                              .getIntersection(header.getUnion(gridArea()));
        return edge.isEmpty() ? std::nullopt : std::optional{edge};
    }
    return std::nullopt;
}

void CanvasPanel::pullVelocity(int y)
{
    // Up, taller: the roll gives its rows.
    const auto height = rollVelocityOf(velocityPull_->startHeight + velocityPull_->startY - y);
    if (height == velocityHeight_)
        return;
    velocityHeight_ = height;
    ++version_;
    updateScrollBars();
    repaint();
}

void CanvasPanel::paintVelocityEdge(juce::Graphics& g) const
{
    // Its handle, a short line in the middle of the edge; « Vélocité » under the keys.
    const auto edge = velocityEdge();
    if (!edge.has_value())
        return;
    const auto header = headerArea();
    const auto thick = tokens_.integer("stroke.focus");
    const auto length = tokens_.integer("space.xl");
    g.setColour(tokens_.colour("color.text.tertiary"));
    g.fillRect(juce::Rectangle<int>{length, thick}.withCentre({header.getCentreX(), edge->getCentreY()}));
    const auto strip =
        juce::Rectangle<int>{header.getX(), edge->getCentreY(), header.getWidth(), rollVelocityHeight()}
            .getIntersection(header);
    g.setFont(lookAndFeel_.typography().sans("font.size.caption", "font.weight.regular"));
    g.drawText(tr("Vélocité"),
               strip.reduced(tokens_.integer("space.xs"), 0),
               juce::Justification::centredLeft,
               true);
}

std::vector<CanvasBand> CanvasPanel::bandsOfLane(int lane) const
{
    if (lane < 0 || lane >= freeLaneCount())
        return {};

    const auto laneId = lineId(lane);
    if (frozen_.has_value() && frozen_->first == laneId)
        return frozen_->second;

    auto bands = bands_.of(laneId);
    if (bands.empty())
        bands = emptyLineBand(laneId);
    addChosenBand(laneId, bands);

    // A proposal shown in a band: the band reaches its notes.
    if (bandGen_.has_value() && !bandGen_->ghosts.empty())
    {
        const auto& where = bandGen_->where;
        const auto onThisLine =
            std::any_of(state_.arrangement().begin(),
                        state_.arrangement().end(),
                        [&](const domain::Placement& placement)
                        { return placement.laneId == laneId && placement.patternId == where.pattern; });
        // Chords proposed on a channel the pattern has no row for yet:
        // its band, while they are shown.
        if (onThisLine &&
            std::none_of(bands.begin(),
                         bands.end(),
                         [&where](const CanvasBand& band) { return band.track == where.track; }))
            bands.push_back(
                CanvasBand{where.track, bandGen_->ghosts.front().pitch, bandGen_->ghosts.front().pitch});
        for (auto& band : bands)
        {
            if (!onThisLine || band.track != where.track)
                continue;
            for (const auto& ghost : bandGen_->ghosts)
            {
                band.low = std::min(band.low, ghost.pitch);
                band.high = std::max(band.high, ghost.pitch);
            }
        }
    }
    for (auto& band : bands)
    {
        if (const auto found = extensions_.find(keyOf(laneId, band.track)); found != extensions_.end())
            band = canvas::extended(band, found->second);
    }

    // The piano roll of a channel: the height of the canvas, on any of the 128
    // pitches, the wheel moving them (as FL's own window); a
    // sampler's too, played off its root.
    if (const auto focus = rollOn(lane); focus.has_value())
    {
        const auto rows = rollRows(lane, otherBands(lane, bands));
        for (auto& band : bands)
        {
            if (band.track != *focus)
                continue;
            band.high =
                std::clamp(roll_->top, domain::Note::lowestPitch + rows - 1, domain::Note::highestPitch);
            band.low = band.high - rows + 1;
        }
    }
    return bands;
}

// A line whose blocks play nothing yet — a pattern made and laid in song
// mode, still empty — gives one band to write in: the channel chosen in the
// rack, else the first. Its first note opens the row;
// without it the line had no band, so no "+ piste" either, and nowhere to
// write.
// The channel chosen in the rack, on a line that holds a block of the pattern
// chosen: its band, before it has a row. The canvas keeps the
// song in PAT, as in FL, so this is where a channel new to a pattern is written,
// as the band of every channel was in the view of the pattern alone.
void CanvasPanel::addChosenBand(domain::LaneId laneId, std::vector<CanvasBand>& bands) const
{
    const auto chosen = selection_.track();
    const auto* pattern = patternEditing::current(state_, selection_);
    if (chosen.isNil() || pattern == nullptr ||
        std::any_of(
            bands.begin(), bands.end(), [chosen](const CanvasBand& band) { return band.track == chosen; }))
        return;
    const auto laid = std::any_of(state_.arrangement().begin(),
                                  state_.arrangement().end(),
                                  [laneId, pattern](const domain::Placement& placement) {
                                      return placement.laneId == laneId && placement.patternId == pattern->id;
                                  });
    if (!laid)
        return;

    // In the order of the rack, like the others.
    const auto rank = [this](domain::TrackId track)
    {
        const auto& tracks = state_.tracks();
        const auto found =
            std::find_if(tracks.begin(),
                         tracks.end(),
                         [track](const domain::Track& candidate) { return candidate.id == track; });
        return std::distance(tracks.begin(), found);
    };
    for (const auto& band : bands_.ofPattern(state_, pattern->id))
    {
        if (band.track != chosen)
            continue;
        const auto at =
            std::find_if(bands.begin(),
                         bands.end(),
                         [&](const CanvasBand& other) { return rank(other.track) > rank(chosen); });
        bands.insert(at, band);
        return;
    }
}

std::vector<CanvasBand> CanvasPanel::emptyLineBand(domain::LaneId laneId) const
{
    const auto& tracks = state_.tracks();
    const auto laid =
        std::find_if(state_.arrangement().begin(),
                     state_.arrangement().end(),
                     [laneId](const domain::Placement& placement) { return placement.laneId == laneId; });
    if (laid == state_.arrangement().end() || tracks.empty())
        return {};

    const auto chosen =
        std::any_of(tracks.begin(),
                    tracks.end(),
                    [this](const domain::Track& track) { return track.id == selection_.track(); })
            ? selection_.track()
            : tracks.front().id;
    for (const auto& band : bands_.ofPattern(state_, laid->patternId))
    {
        if (band.track == chosen)
            return {band};
    }
    return {};
}

std::optional<domain::TrackId> CanvasPanel::rollOn(int lane) const
{
    if (!roll_.has_value() || lane < 0 || lane >= freeLaneCount() || lineId(lane) != roll_->lane ||
        !notesGrabbable())
        return std::nullopt;
    return roll_->track;
}

double CanvasPanel::bandRow(int lane, const CanvasBand& band, int others) const
{
    const auto focus = rollOn(lane);
    if (!focus.has_value())
        return canvasRow();
    // The roll's own height, Ctrl + wheel over its keys: no longer the canvas's row.
    if (band.track == *focus)
        return static_cast<double>(rollRowShown(lane, others));
    // The stack: the line's other channels, a strip each, a click passing it the roll.
    return static_cast<double>(tokens_.integer("metric.canvas.stackStrip")) / std::max(1, band.rows());
}

std::vector<CanvasPanel::BandArea> CanvasPanel::bandAreas(int lane) const
{
    const auto bands = bandsOfLane(lane);
    if (bands.empty())
        return {};

    const auto grid = gridArea();
    const auto strip = velocityStripOf(bands);
    const auto chrome = canvasChrome() + strip + addBandOf(lane, bands);
    const auto height = laneHeightOf(lane);
    const auto rolled = rollOn(lane).has_value();
    const auto fitted = canvas::fittedRow(canvas::rowCount(bands), canvasRow(), chrome, height);

    auto y = static_cast<double>(
        grid.getY() + laneTop(lane) - firstLanePixel() + tokens_.integer("metric.playlist.blockInset") +
        tokens_.integer("metric.playlist.labelHeight") + tokens_.integer("stroke.hairline"));

    const auto focus = rollOn(lane);
    // The stack over the roll, under the block's name: in sight with the roll's top on
    // a small canvas, where the roll's 12 rows at least push what is under it out of the view.
    auto ordered = bands;
    if (focus.has_value())
        std::stable_partition(ordered.begin(),
                              ordered.end(),
                              [&focus](const CanvasBand& band) { return band.track != *focus; });
    std::vector<BandArea> areas;
    const auto pile = rolled ? pileOf(lane, bands) : Pile{};
    const auto others = pile.strips();
    auto piled = 0;
    for (const auto& band : ordered)
    {
        if (rolled && band.track != *focus)
        {
            // The folded stack: the rows it scrolled past have no area, nothing is drawn or written there.
            const auto at = piled++;
            if (at < pile.first || at >= pile.first + pile.shown)
                continue;
        }
        else if (rolled && pile.folded())
            y += static_cast<double>(tokens_.integer("metric.canvas.stackStrip")); // the counter's row
        const auto row = rolled ? bandRow(lane, band, others) : fitted;
        const auto next = y + static_cast<double>(band.rows()) * row;
        const auto top = static_cast<int>(std::lround(y));
        const auto bottom = static_cast<int>(std::lround(next));
        areas.push_back(
            BandArea{band, {grid.getX(), top, grid.getWidth(), std::max(1, bottom - top)}, row, {}});
        y = next;
        if (strip > 0 && band.track == selection_.track())
        {
            areas.back().velocity = {grid.getX(), bottom, grid.getWidth(), strip};
            y += static_cast<double>(strip);
        }
    }
    return areas;
}

void CanvasPanel::contentChanged()
{
    static_cast<void>(bands_.refresh(state_));
    ++version_;

    // A channel or a line an undo took away folds its piano roll.
    // In the big window nothing is left to
    // show: it goes on the next turn of the messages, with nothing to hand back.
    if (roll_.has_value() &&
        (state_.findTrack(roll_->track) == nullptr || !state_.laneIndex(roll_->lane).ok()))
    {
        roll_.reset();
        resized();
        if (inWindow_)
            rollWindow_.attach();
    }
    refitColumn(); // a longer song, a narrower fit: the notes may no longer be grabbable

    // A note an undo took away is no longer picked.
    const auto exists = [this](domain::ClipId clip, domain::NoteId note)
    {
        for (const auto& pattern : state_.patterns())
        {
            for (const auto& row : pattern.clips)
            {
                if (row.id != clip)
                    continue;
                return std::any_of(row.notes.begin(),
                                   row.notes.end(),
                                   [note](const domain::Note& candidate) { return candidate.id == note; });
            }
        }
        return false;
    };
    pickedNotes_.erase(std::remove_if(pickedNotes_.begin(),
                                      pickedNotes_.end(),
                                      [&](const PickedNote& picked)
                                      { return !exists(picked.clip, picked.note); }),
                       pickedNotes_.end());

    if (!hoveredPlacement_.isNil() && !shownPlacement(hoveredPlacement_).has_value())
        hover(std::nullopt);
}

// A command run in the same call as the hand — a script, a verification — has
// not been heard yet: the bands follow the project before the hand is read.
void CanvasPanel::catchUp()
{
    if (project_.revision() == handledRevision_)
        return;
    handledRevision_ = project_.revision();
    static_cast<void>(previews_.refresh(state_));
    colours_.refresh(state_);
    contentChanged();
    updateScrollBars();
    repaint();
}

// --- what is under the hand ------------------------------------------------------

juce::Rectangle<int> CanvasPanel::noteRect(const BandArea& band,
                                           double blockStart,
                                           double patternLength,
                                           const domain::Note& note) const
{
    const auto end = std::min(note.startBeats + note.lengthBeats, patternLength);
    const auto left = xForBeat(blockStart + note.startBeats);
    const auto right = xForBeat(blockStart + end);
    const auto fromTop = static_cast<double>(band.band.high - note.pitch);
    const auto top = band.area.getY() + static_cast<int>(std::lround(fromTop * band.row));
    const auto bottom = band.area.getY() + static_cast<int>(std::lround((fromTop + 1.0) * band.row));
    return {left, top, std::max(1, right - left), std::max(1, bottom - top)};
}

int CanvasPanel::pitchAt(const BandArea& band, int y) const
{
    const auto rows = static_cast<int>(std::floor(static_cast<double>(y - band.area.getY()) / band.row));
    return std::clamp(band.band.high - rows, band.band.low, band.band.high);
}

bool CanvasPanel::isPickedNote(domain::NoteId note) const
{
    return std::any_of(pickedNotes_.begin(),
                       pickedNotes_.end(),
                       [note](const PickedNote& picked) { return picked.note == note; });
}

std::optional<CanvasPanel::NoteSpot> CanvasPanel::spotAt(juce::Point<int> point) const
{
    if (!notesGrabbable() || !gridArea().contains(point))
        return std::nullopt;

    const auto lane = laneAtY(point.getY());
    if (lane < 0 || lane >= freeLaneCount())
        return std::nullopt;

    const auto hit = itemAt(point);
    if (hit.has_value() && hit->audio)
        return std::nullopt;

    // In the unfolded piano roll, past the end of a block and before the next
    // one of its line: the hand writes on in its pattern, which follows
    // (as FL). Elsewhere an empty place stays the line's.
    std::optional<domain::Placement> placement;
    if (hit.has_value())
        placement = shownPlacement(domain::PlacementId::parse(hit->id).value());
    else if (rollOn(lane).has_value())
    {
        const auto beats = beatAtX(point.getX());
        for (const auto& candidate : state_.arrangement())
        {
            if (candidate.laneId != lineId(lane) || candidate.startBeats > beats ||
                (placement.has_value() && placement->startBeats > candidate.startBeats))
                continue;
            placement = candidate;
        }
        if (placement.has_value() && beats - originOf(*placement) >= roomOf(*placement))
            placement.reset();
    }
    const auto* pattern = placement.has_value() ? state_.findPattern(placement->patternId) : nullptr;
    if (pattern == nullptr)
        return std::nullopt;

    // The name strip is the block's: it moves, selects and frames it.
    if (hit.has_value() && point.getY() < bounds(*hit).getY() +
                                              tokens_.integer("metric.playlist.labelHeight") +
                                              tokens_.integer("stroke.hairline"))
        return std::nullopt;

    for (const auto& area : bandAreas(lane))
    {
        if (point.getY() < area.area.getY() || point.getY() >= area.area.getBottom())
            continue;

        // A track the pattern has no row for: writing there opens the row.
        const auto* clip = pattern->findClipForTrack(area.band.track);

        NoteSpot spot{};
        spot.placement = placement->id;
        spot.pattern = pattern->id;
        spot.clip = clip != nullptr ? clip->id : domain::ClipId{};
        spot.lane = lane;
        // A cut block shows and writes only the part it keeps of its
        // pattern: its notes sit where they sound, from the pattern's origin.
        spot.blockStart = originOf(*placement);
        spot.patternLength = roomOf(*placement);
        spot.beats = beatAtX(point.getX()) - spot.blockStart;
        spot.band = area;
        if (spot.beats < placement->offsetBeats || spot.beats >= spot.patternLength)
            return std::nullopt;

        if (const auto* row = bands_.notes(pattern->id, area.band.track); row != nullptr)
        {
            const auto [first, last] = row->within(spot.beats, spot.beats + stepBeats);
            for (auto index = first; index < last; ++index)
            {
                const auto& note = row->notes[index];
                const auto rect = noteRect(area, spot.blockStart, spot.patternLength, note);
                if (!rect.contains(point))
                    continue;
                spot.note = note;
                // The short note keeps its body for a drag, as the narrow block does.
                const auto grip = std::min(tokens_.integer("metric.canvas.resizeGrip"), rect.getWidth() / 3);
                spot.grip = point.getX() >= rect.getRight() - grip;
            }
        }

        if (!spot.note.has_value())
        {
            // The edges that stretch a band never take more than a quarter
            // of a row: at the scale of notes a one-row band (a sampler) or
            // the bottom row of an empty one is written in, not stretched.
            const auto handle =
                std::min(tokens_.integer("metric.canvas.bandHandle"), static_cast<int>(area.row / 4.0));
            if (point.getY() - area.area.getY() < handle)
                spot.edge = 1;
            else if (area.area.getBottom() - point.getY() <= handle)
                spot.edge = -1;
        }
        return spot;
    }
    return std::nullopt;
}

std::optional<juce::Rectangle<int>> CanvasPanel::noteBoundsIn(domain::PlacementId placementId,
                                                              domain::NoteId noteId) const
{
    const auto placement = shownPlacement(placementId);
    const auto* pattern = placement.has_value() ? state_.findPattern(placement->patternId) : nullptr;
    if (pattern == nullptr)
        return std::nullopt;
    const auto lane = shownLaneIndex(placement->laneId);
    if (!lane)
        return std::nullopt;

    for (const auto& area : bandAreas(static_cast<int>(lane.value())))
    {
        const auto* clip = pattern->findClipForTrack(area.band.track);
        if (clip == nullptr)
            continue;
        for (const auto& note : clip->notes)
        {
            if (note.id == noteId)
                return noteRect(area, originOf(*placement), pattern->lengthBeats, note);
        }
    }
    return std::nullopt;
}

std::optional<juce::Point<int>> CanvasPanel::notePointIn(domain::PlacementId placementId,
                                                         domain::TrackId track,
                                                         double beats,
                                                         int pitch) const
{
    const auto placement = shownPlacement(placementId);
    if (!placement.has_value())
        return std::nullopt;
    const auto lane = shownLaneIndex(placement->laneId);
    if (!lane)
        return std::nullopt;

    for (const auto& area : bandAreas(static_cast<int>(lane.value())))
    {
        if (area.band.track != track || pitch < area.band.low || pitch > area.band.high)
            continue;
        const auto y =
            area.area.getY() +
            static_cast<int>(std::lround((static_cast<double>(area.band.high - pitch) + 0.5) * area.row));
        const auto x = xForBeat(originOf(*placement) + beats + stepBeats / 2.0);
        return juce::Point<int>{x, y};
    }
    return std::nullopt;
}

std::optional<juce::Rectangle<int>> CanvasPanel::bandIn(domain::PlacementId placementId,
                                                        domain::TrackId track) const
{
    const auto placement = shownPlacement(placementId);
    const auto lane = placement.has_value() ? shownLaneIndex(placement->laneId) : std::nullopt;
    if (!lane.has_value())
        return std::nullopt;
    for (const auto& area : bandAreas(*lane))
        if (area.band.track == track)
            return area.area.withLeft(xForBeat(placement->startBeats))
                .withRight(xForBeat(placement->startBeats + state_.playedLength(*placement)));
    return std::nullopt;
}

// --- painting ------------------------------------------------------------------

void CanvasPanel::paintCanvasBlock(juce::Graphics& g,
                                   const domain::Placement& placement,
                                   const domain::Pattern& pattern,
                                   juce::Rectangle<int> block,
                                   int lane,
                                   juce::Rectangle<int> grid) const
{
    const auto hairline = tokens_.integer("stroke.hairline");
    auto inside = block;
    inside.removeFromTop(tokens_.integer("metric.playlist.labelHeight") + hairline);
    const auto content = inside.getIntersection(grid);
    const auto areas = bandAreas(lane);

    if (!content.isEmpty() && !areas.empty())
    {
        // Under a pixel a row is a smear: the picture says more there. The strips of the stack
        // are, beside the roll: the roll decides.
        if (std::none_of(areas.begin(), areas.end(), [](const BandArea& area) { return area.row >= 1.0; }))
        {
            if (const auto* preview = previews_.find(pattern.id); preview != nullptr)
                paintPreview(g, *preview, inside.reduced(tokens_.integer("space.xs"), 0));
        }
        else
        {
            const auto near = static_cast<float>(canvas::approach(canvasRow(), canvasScale()));
            const auto* shown = patternEditing::current(state_, selection_);
            const auto lit = shown != nullptr && shown->id == pattern.id;

            // Every block of a pattern on a line looks the same at a zoom: it
            // is drawn once into an image and laid as many times as it is
            // laid. The image goes when the content changes, or the size;
            // never when the view only moves.
            const auto pixels = static_cast<std::int64_t>(inside.getWidth()) * inside.getHeight();
            if (pixels <= canvasImagePixels)
            {
                g.drawImageAt(canvasBlockImage(placement, pattern, inside, areas, near, lit),
                              inside.getX(),
                              inside.getY());
            }
            else
            {
                g.saveState();
                g.reduceClipRegion(content);
                renderCanvasBlock(g, placement, pattern, inside, content, areas, near, lit);
                g.restoreState();
            }

            // A stroke being drawn: the stems as the hand puts them, over the
            // picture, in every block of the pattern.
            if (velocityStroke_.has_value() && velocityStroke_->pattern == pattern.id)
            {
                for (const auto& area : areas)
                {
                    if (!area.velocity.isEmpty())
                        paintVelocityStrip(g, placement, pattern, area, content, true);
                }
            }

            paintAddBand(g, lane, block, content);

            // The zone of a generation, and its grey notes.
            paintBandGeneration(g, placement, pattern, areas, content);

            // A take being recorded, its notes not in the project yet.
            paintTake(g, placement, pattern, areas, content);

            // A stroke of the step brush, not sent until the hand lets go.
            paintBrush(g, placement, pattern, areas, content);

            // What the hand picked or points at, over the picture. The block the hand drags in lets its
            // notes pass its end: the pattern and the block catch up with them only at the lift.
            g.saveState();
            const auto dragHere = noteDrag_.has_value() && noteDrag_->placement == placement.id;
            g.reduceClipRegion(dragHere ? content.withRight(grid.getRight()) : content);
            for (const auto& area : areas)
            {
                const auto* clip = pattern.findClipForTrack(area.band.track);
                if (clip == nullptr)
                    continue;
                for (const auto& note : clip->notes)
                {
                    const auto picked = isPickedNote(note.id);
                    const auto pointed = note.id == hoveredNote_ && placement.id == hoveredPlacement_;
                    if (!picked && !pointed)
                        continue;
                    // Held by the hand with others: where it will land.
                    const auto drawn = heldNote(note);
                    const auto rect =
                        noteRect(area,
                                 originOf(placement),
                                 dragHere && draggedByHand(note.id)
                                     ? std::max(pattern.lengthBeats, drawn.startBeats + drawn.lengthBeats)
                                     : pattern.lengthBeats,
                                 drawn);
                    // Picked: filled, as the piano roll fills them; an
                    // outline alone is lost on a lit block. In the unfolded
                    // roll, a thick edge too, while
                    // the band is drawn as a roll: zoomed out, the choice stays
                    // and only its drawing is the plain one.
                    if (picked)
                    {
                        g.setColour(tokens_.colour("color.note.selected"));
                        if (roll_.has_value() && roll_->lane == placement.laneId &&
                            roll_->track == area.band.track && notesGrabbable())
                        {
                            const auto radius =
                                static_cast<float>(tokens_.integer("metric.canvas.noteRadius"));
                            g.fillRoundedRectangle(rect.toFloat(), radius);
                            g.setColour(tokens_.colour("color.accent.primary").darker());
                            g.drawRoundedRectangle(
                                rect.toFloat().reduced(
                                    static_cast<float>(tokens_.integer("stroke.hairline")) / 2.0f),
                                radius,
                                static_cast<float>(tokens_.integer("metric.canvas.noteSelectedStroke")));
                        }
                        else
                            g.fillRect(rect);
                    }
                    if (pointed)
                    {
                        g.setColour(tokens_.colour("color.accent.live"));
                        g.drawRect(rect, hairline);
                    }
                }
            }
            g.restoreState();
        }
    }

    // The same pattern, elsewhere: it changes with the one under the hand.
    if (!hoveredPattern_.isNil() && pattern.id == hoveredPattern_)
    {
        const auto radius = tokens_.number("radius.sm");
        if (placement.id != hoveredPlacement_)
        {
            g.setColour(tokens_.colour("color.state.selected"));
            g.fillRoundedRectangle(block.toFloat(), radius);
            g.setColour(tokens_.colour("color.accent.primary"));
            g.drawRoundedRectangle(block.toFloat(), radius, static_cast<float>(hairline * 2));
        }
        else
        {
            const auto count =
                std::count_if(state_.arrangement().begin(),
                              state_.arrangement().end(),
                              [&](const domain::Placement& other) { return other.patternId == pattern.id; });
            if (count > 1)
            {
                g.setColour(tokens_.colour("color.note.label"));
                // rule 9: inside a grid row
                g.setFont(lookAndFeel_.typography().sans("font.size.micro", "font.weight.regular"));
                g.drawText(juce::String::fromUTF8(u8"×") + juce::String{static_cast<int>(count)},
                           block.reduced(tokens_.integer("space.xs"), 0)
                               .removeFromTop(tokens_.integer("metric.playlist.labelHeight") + hairline),
                           juce::Justification::centredRight,
                           false);
            }
        }
    }
}

const juce::Image& CanvasPanel::canvasBlockImage(const domain::Placement& placement,
                                                 const domain::Pattern& pattern,
                                                 juce::Rectangle<int> inside,
                                                 const std::vector<BandArea>& areas,
                                                 float near,
                                                 bool lit) const
{
    if (imagesVersion_ != version_)
    {
        // While the hand holds notes, only they change, and they are drawn
        // over the picture: the pictures, made without them, stay
        // (a drag at the scale of notes redrew a block of
        // 1 441 by 1 176 pixels at each step, 7 ms).
        if (!noteDrag_.has_value())
            blockImages_.clear();
        imagesVersion_ = version_;
    }

    // A zoom gliding through its steps would draw an image per step: the
    // fade is kept to sixteen shades.
    const auto shade = static_cast<int>(std::lround(near * 16.0f));
    const auto key = pattern.id.toString() + (ghostsShown_ ? "|g|" : "|") + placement.laneId.toString() +
                     "|" + std::to_string(inside.getWidth()) + "x" + std::to_string(inside.getHeight()) +
                     "|" + std::to_string(shade) + (lit ? "|lit" : "") + "|" + std::to_string(beatWidth()) +
                     "|" + std::to_string(placement.offsetBeats) +
                     (noteDrag_.has_value() ? (noteDrag_->copy ? "|copy" : "|held") : "");
    if (const auto found = blockImages_.find(key); found != blockImages_.end())
        return found->second;

    // Too many zooms kept: start again rather than grow without end.
    if (blockImages_.size() >= canvasImageCount)
        blockImages_.clear();

    juce::Image image{
        juce::Image::ARGB, std::max(1, inside.getWidth()), std::max(1, inside.getHeight()), true};
    // On the graphics card only: JUCE otherwise copies an
    // image drawn there back to memory when its Graphics ends, a copy that
    // waits for the card — 450 ms with the display off, at the start of each
    // play. Kept nowhere else, it is drawn again if the card is lost.
    if (auto* backup =
            image.getPixelData() != nullptr ? image.getPixelData()->getBackupExtensions() : nullptr)
        backup->setBackupEnabled(false);
    {
        juce::Graphics drawn{image};
        drawn.setOrigin(-inside.getPosition());
        renderCanvasBlock(
            drawn, placement, pattern, inside, inside, areas, static_cast<float>(shade) / 16.0f, lit);
    }
    ++imageBuilds_;
    return blockImages_.emplace(key, std::move(image)).first->second;
}

void CanvasPanel::renderCanvasBlock(juce::Graphics& g,
                                    const domain::Placement& placement,
                                    const domain::Pattern& pattern,
                                    juce::Rectangle<int> inside,
                                    juce::Rectangle<int> content,
                                    const std::vector<BandArea>& areas,
                                    float near,
                                    bool lit) const
{
    const auto hairline = tokens_.integer("stroke.hairline");

    // The block becomes a piano roll: its colour gives way to the grid's as
    // the zoom nears the notes.
    g.setColour(patternColour(pattern, lit).interpolatedWith(tokens_.colour("color.grid.rowWhite"), near));
    g.fillRect(content);

    const auto from = beatAtX(content.getX()) - originOf(placement);
    const auto to = beatAtX(content.getRight()) - originOf(placement);
    const auto noteColour =
        tokens_.colour("color.preview.note").interpolatedWith(tokens_.colour("color.note.fill"), near);
    juce::ignoreUnused(inside);

    for (const auto& area : areas)
    {
        const auto band =
            area.area.withX(content.getX()).withWidth(content.getWidth()).getIntersection(content);
        if (band.isEmpty())
            continue;

        if (near > 0.0f && area.row >= tokens_.number("metric.canvas.rowShadeMin"))
        {
            g.setColour(tokens_.colour("color.grid.rowBlack").withMultipliedAlpha(near));
            for (auto pitch = area.band.low; pitch <= area.band.high; ++pitch)
            {
                if (!isBlackKey(pitch))
                    continue;
                const auto fromTop = static_cast<double>(area.band.high - pitch);
                const auto top = area.area.getY() + static_cast<int>(std::lround(fromTop * area.row));
                const auto bottom =
                    area.area.getY() + static_cast<int>(std::lround((fromTop + 1.0) * area.row));
                g.fillRect(band.getX(), top, band.getWidth(), bottom - top);
            }
        }

        // The scale the unfolded roll lights, under everything that follows; not
        // once the zoom no longer shows the roll (rollOn's own condition).
        if (roll_.has_value() && roll_->lane == placement.laneId && roll_->track == area.band.track &&
            notesGrabbable())
            if (const auto scale = effectiveScale(); scale.has_value())
                paintScaleRows(g, area, band, *scale);

        // The lines of the magnet in the unfolded roll, when it is finer than a sixteenth or in triplets,
        // doubled until they do not crowd; the sixteenth everywhere else.
        auto lineStep = stepBeats;
        const auto chosen = magnet::choiceOf(rollMagnet_, magnet::rollDefault).beats;
        if (chosen > 0.0 && chosen < 0.5 && roll_.has_value() && roll_->lane == placement.laneId &&
            roll_->track == area.band.track && notesGrabbable())
        {
            lineStep = chosen;
            while (lineStep < stepBeats &&
                   beatWidth() * lineStep < tokens_.number("metric.canvas.stepLineMin"))
                lineStep *= 2.0;
        }
        if (near > 0.0f && beatWidth() * lineStep >= tokens_.number("metric.canvas.stepLineMin"))
        {
            const auto first = static_cast<int>(std::floor(std::max(0.0, from) / lineStep));
            const auto last = static_cast<int>(std::ceil(to / lineStep));
            const auto perBar = std::max(1L, std::lround(barBeats() / lineStep));
            const auto perBeat = std::max(1L, std::lround(1.0 / lineStep));
            for (auto step = first; step <= last; ++step)
            {
                // As FL: the bars read, the beats less, the steps fade; laid over the
                // rows, so a step reads alike on a white row and a black one.
                const auto* line = step % perBar == 0    ? "color.roll.gridBar"
                                   : step % perBeat == 0 ? "color.roll.gridBeat"
                                                         : "color.roll.gridStep";
                g.setColour(tokens_.colour(line).withMultipliedAlpha(near));
                g.fillRect(
                    xForBeat(originOf(placement) + step * lineStep), band.getY(), hairline, band.getHeight());
            }
        }

        g.setColour(tokens_.colour("color.border.hairline"));
        g.fillRect(band.getX(), area.area.getBottom() - hairline, band.getWidth(), hairline);

        // The unfolded roll shows the pattern's other channels in grey under
        // its own notes, as FL's ghost notes; not once the zoom no
        // longer shows the roll.
        const auto rolled = roll_.has_value() && roll_->lane == placement.laneId &&
                            roll_->track == area.band.track && notesGrabbable();
        if (rolled && ghostsShown_)
        {
            // An outline, no fill: under the notes
            // of the channel, never mistaken for them.
            g.setColour(tokens_.colour("color.note.ghost"));
            const auto radius = static_cast<float>(tokens_.integer("metric.canvas.noteRadius"));
            for (const auto& clip : pattern.clips)
            {
                if (clip.trackId == area.band.track)
                    continue;
                for (const auto& note : clip.notes)
                {
                    if (note.pitch >= area.band.low && note.pitch <= area.band.high &&
                        note.startBeats < pattern.lengthBeats)
                        g.drawRoundedRectangle(
                            noteRect(area, originOf(placement), pattern.lengthBeats, note)
                                .toFloat()
                                .reduced(static_cast<float>(tokens_.integer("stroke.hairline")) / 2.0f),
                            radius,
                            static_cast<float>(hairline));
                }
            }
        }

        const auto* row = bands_.notes(pattern.id, area.band.track);
        if (row == nullptr)
            continue;

        // A block longer than its pattern shows it again on each turn, a line
        // where each turn begins.
        const auto turns = pattern.lengthBeats > 0.0 && placement.repeats
                               ? std::max(1, static_cast<int>(std::ceil(to / pattern.lengthBeats - 1e-9)))
                               : 1;
        for (int turn = 0; turn < turns; ++turn)
        {
            const auto shift = turn * pattern.lengthBeats;
            if (turn > 0)
            {
                g.setColour(tokens_.colour("color.grid.beat"));
                g.fillRect(
                    xForBeat(originOf(placement) + shift), band.getY(), hairline * 2, band.getHeight());
            }
            const auto [firstNote, lastNote] = row->within(std::max(0.0, from - shift), to - shift);
            for (auto index = firstNote; index < lastNote; ++index)
            {
                const auto& note = row->notes[index];
                if (note.pitch < area.band.low || note.pitch > area.band.high ||
                    note.startBeats >= pattern.lengthBeats || heldByHand(note.id))
                    continue;
                const auto rect = noteRect(area, originOf(placement) + shift, pattern.lengthBeats, note);
                if (rolled)
                {
                    paintRollNote(g, rect, trackColour(area.band.track, true), note);
                    continue;
                }
                // Softer notes are paler, as in the piano roll.
                const auto amount =
                    static_cast<float>(note.velocity - domain::Note::lowestVelocity) /
                    static_cast<float>(domain::Note::highestVelocity - domain::Note::lowestVelocity);
                g.setColour(noteColour.withMultipliedAlpha(0.45f + 0.55f * amount));
                g.fillRect(rect);
            }
        }

        if (!area.velocity.isEmpty())
            paintVelocityStrip(g, placement, pattern, area, content, false);
    }
}

void CanvasPanel::paintTake(juce::Graphics& g,
                            const domain::Placement& placement,
                            const domain::Pattern& pattern,
                            const std::vector<BandArea>& areas,
                            juce::Rectangle<int> content) const
{
    // In pattern mode the take is written into the auditioned pattern: drawn
    // in each of its blocks. In song mode it becomes a pattern of its own at
    // the end, which no block shows yet: the transport counts its notes.
    if (live_.recording() != LiveHost::Recording::recording || live_.takeInSong() ||
        live_.takePattern() != pattern.id)
        return;

    g.saveState();
    g.reduceClipRegion(content);
    for (const auto& played : live_.takeNotes())
    {
        for (const auto& area : areas)
        {
            if (area.band.track != played.track || played.pitch < area.band.low ||
                played.pitch > area.band.high)
                continue;
            domain::Note shown{};
            shown.pitch = played.pitch;
            shown.startBeats = played.startBeats;
            shown.lengthBeats = played.lengthBeats;
            const auto rect = noteRect(area, originOf(placement), pattern.lengthBeats, shown);
            // In outline, today's red.
            g.setColour(tokens_.colour("color.note.takeOutline"));
            g.drawRect(rect, tokens_.integer("metric.canvas.noteSelectedStroke"));
        }
    }
    g.restoreState();
}

void CanvasPanel::paintBandNames(juce::Graphics& g,
                                 int lane,
                                 juce::Rectangle<int> name,
                                 const juce::String& title) const
{
    const auto hairline = tokens_.integer("stroke.hairline");
    const auto tallEnough = tokens_.integer("metric.playlist.labelHeight");
    g.setFont(lookAndFeel_.typography().sans("font.size.caption", "font.weight.regular"));

    const auto areas = bandAreas(lane);
    for (const auto& area : areas)
    {
        const auto row =
            juce::Rectangle<int>{name.getX(), area.area.getY(), name.getWidth(), area.area.getHeight()};
        g.setColour(tokens_.colour("color.border.hairline"));
        g.fillRect(
            row.getX() + tokens_.integer("space.sm"), row.getBottom() - hairline, row.getWidth(), hairline);

        const auto rolled = rollOn(lane) == area.band.track;
        if (rolled)
            paintRollKeys(g, area);

        // The roll's own channel is named in the row of tools (« Lead ▾ »): its column is its keys.
        const auto* track = state_.findTrack(area.band.track);
        if (rolled)
        {
            // The folded stack's counter, between its rows and the roll: the channels out of sight.
            if (const auto counter = pileCounterArea(lane); !counter.isEmpty())
            {
                const auto hidden = pileOf(lane, bandsOfLane(lane));
                g.setColour(tokens_.colour("color.text.secondary"));
                g.drawText("+" + juce::String{hidden.count - hidden.shown},
                           counter.withWidth(name.getWidth()).reduced(tokens_.integer("space.sm"), 0),
                           juce::Justification::centredLeft,
                           true);
            }
        }
        if (track == nullptr || rolled || row.getHeight() < tallEnough)
            continue;
        // A line's one channel of its name is said once (« 808 », not « 808 » over « 808 »).
        const auto said = juce::String::fromUTF8(track->name.c_str());
        if (areas.size() == 1 && said == title)
            continue;
        g.setColour(tokens_.colour("color.text.tertiary"));
        g.drawText(said,
                   row.reduced(tokens_.integer("space.sm"), 0).withTrimmedLeft(tokens_.integer("space.sm")),
                   juce::Justification::centredLeft,
                   true);
    }
}

// --- the hand ------------------------------------------------------------------

juce::MouseCursor CanvasPanel::handCursor(const std::optional<NoteSpot>& spot, juce::Point<int> at) const
{
    // Drawn as the « Doux » icons, the hotspot on their grid of 16.
    const auto drawn = [this](Icon icon, float x, float y) { return iconCursor(tokens_, icon, {x, y}); };
    if (spot.has_value() && spot->grip)
        return drawn(Icon::resizeAcross, 8.0f, 8.0f);
    if (spot.has_value() && spot->edge != 0)
        return drawn(Icon::resizeUpDown, 8.0f, 8.0f);
    if (!gridArea().contains(at))
        return juce::MouseCursor::NormalCursor;
    const auto onNote = spot.has_value() && spot->note.has_value();
    if (juce::ModifierKeys::currentModifiers.isAltDown() && !onNote)
        return drawn(Icon::zone, 5.0f, 5.0f);
    if (onNote)
        return drawn(Icon::grab, 8.4f, 8.0f);
    if (spot.has_value() && rollOn(spot->lane) == spot->band.band.track)
        return drawn(Icon::pencil, 2.8f, 13.2f); // the roll's void: a click writes
    switch (tool_)
    {
    case Tool::paint:
        return drawn(Icon::brush, 1.9f, 13.0f);
    case Tool::slice:
        return drawn(Icon::scissors, 8.0f, 6.4f);
    case Tool::select:
        return drawn(Icon::select, 2.5f, 3.5f);
    case Tool::draw:
        break;
    }
    return itemAt(at).has_value() ? drawn(Icon::grab, 8.4f, 8.0f) : drawn(Icon::pencil, 2.8f, 13.2f);
}

void CanvasPanel::hover(std::optional<NoteSpot> spot)
{
    const auto pattern = spot.has_value() ? spot->pattern : domain::PatternId{};
    const auto placement = spot.has_value() ? spot->placement : domain::PlacementId{};
    const auto note = spot.has_value() && spot->note.has_value() ? spot->note->id : domain::NoteId{};

    setMouseCursor(handCursor(spot, pointer_));

    if (pattern == hoveredPattern_ && placement == hoveredPlacement_ && note == hoveredNote_)
        return;
    hoveredPattern_ = pattern;
    hoveredPlacement_ = placement;
    hoveredNote_ = note;
    repaint();
}

void CanvasPanel::updateHoverKey(juce::Point<int> at)
{
    std::optional<int> over;
    if (!heldKey_.has_value())
    {
        if (const auto area = rollKeysAt(at); area.has_value())
            over = pitchAt(*area, at.getY());
    }
    if (over != hoverKey_)
    {
        hoverKey_ = over;
        repaint(keysRepaintArea());
    }
}

void CanvasPanel::mouseMove(const juce::MouseEvent& event)
{
    pointer_ = event.getPosition();
    if (roll_.has_value() || hoverKey_.has_value())
        updateHoverKey(event.getPosition());
    // Only while there are sections to show: tracked always, it made the
    // menu steps of --verify-gestes fail (cause not found).
    if (!referenceSections_.empty())
    {
        if (const auto over = rulerArea().contains(pointer_); over != rulerHovered_)
        {
            rulerHovered_ = over;
            repaint(rulerArea());
        }
    }
    if (noteDrag_.has_value() || edgeDrag_.has_value() || pan_.has_value())
        return;
    catchUp();
    hover(spotAt(event.getPosition()));

    // A block's edge says it can be pulled; the cut says where it falls.
    const auto edge = edgeAt(event.getPosition());
    const auto under = itemAt(event.getPosition());
    const auto cutting = tool_ == Tool::slice && under.has_value() && !under->audio &&
                         gridArea().contains(event.getPosition());
    if (edge.has_value() || cutting)
    {
        setMouseCursor(edge.has_value() ? iconCursor(tokens_, Icon::resizeAcross, {8.0f, 8.0f})
                                        : iconCursor(tokens_, Icon::scissors, {8.0f, 6.4f}));
        toolCursor_ = true;
    }
    else if (rowGripArea().contains(event.getPosition()))
    {
        setMouseCursor(iconCursor(tokens_, Icon::resizeUpDown, {8.0f, 8.0f}));
        toolCursor_ = true;
    }
    else if (toolCursor_)
    {
        setMouseCursor(handCursor(spotAt(event.getPosition()), event.getPosition()));
        toolCursor_ = false;
    }
}

void CanvasPanel::mouseExit(const juce::MouseEvent& event)
{
    juce::ignoreUnused(event);
    if (hoverKey_.has_value())
    {
        hoverKey_.reset();
        repaint(keysRepaintArea());
    }
    if (rulerHovered_ && !referenceSections_.empty())
    {
        rulerHovered_ = false;
        repaint(rulerArea());
    }
    if (!noteDrag_.has_value())
        hover(std::nullopt);
}

bool CanvasPanel::canvasMouseDown(const juce::MouseEvent& event)
{
    catchUp();
    // Alt on a note frees it from the magnet; anywhere else, the zone or a menu.
    if (event.mods.isAltDown())
    {
        const auto under = spotAt(event.getPosition());
        if (event.mods.isRightButtonDown() || !under.has_value() || !under->note.has_value())
            return false;
    }
    closeVelocityWheel();
    // The counter of the folded stack (« +19 »): a click shows the rows after those in sight, the first
    // ones again after the last.
    if (const auto counter = pileCounter(); counter.contains(event.getPosition()))
    {
        const auto first = pileFirst_;
        scrollPile(pileRowsShown());
        if (pileFirst_ == first && first != 0)
            scrollPile(-first);
        return true;
    }
    if (addBandMouseDown(event))
        return true;
    if (bandRangeMouseDown(event) || velocityMouseDown(event))
        return true;
    const auto spot = spotAt(event.getPosition());
    if (!spot.has_value())
        return false;

    // The stack: a click in the
    // row of another channel of the unfolded roll's line writes a hit for it, a right click takes it back,
    // a drag goes on; the double-click passes it the roll and takes the hit back. The roll's channel stays
    // the one chosen: its velocities do not move under the row.
    if (inPile(*spot) && !event.mods.isAnyModifierKeyDown())
    {
        if (event.getNumberOfClicks() > 1)
            return true;
        selection_.selectPattern(spot->pattern);
        startBrush(*spot, event.getPosition(), event.mods.isRightButtonDown());
        return true;
    }

    // A choice the click lets go, below, before the blocks' is let go here.
    const auto letGo = choosing();

    // Touching a note chooses its pattern and its channel, as a click in the
    // rack would: the rack and the piano roll follow.
    selection_.selectPattern(spot->pattern);
    // A step written in a sampler's row does not choose its channel (FL's step sequencer): its
    // velocities would open under the row and move the rows under the hand.
    if (!brushes(*spot) || spot->note.has_value())
        selection_.selectTrack(spot->band.band.track);
    selected_.clear();

    if (event.mods.isRightButtonDown())
    {
        if (brushes(*spot))
        {
            startBrush(*spot, event.getPosition(), true);
            return true;
        }
        if (spot->note.has_value())
        {
            std::vector<std::unique_ptr<domain::Command>> commands;
            commands.push_back(std::make_unique<domain::RemoveNote>(spot->clip, spot->note->id));
            static_cast<void>(executeNotes(std::move(commands), tr("retirer une note")));
        }
        return true;
    }

    if (spot->edge != 0 && !spot->note.has_value())
    {
        const auto laneId = lineId(spot->lane);
        EdgeDrag drag{};
        drag.key = keyOf(laneId, spot->band.band.track);
        drag.top = spot->edge > 0;
        drag.grabY = event.getPosition().getY();
        if (const auto found = extensions_.find(drag.key); found != extensions_.end())
            drag.start = found->second;
        drag.row = spot->band.row;
        edgeDrag_ = drag;
        return true;
    }

    if (event.mods.isCtrlDown())
    {
        forgetHand();
        if (spot->note.has_value())
        {
            const auto id = spot->note->id;
            if (isPickedNote(id))
                pickedNotes_.erase(std::remove_if(pickedNotes_.begin(),
                                                  pickedNotes_.end(),
                                                  [id](const PickedNote& picked)
                                                  { return picked.note == id; }),
                                   pickedNotes_.end());
            else
                pickedNotes_.push_back({spot->placement, spot->clip, id});
            repaint();
            return true;
        }

        // Ctrl on the grid of a block, where no note is: a band that
        // catches notes, across blocks and lines.
        bandPicksNotes_ = true;
        bandStart_ = event.getPosition();
        band_ = juce::Rectangle<int>{bandStart_, bandStart_};
        if (!event.mods.isShiftDown())
            pickedNotes_.clear();
        repaint();
        return true;
    }

    if (spot->note.has_value())
    {
        if (!isPickedNote(spot->note->id))
        {
            pickedNotes_ = {{spot->placement, spot->clip, spot->note->id}};
            handNote_ = spot->note->id;
        }

        NoteDrag drag{};
        drag.clip = spot->clip;
        drag.note = spot->note->id;
        drag.placement = spot->placement;
        drag.lane = spot->lane;
        drag.track = spot->band.band.track;
        drag.grabOffset = spot->beats - spot->note->startBeats;
        drag.patternLength = spot->patternLength;
        drag.moveRoom = stepRoomOf(spot->pattern, spot->note->startBeats);
        drag.resize = spot->grip;
        // Maj + drag: the notes stay, their copies follow the hand, written
        // in one group when it lets go, as a group of notes moves.
        drag.copy = event.mods.isShiftDown() && !drag.resize;
        // Plain char and not u8: a gesture label is a std::string_view for
        // the domain, which carries UTF-8 bytes and never decodes them.
        drag.gesture = bus_.beginGesture(drag.resize ? tr("allonger une note") : tr("déplacer une note"));
        drag.grabbedStart = spot->note->startBeats;
        drag.grabbedPitch = spot->note->pitch;
        drag.grabbedLength = spot->note->lengthBeats;
        noteLength_ = spot->note->lengthBeats;
        if (pickedNotes_.size() > 1 || drag.copy)
        {
            for (const auto& one : pickedNotes_)
            {
                const auto* clip = state_.findClip(one.clip);
                const auto shown = shownPlacement(one.placement);
                const auto* pattern = shown.has_value() ? state_.findPattern(shown->patternId) : nullptr;
                if (clip == nullptr || pattern == nullptr)
                    continue;
                const auto note = std::find_if(clip->notes.begin(),
                                               clip->notes.end(),
                                               [&one](const domain::Note& n) { return n.id == one.note; });
                if (note != clip->notes.end())
                    drag.held.push_back({one.clip,
                                         one.note,
                                         note->startBeats,
                                         note->pitch,
                                         roomOf(*shown),
                                         note->lengthBeats,
                                         stepRoomOf(shown->patternId, note->startBeats)});
            }
        }
        noteDrag_ = drag;

        frozen_ = std::make_pair(lineId(spot->lane), bandsOfLane(spot->lane));
        ++version_;
        repaint();
        return true;
    }

    // The second click of a double-click writes nothing more.
    if (event.getNumberOfClicks() > 1)
        return true;

    // A sampler's band is written in where it is, no piano roll to unfold:
    // its one row is a row of steps.
    if (brushes(*spot))
    {
        startBrush(*spot, event.getPosition(), false);
        return true;
    }

    // Outside the piano roll a band is to look at and to pick from: a click
    // on its empty grid lets the picked notes go, and writes nothing.
    if (rollOn(spot->lane) != spot->band.band.track)
    {
        if (!pickedNotes_.empty())
        {
            pickedNotes_.clear();
            repaint();
        }
        return true;
    }

    // Notes or blocks chosen: the click lets them go and writes nothing, the next one writes
    // (as FL).
    if (letGo)
    {
        pickedNotes_.clear();
        repaint();
        return true;
    }

    domain::Note note{};
    note.id = domain::NoteId::generate();
    note.pitch = pitchAt(spot->band, event.getPosition().getY());
    note.velocity = defaultVelocity;
    const auto step = rollStep(event.mods);
    note.startBeats = std::clamp(
        magnet::floorTo(spot->beats, step), 0.0, std::max(0.0, spot->patternLength - magnet::shortestNote));
    // The last length pressed, never past the room of the block; a step of the magnet until then.
    note.lengthBeats = std::clamp(noteLength_ > 0.0 ? noteLength_ : (step > 0.0 ? step : stepBeats),
                                  magnet::shortestNote,
                                  std::max(magnet::shortestNote, spot->patternLength - note.startBeats));
    // A channel the pattern has no row for: the row is
    // opened and the note written, one entry, as the rack's first step does.
    if (spot->clip.isNil())
    {
        auto row = patternEditing::rowFor(state_, spot->pattern, spot->band.band.track);
        auto commands = std::move(row.opening);
        commands.push_back(std::make_unique<domain::AddNote>(row.clipId, note));
        if (executeNotes(std::move(commands), tr("écrire une note")))
        {
            pickedNotes_ = {{spot->placement, row.clipId, note.id}};
            handNote_ = note.id;
            armSuite(spot->placement, row.clipId, note.id);
            soundWritten(note.pitch);
        }
        repaint();
        return true;
    }

    std::vector<std::unique_ptr<domain::Command>> commands;
    commands.push_back(std::make_unique<domain::AddNote>(spot->clip, note));
    if (executeNotes(std::move(commands), tr("écrire une note")))
    {
        pickedNotes_ = {{spot->placement, spot->clip, note.id}};
        handNote_ = note.id;
        armSuite(spot->placement, spot->clip, note.id);
        soundWritten(note.pitch);
    }
    repaint();
    return true;
}

void CanvasPanel::soundWritten(int pitch)
{
    if (live_.recording() != LiveHost::Recording::idle)
        return; // it would be written twice: by the hand, and by the take
    // The row clicked is the channel heard, told now: another one may have been chosen since in the rack.
    selection_.dispatchPendingMessages();
    soundingNote_ = pitch;
    live_.playKey(pitch, true);
}

bool CanvasPanel::brushes(const NoteSpot& spot) const
{
    const auto* track = state_.findTrack(spot.band.band.track);
    return track != nullptr && track->sample.has_value() && rollOn(spot.lane) != track->id;
}

void CanvasPanel::startBrush(const NoteSpot& spot, juce::Point<int> at, bool erase)
{
    BrushStroke stroke{};
    stroke.placement = spot.placement;
    stroke.pattern = spot.pattern;
    stroke.track = spot.band.band.track;
    stroke.blockStart = spot.blockStart;
    stroke.patternLength = spot.patternLength;
    stroke.lastBeats = spot.beats;
    stroke.pitch = pitchAt(spot.band, at.getY());
    // A row of the stack folds every pitch into a strip: the hit is written at the channel's own pitch (a
    // sampler's root, FL's step of the rack), and a right click takes back whatever starts on the step.
    if (const auto* track = state_.findTrack(stroke.track); track != nullptr && inPile(spot))
    {
        stroke.pitch = track->channelPitch;
        stroke.anyPitch = true;
    }
    stroke.erase = erase;
    brush_ = stroke;
    brushedAt_ = 0; // a stroke that writes nothing leaves no earlier one for a double-click to take back
    pickedNotes_.clear();
    brushSteps(stepBrush::crossed(spot.beats, spot.beats, stepBeats, spot.patternLength));
}

void CanvasPanel::brushSteps(const std::vector<int>& steps)
{
    if (!brush_.has_value())
        return;
    const auto* pattern = state_.findPattern(brush_->pattern);
    const auto* clip = pattern != nullptr ? pattern->findClipForTrack(brush_->track) : nullptr;

    auto changed = false;
    for (const auto step : steps)
    {
        if (std::find(brush_->steps.begin(), brush_->steps.end(), step) != brush_->steps.end())
            continue;
        const auto start = step * stepBeats;
        const auto there =
            clip != nullptr && std::any_of(clip->notes.begin(),
                                           clip->notes.end(),
                                           [&](const domain::Note& note)
                                           {
                                               return (brush_->anyPitch || note.pitch == brush_->pitch) &&
                                                      std::abs(note.startBeats - start) < stepBeats / 2.0;
                                           });
        // Writing where a step is, or erasing where none is, changes nothing.
        if (there != brush_->erase)
            continue;
        brush_->steps.push_back(step);
        changed = true;
    }
    if (changed)
        repaint();
}

void CanvasPanel::commitBrush()
{
    if (!brush_.has_value())
        return;
    const auto stroke = std::move(*brush_);
    brush_.reset();
    repaint();

    const auto* pattern = state_.findPattern(stroke.pattern);
    if (pattern == nullptr || stroke.steps.empty())
        return;
    const auto* clip = pattern->findClipForTrack(stroke.track);

    std::vector<std::unique_ptr<domain::Command>> commands;
    if (stroke.erase)
    {
        if (clip == nullptr)
            return;
        for (const auto& note : clip->notes)
        {
            // A row of the stack takes the nearest step, as brushSteps saw it there: a note off the grid
            // (a transcription) is erased by the step that shows it.
            const auto step = stroke.anyPitch
                                  ? static_cast<int>(std::lround(note.startBeats / stepBeats))
                                  : static_cast<int>(std::floor(note.startBeats / stepBeats + 1e-9));
            if ((stroke.anyPitch || note.pitch == stroke.pitch) &&
                std::find(stroke.steps.begin(), stroke.steps.end(), step) != stroke.steps.end())
                commands.push_back(std::make_unique<domain::RemoveNote>(clip->id, note.id));
        }
    }
    else
    {
        // The first step of a channel the pattern has no row for opens it,
        // in the same entry.
        auto clipId = clip != nullptr ? clip->id : domain::ClipId{};
        if (clip == nullptr)
        {
            auto row = patternEditing::rowFor(state_, stroke.pattern, stroke.track);
            clipId = row.clipId;
            commands = std::move(row.opening);
        }
        for (const auto step : stroke.steps)
        {
            domain::Note note{};
            note.id = domain::NoteId::generate();
            note.pitch = stroke.pitch;
            note.velocity = defaultVelocity;
            note.startBeats = step * stepBeats;
            note.lengthBeats = stepBeats;
            commands.push_back(std::make_unique<domain::AddNote>(clipId, note));
        }
    }
    if (commands.empty())
        return;

    if (executeNotes(std::move(commands), stroke.erase ? tr("effacer des pas") : tr("peindre des pas")))
    {
        brushedAt_ = juce::Time::getMillisecondCounter();
        brushedDepth_ = bus_.undoDepth();
    }
}

void CanvasPanel::paintBrush(juce::Graphics& g,
                             const domain::Placement& placement,
                             const domain::Pattern& pattern,
                             const std::vector<BandArea>& areas,
                             juce::Rectangle<int> content) const
{
    if (!brush_.has_value() || brush_->pattern != pattern.id)
        return;

    g.saveState();
    g.reduceClipRegion(content);
    for (const auto& area : areas)
    {
        if (area.band.track != brush_->track)
            continue;
        for (const auto step : brush_->steps)
        {
            domain::Note shown{};
            shown.pitch = brush_->pitch;
            shown.startBeats = step * stepBeats;
            shown.lengthBeats = stepBeats;
            auto rect = noteRect(area, originOf(placement), pattern.lengthBeats, shown);
            // A row of the stack: the step takes the strip's height, whatever the pitches folded in it.
            if (brush_->anyPitch)
                rect = rect.withY(area.area.getY()).withHeight(area.area.getHeight());
            g.setColour(tokens_.colour(brush_->erase ? "color.surface.raised" : "color.note.take"));
            g.fillRect(rect);
            g.setColour(tokens_.colour("color.note.takeOutline"));
            g.drawRect(rect, tokens_.integer("stroke.hairline"));
        }
    }
    g.restoreState();
}

void CanvasPanel::pickNotesIn(juce::Rectangle<int> area)
{
    // Every note drawn in the band, in every block it crosses. A note of a
    // pattern laid twice is one note: caught through the first block that
    // shows it, and lit in both.
    for (const auto& block : content().blocks)
    {
        if (block.clip.has_value() || !blockBounds(block, 0.0, 0).intersects(area))
            continue;
        const auto placementId = domain::PlacementId::parse(block.item.id);
        const auto placement = placementId ? shownPlacement(placementId.value()) : std::nullopt;
        const auto* pattern = placement.has_value() ? state_.findPattern(placement->patternId) : nullptr;
        if (pattern == nullptr)
            continue;

        for (const auto& bandArea : bandAreas(block.lane))
        {
            if (!bandArea.area.intersects(area))
                continue;
            const auto* clip = pattern->findClipForTrack(bandArea.band.track);
            if (clip == nullptr)
                continue;
            for (const auto& note : clip->notes)
            {
                if (isPickedNote(note.id) ||
                    !noteRect(bandArea, originOf(*placement), pattern->lengthBeats, note).intersects(area))
                    continue;
                pickedNotes_.push_back({placement->id, clip->id, note.id});
            }
        }
    }
}

bool CanvasPanel::canvasMouseDrag(const juce::MouseEvent& event)
{
    if (brush_.has_value())
    {
        const auto beats = beatAtX(event.getPosition().getX()) - brush_->blockStart;
        brushSteps(stepBrush::crossed(brush_->lastBeats, beats, stepBeats, brush_->patternLength));
        brush_->lastBeats = beats;
        return true;
    }
    if (bandRangeMouseDrag(event))
        return true;
    if (velocityStroke_.has_value())
    {
        strokeVelocity(event.getPosition());
        return true;
    }

    if (edgeDrag_.has_value())
    {
        const auto rows =
            static_cast<int>(std::lround(static_cast<double>(event.getPosition().getY() - edgeDrag_->grabY) /
                                         std::max(1.0, edgeDrag_->row)));
        auto extension = edgeDrag_->start;
        if (edgeDrag_->top)
            extension.above = std::max(0, edgeDrag_->start.above - rows);
        else
            extension.below = std::max(0, edgeDrag_->start.below + rows);

        if (extensions_[edgeDrag_->key] != extension)
        {
            extensions_[edgeDrag_->key] = extension;
            ++version_;
            updateScrollBars();
            repaint();
        }
        return true;
    }

    if (!noteDrag_.has_value())
        return false;

    const auto placement = shownPlacement(noteDrag_->placement);
    const auto* pattern = placement.has_value() ? state_.findPattern(placement->patternId) : nullptr;
    const auto* clip = pattern != nullptr ? pattern->findClipForTrack(noteDrag_->track) : nullptr;
    if (clip == nullptr)
        return true;
    const auto found = std::find_if(clip->notes.begin(),
                                    clip->notes.end(),
                                    [this](const domain::Note& note) { return note.id == noteDrag_->note; });
    if (found == clip->notes.end())
        return true;

    const auto areas = bandAreas(noteDrag_->lane);
    const auto area =
        std::find_if(areas.begin(),
                     areas.end(),
                     [this](const BandArea& candidate) { return candidate.band.track == noteDrag_->track; });
    if (area == areas.end())
        return true;

    domain::ExecuteOptions options{};
    options.gesture = noteDrag_->gesture;
    const auto beats = beatAtX(event.getPosition().getX()) - originOf(*placement);
    // Alt held or let go during the drag: this move's step.
    noteDrag_->step = rollStep(event.mods);
    noteDrag_->freed = noteDrag_->freed || event.mods.isAltDown();
    const auto step = noteDrag_->step;
    const auto shortest = step > 0.0 ? step : magnet::shortestNote;

    if (noteDrag_->resize)
    {
        // The right edge follows the hand, a step at least, never past
        // the room of the block.
        const auto edge = step > 0.0 ? magnet::floorTo(beats, step) + step : beats;
        const auto room = std::max(shortest, noteDrag_->patternLength - found->startBeats);
        const auto length = std::clamp(edge - found->startBeats, shortest, room);
        if (!noteDrag_->held.empty())
        {
            stretchHeldNotes(length);
            return true;
        }
        if (std::abs(found->lengthBeats - length) >= dragTolerance(step))
            noteDrag_->changed |=
                bus_.execute(std::make_unique<domain::ResizeNote>(clip->id, noteDrag_->note, length), options)
                    .ok();
        noteLength_ = length;
        return true;
    }

    // A group goes as far as its notes still inside their room allow (dragHeldNotes): the room of the
    // grabbed note alone must not stop it, it may be the one already past its limit.
    const auto start = std::clamp(
        magnet::nearestTo(beats - noteDrag_->grabOffset, step),
        0.0,
        noteDrag_->held.empty() ? noteArrows::furthest(noteDrag_->grabbedStart, noteDrag_->moveRoom, shortest)
                                : std::numeric_limits<double>::max());
    const auto pitch = pitchAt(*area, event.getPosition().getY());

    if (!noteDrag_->held.empty())
    {
        dragHeldNotes(start, pitch);
        return true;
    }

    // Nothing changed at this pixel: no command. One per step, not per move.
    if (pitch == found->pitch && std::abs(found->startBeats - start) < dragTolerance(step))
        return true;
    noteDrag_->changed |=
        bus_.execute(std::make_unique<domain::MoveNote>(clip->id, noteDrag_->note, pitch, start), options)
            .ok();
    return true;
}

bool CanvasPanel::canvasMouseUp()
{
    if (brush_.has_value())
    {
        commitBrush();
        return true;
    }
    if (bandRangeMouseUp())
        return true;
    if (velocityStroke_.has_value())
    {
        commitVelocityStroke();
        return true;
    }

    if (edgeDrag_.has_value())
    {
        edgeDrag_.reset();
        return true;
    }

    if (!noteDrag_.has_value())
        return false;

    static_cast<void>(bus_.endGesture(noteDrag_->gesture));
    if (!noteDrag_->held.empty())
        dropHeldNotes();
    else
        fitDraggedNote();
    noteDrag_.reset();

    // The bands may breathe again: the range follows the notes once the
    // hand has let go.
    frozen_.reset();
    ++version_;
    updateScrollBars();
    repaint();
    return true;
}

bool CanvasPanel::canvasDoubleClick(juce::Point<int> point)
{
    if (!gridArea().contains(point))
        return false;

    // The block under the hand. A double-click in the void of a line laid one
    // with its first click: the second fell on it, and opens it.
    const auto hit = itemAt(point);
    std::optional<domain::PlacementId> block;
    if (hit.has_value() && !hit->audio)
        if (const auto parsed = domain::PlacementId::parse(hit->id); parsed)
            block = parsed.value();

    // An audio clip's waveform opens the page of its sample.
    if (hit.has_value() && hit->audio)
    {
        if (const auto clip = domain::AudioClipId::parse(hit->id); clip)
            samples_.openPage({{}, clip.value()});
        return true;
    }

    // In a band: its piano roll unfolds, on the block's notes when it is in
    // one; in the band already unfolded, it is two clicks, the first wrote.
    if (const auto spot = spotAt(point); spot.has_value())
    {
        // A sampler's band unfolds too (as FL): its piano roll, every pitch. The first
        // click of the two painted a step: taken back.
        if (rollOn(spot->lane) != spot->band.band.track)
        {
            if ((brushes(*spot) || inPile(*spot)) &&
                juce::Time::getMillisecondCounter() - brushedAt_ <=
                    static_cast<juce::uint32>(juce::MouseEvent::getDoubleClickTimeout()) &&
                bus_.undoDepth() == brushedDepth_)
                static_cast<void>(bus_.undo());
            if (!block.has_value() || !openBlock(*block, spot->band.band.track))
                openRoll(spot->lane, spot->band.band.track, point);
        }
        return true;
    }

    if (block.has_value())
    {
        // No channel, no roll to unfold: it is said.
        if (state_.tracks().empty())
        {
            toolHint_ = DawLookAndFeel::keysSaid(
                tr("Ajoute un canal dans le Channel rack (F6) : sans canal, un pattern n'a rien où écrire."));
            repaint();
            return true;
        }
        return openBlock(*block);
    }

    // Off the blocks and the bands, the piano roll folds; in the big window it
    // goes back to its band, as Échap does there: the window never stays
    // without a roll.
    if (roll_.has_value())
    {
        if (inWindow_)
            rollWindow_.attach();
        else
            closeRoll();
        return true;
    }
    return false;
}

bool CanvasPanel::openBlock(domain::PlacementId placementId, std::optional<domain::TrackId> track)
{
    const auto placement = shownPlacement(placementId);
    const auto* pattern = placement.has_value() ? state_.findPattern(placement->patternId) : nullptr;
    const auto lane = placement.has_value() ? shownLaneIndex(placement->laneId) : std::nullopt;
    if (pattern == nullptr || !lane.has_value() || state_.tracks().empty())
        return false;

    // A pattern of several instruments, opened as a whole: every
    // row of it at the scale of notes, no roll, a click writing a hit in a sampler's row. The roll comes
    // when an instrument's own is asked for, by a double-click in its row. One channel: its roll, as before.
    if (!track.has_value() && pattern->clips.size() > 1)
    {
        if (roll_.has_value() && !inWindow_)
            closeRoll();
        frameBlock(placementId);
        return true;
    }

    // The channel: the first of the rack with notes in the block, else with a
    // clip in the pattern, else the rack's first.
    if (!track.has_value())
    {
        const auto played = state_.playedLength(*placement);
        const auto shows = [&](const domain::Note& note)
        {
            const auto at = note.startBeats - placement->offsetBeats;
            return at >= 0.0 && at < played;
        };
        for (const auto& channel : state_.tracks())
        {
            const auto* clip = pattern->findClipForTrack(channel.id);
            if (clip != nullptr && std::any_of(clip->notes.begin(), clip->notes.end(), shows))
            {
                track = channel.id;
                break;
            }
        }
        for (const auto& channel : state_.tracks())
            if (!track.has_value() && pattern->findClipForTrack(channel.id) != nullptr)
                track = channel.id;
        if (!track.has_value())
            track = state_.tracks().front().id;
    }

    selection_.selectPattern(pattern->id);
    if (rollOn(*lane) != *track)
        openRoll(*lane, *track, {xForBeat(placement->startBeats), gridArea().getCentreY()});
    frameRollOn(*placement, *track);
    return true;
}

void CanvasPanel::frameRollOn(const domain::Placement& placement, domain::TrackId track)
{
    const auto* pattern = state_.findPattern(placement.patternId);
    const auto* clip = pattern != nullptr ? pattern->findClipForTrack(track) : nullptr;
    const auto played = std::max(state_.playedLength(placement), stepBeats);

    // The notes the block shows, in song beats; none, its start.
    auto from = placement.startBeats + played;
    auto to = placement.startBeats;
    if (clip != nullptr)
    {
        for (const auto& note : clip->notes)
        {
            const auto at = note.startBeats - placement.offsetBeats;
            if (at < 0.0 || at >= played)
                continue;
            from = std::min(from, placement.startBeats + at);
            to = std::max(to, placement.startBeats + std::min(at + note.lengthBeats, played));
        }
    }
    if (to <= from)
        from = placement.startBeats;
    to = std::max(to, from + barBeats());

    // As wide as a sixteenth taken by its body at least; the notes in
    // sight from the first when they fit, else from the first on.
    const auto width = static_cast<double>(std::max(1, gridArea().getWidth()));
    const auto wide = static_cast<double>(tokens_.integer("metric.canvas.rollBeatWidth"));
    const auto zoom =
        std::clamp(width * (1.0 - 2.0 * frameMargin) / (to - from), wide, std::max(wide, widestBeatWidth()));
    setView(std::max(0.0, from - width * frameMargin / zoom), zoom);
    updateScrollBars();
    repaint();
}

std::optional<std::pair<int, int>> CanvasPanel::rollPitches() const
{
    if (!roll_.has_value())
        return std::nullopt;
    const auto lane = shownLaneIndex(roll_->lane);
    if (!lane.has_value())
        return std::nullopt;
    for (const auto& area : bandAreas(*lane))
    {
        if (area.band.track == roll_->track)
            return std::pair{area.band.low, area.band.high};
    }
    return std::nullopt;
}

std::optional<juce::Point<int>> CanvasPanel::rollKey(int pitch) const
{
    if (!roll_.has_value())
        return std::nullopt;
    const auto lane = shownLaneIndex(roll_->lane);
    if (!lane.has_value())
        return std::nullopt;
    for (const auto& area : bandAreas(*lane))
    {
        if (area.band.track != roll_->track || pitch < area.band.low || pitch > area.band.high)
            continue;
        const auto y = area.area.getY() +
                       static_cast<int>((static_cast<double>(area.band.high - pitch) + 0.5) * area.row);
        const auto at =
            juce::Point<int>{headerArea().getRight() - tokens_.integer("metric.canvas.rollKeys") / 2, y};
        return gridArea().getY() <= y && y < gridArea().getBottom() ? std::optional{at} : std::nullopt;
    }
    return std::nullopt;
}

std::optional<CanvasPanel::RollParts> CanvasPanel::rollParts() const
{
    if (!roll_.has_value())
        return std::nullopt;
    const auto lane = shownLaneIndex(roll_->lane);
    if (!lane.has_value())
        return std::nullopt;
    for (const auto& area : bandAreas(*lane))
    {
        if (area.band.track != roll_->track)
            continue;
        const auto rows = area.area.getIntersection(gridArea());
        if (rows.isEmpty())
            return std::nullopt;
        const auto keys = tokens_.integer("metric.canvas.rollKeys");
        const auto column = headerArea();
        return RollParts{rows,
                         area.row,
                         column.withTrimmedLeft(column.getWidth() - keys),
                         column,
                         area.velocity.getIntersection(gridArea())};
    }
    return std::nullopt;
}

int CanvasPanel::otherBands(int lane, const std::vector<CanvasBand>& bands) const
{
    return pileOf(lane, bands).strips();
}

CanvasPanel::Pile CanvasPanel::pileOf(int lane, const std::vector<CanvasBand>& bands) const
{
    Pile pile{};
    pile.count = static_cast<int>(std::count_if(
        bands.begin(),
        bands.end(),
        [this](const CanvasBand& band) { return !roll_.has_value() || band.track != roll_->track; }));
    // As many rows as leave the roll its two octaves at its tightest row, `stackShown` at most and one
    // more when that one is the last (a counter would take its place); one at least, to write in.
    const auto strip = tokens_.integer("metric.canvas.stackStrip");
    const auto most = tokens_.integer("metric.canvas.stackShown");
    // The velocities as the hand left them: rollVelocityHeight reads the pile.
    const auto fit =
        (rollRoomWithVelocities(lane, 0) - rollVelocityOf(velocityHeight_) -
         tokens_.integer("metric.canvas.rollLeastRows") * tokens_.integer("metric.canvas.rollRowMin")) /
        strip;
    pile.shown = pile.count <= std::min(most + 1, fit)
                     ? pile.count
                     : std::clamp(std::min(most, fit - 1), std::min(1, pile.count), pile.count);
    if (pile.shown + 1 >= pile.count)
        pile.shown = pile.count; // a counter in the place of the one row it would hide
    pile.first = std::clamp(pileFirst_, 0, pile.count - pile.shown);
    return pile;
}

void CanvasPanel::scrollPile(int rows)
{
    const auto lane = roll_.has_value() ? shownLaneIndex(roll_->lane) : std::nullopt;
    if (!lane.has_value())
        return;
    const auto pile = pileOf(*lane, bandsOfLane(*lane));
    const auto first = std::clamp(pile.first + rows, 0, pile.count - pile.shown);
    if (first == pile.first)
        return;
    pileFirst_ = first;
    ++version_;
    repaint();
}

juce::Rectangle<int> CanvasPanel::pileCounterArea(int lane) const
{
    if (!rollOn(lane).has_value() || !pileOf(lane, bandsOfLane(lane)).folded())
        return {};
    // Between the last row of the stack and the roll: bandAreas leaves it a strip.
    const auto areas = bandAreas(lane);
    if (areas.empty())
        return {};
    const auto strip = tokens_.integer("metric.canvas.stackStrip");
    return {headerArea().getX(),
            areas.back().area.getY() - strip,
            gridArea().getRight() - headerArea().getX(),
            strip};
}

juce::Rectangle<int> CanvasPanel::pileArea(int lane) const
{
    const auto counter = pileCounterArea(lane);
    if (counter.isEmpty())
        return {};
    return counter.withTop(bandAreas(lane).front().area.getY());
}

bool CanvasPanel::inPile(const NoteSpot& spot) const
{
    const auto focus = rollOn(spot.lane);
    return focus.has_value() && *focus != spot.band.band.track;
}

int CanvasPanel::pileRowsShown() const
{
    const auto lane = roll_.has_value() ? shownLaneIndex(roll_->lane) : std::nullopt;
    return lane.has_value() ? pileOf(*lane, bandsOfLane(*lane)).shown : 0;
}

int CanvasPanel::pileRowsHidden() const
{
    const auto lane = roll_.has_value() ? shownLaneIndex(roll_->lane) : std::nullopt;
    if (!lane.has_value())
        return 0;
    const auto pile = pileOf(*lane, bandsOfLane(*lane));
    return pile.count - pile.shown;
}

juce::Rectangle<int> CanvasPanel::pileCounter() const
{
    const auto lane = roll_.has_value() ? shownLaneIndex(roll_->lane) : std::nullopt;
    return lane.has_value() ? pileCounterArea(*lane) : juce::Rectangle<int>{};
}

int CanvasPanel::rollRoom(int lane, int others) const
{
    // The height the canvas leaves the roll, in pixels, before the minimum: less a
    // strip of the stack above and one below (the other lines), the
    // line's other bands, a strip each, and the velocities.
    // The first line has nothing above it: the strip goes to the roll.
    return rollRoomWithVelocities(lane, others) - rollVelocityHeight(lane, others);
}

int CanvasPanel::rollRoomWithVelocities(int lane, int others) const
{
    const auto strip = tokens_.integer("metric.canvas.stackStrip");
    const auto above = lane > 0 ? strip : 0;
    return gridArea().getHeight() - above - strip - canvasChrome() - others * strip;
}

int CanvasPanel::rollRowShown(int lane, int others) const
{
    // The row chosen (Ctrl + wheel), tighter when two octaves of it do not hold in the room,
    // down to rollRowMin (« La main, petite fenêtre »); the choice
    // itself is kept. A row the hand grew past the default is its will: an octave of it, as before.
    const auto octave =
        tokens_.integer(rollRow_ <= tokens_.integer("metric.canvas.rollRow") ? "metric.canvas.rollLeastRows"
                                                                             : "metric.canvas.rollOctave");
    const auto room = rollRoom(lane, others);
    if (rollRow_ * octave <= room)
        return std::max(1, rollRow_);
    return std::clamp(room / octave, tokens_.integer("metric.canvas.rollRowMin"), std::max(1, rollRow_));
}

int CanvasPanel::rollRows(int lane, int others) const
{
    // As many as the room holds, never more: the roll stays in its band (before, an octave at
    // least, and on a small window the roll outgrew the grid).
    const auto row = rollRowShown(lane, others);
    return std::clamp(
        rollRoom(lane, others) / row, 1, domain::Note::highestPitch - domain::Note::lowestPitch + 1);
}

int CanvasPanel::rollRowDrawn() const
{
    const auto lane = roll_.has_value() ? shownLaneIndex(roll_->lane) : std::nullopt;
    if (!lane.has_value())
        return 0;
    return rollRowShown(*lane, otherBands(*lane, bandsOfLane(*lane)));
}

int CanvasPanel::rollRowMost() const
{
    const auto lane = roll_.has_value() ? shownLaneIndex(roll_->lane) : std::nullopt;
    const auto least = tokens_.integer("metric.canvas.rollRowMin");
    const auto most = tokens_.integer("metric.canvas.rollRowMax");
    if (!lane.has_value())
        return most;
    const auto room = rollRoom(*lane, otherBands(*lane, bandsOfLane(*lane)));
    return std::clamp(room / tokens_.integer("metric.canvas.rollOctave"), least, most);
}

int CanvasPanel::rollRoomRows() const
{
    const auto lane = roll_.has_value() ? shownLaneIndex(roll_->lane) : std::nullopt;
    if (!lane.has_value())
        return 0;
    const auto others = otherBands(*lane, bandsOfLane(*lane));
    return rollRoom(*lane, others) / rollRowShown(*lane, others);
}

int CanvasPanel::keptRollRow() const
{
    const auto kept = scaleHost_.rowHeight();
    return kept > 0 ? std::clamp(kept,
                                 tokens_.integer("metric.canvas.rollRowMin"),
                                 tokens_.integer("metric.canvas.rollRowMax"))
                    : tokens_.integer("metric.canvas.rollRow");
}

juce::Rectangle<int> CanvasPanel::rollKeysOf(const BandArea& area) const
{
    const auto keys = tokens_.integer("metric.canvas.rollKeys");
    return {headerArea().getRight() - keys, area.area.getY(), keys, area.area.getHeight()};
}

std::optional<CanvasPanel::BandArea> CanvasPanel::rollKeysAt(juce::Point<int> at) const
{
    if (!rollShown())
        return std::nullopt;
    for (const auto& area : bandAreas(*shownLaneIndex(roll_->lane)))
    {
        if (area.band.track == roll_->track && rollKeysOf(area).contains(at))
            return area;
    }
    return std::nullopt;
}

bool CanvasPanel::zoomRollRows(juce::Point<int> at, float wheel)
{
    const auto area = rollKeysAt(at);
    if (!area.has_value() || wheel == 0.0f)
        return false;
    setRollRow(*area, at.getY(), rollRow_ + rowNotches(wheel));
    return true;
}

int CanvasPanel::rowNotches(float wheel)
{
    // What a notch of a mouse's wheel is, as JUCE gives it (0.5 * 120 / 256).
    constexpr auto notch = 60.0f / 256.0f;
    if (wheel * rowWheel_ < 0.0f)
        rowWheel_ = 0.0f;
    rowWheel_ += wheel;
    const auto notches = static_cast<int>(rowWheel_ / notch);
    rowWheel_ -= static_cast<float>(notches) * notch;
    return notches;
}

void CanvasPanel::setRollRow(const BandArea& area, int y, int wanted)
{
    // Never taller than the band shows (a small window): the height kept would grow unseen.
    const auto row =
        std::clamp(wanted, tokens_.integer("metric.canvas.rollRowMin"), std::max(rollRow_, rollRowMost()));
    if (row == rollRow_)
        return;
    // The pitch at this height stays at it: the band's top does not move.
    const auto pitch = pitchAt(area, y);
    rollRow_ = row;
    roll_->top = pitch + (y - area.area.getY()) / std::max(1, rollRowDrawn());
    scaleHost_.setRowHeight(row);
    ++version_;
    updateScrollBars();
    repaint();
}

std::optional<CanvasPanel::BandArea> CanvasPanel::rollArea() const
{
    if (!rollShown())
        return std::nullopt;
    for (const auto& area : bandAreas(*shownLaneIndex(roll_->lane)))
        if (area.band.track == roll_->track)
            return area;
    return std::nullopt;
}

int CanvasPanel::rollMiddle(const BandArea& area) const
{
    // The height of the middle of what shows of the roll.
    const auto shown = area.area.getIntersection(gridArea());
    return (shown.isEmpty() ? area.area : shown).getCentreY();
}

void CanvasPanel::gripRollRow(int wanted)
{
    const auto row =
        std::clamp(wanted, tokens_.integer("metric.canvas.rollRowMin"), std::max(rollRow_, rollRowMost()));
    if (row == rollRow_ || !rowGrip_.has_value())
        return;
    rollRow_ = row;
    ++version_;
    // The band's height changed with the rows, and its middle with it: the pitch goes there, at the rows
    // drawn.
    if (const auto area = rollArea(); area.has_value())
        roll_->top = rowGrip_->pitch + (rollMiddle(*area) - area->area.getY()) / std::max(1, rollRowDrawn());
    ++version_;
    updateScrollBars();
    repaint();
}

juce::Rectangle<int> CanvasPanel::rowGripArea() const
{
    if (!rollShown())
        return {};
    // At the end of the ruler, over the scroll bar: always in the same place, and no row lost.
    const auto ruler = rulerArea();
    const auto size = tokens_.integer("metric.canvas.rollGrip");
    return {
        ruler.getRight() + tokens_.integer("metric.scrollbar.thickness") - size, ruler.getY(), size, size};
}

std::optional<juce::Rectangle<int>> CanvasPanel::rowGripBounds() const
{
    const auto area = rowGripArea();
    return area.isEmpty() ? std::nullopt : std::make_optional(area);
}

void CanvasPanel::paintRowGrip(juce::Graphics& g) const
{
    const auto area = rowGripArea();
    if (area.isEmpty())
        return;
    const auto hairline = tokens_.integer("stroke.hairline");
    g.setColour(tokens_.colour("color.control.rest"));
    g.fillRect(area);
    g.setColour(tokens_.colour("color.border.hairline"));
    g.fillRect(area.withWidth(hairline));
    if (rowGrip_.has_value())
    {
        g.setColour(tokens_.colour("color.state.selected"));
        g.fillRect(area.reduced(hairline));
    }
    paintIcon(g,
              Icon::rowGrip,
              area.toFloat(),
              tokens_.colour(rowGrip_.has_value() ? "color.accent.text" : "color.text.secondary"));
}

void CanvasPanel::openRoll(int lane, domain::TrackId track, juce::Point<int> at)
{
    // The roll is in one place at a time: one unfolded on the Toile page while
    // the big window shows another closes the window, its roll dropped.
    if (!inWindow_ && rollWindow_.detached())
        rollWindow_.close();

    const auto before =
        roll_.has_value() ? roll_->before : SavedView{true, firstBeat(), zoom_, firstLanePixel()};

    // Opened on what the channel plays, its middle in the middle; on the
    // middle C when it plays nothing yet.
    auto middle = 60;
    for (const auto& band : bands_.of(lineId(lane)))
    {
        if (band.track == track)
            middle = (band.low + band.high) / 2;
    }
    if (suite_.has_value() && !suite_->fromProof && suite_->track != track)
        eraseSuite(); // a suite of the roll leaves with it
    // The column is the keyboard's: the rows counted in the roll's own room.
    const auto clicked = beatAtX(at.getX());
    roll_ = Roll{lineId(lane), track, before, middle};
    resized();
    roll_->top = middle + rollRows(lane, otherBands(lane, bandsOfLane(lane))) / 2;
    selection_.selectTrack(track);
    pickedNotes_.clear();

    // Wide enough that a sixteenth is taken by its body, around the hand.
    const auto wide = static_cast<double>(tokens_.integer("metric.canvas.rollBeatWidth"));
    if (beatWidth() < wide)
        zoomAround(at, wide / beatWidth());
    // The grid starts further left with the keyboard's column: the beat the hand is on stays under it,
    // unless the song's start is in the way.
    setView(firstBeat() + clicked - beatAtX(at.getX()), zoom_);
    ++version_;
    updateScrollBars();
    bringRollInSight(lane, track);
    if (inWindow_)
        rollWindow_.rollShown(track);
    repaint();
}

void CanvasPanel::bringRollInSight(int lane, domain::TrackId track)
{
    const auto grid = gridArea();
    for (const auto& area : bandAreas(lane))
    {
        if (area.band.track != track)
            continue;
        const auto bottom = area.velocity.isEmpty() ? area.area.getBottom() : area.velocity.getBottom();
        // From the line's top, its name and the stack over the roll, a strip of the line above in sight.
        const auto top = grid.getY() + laneTop(lane) - firstLanePixel();
        if (top < grid.getY() || bottom > grid.getBottom())
            setFirstLanePixel(firstLanePixel() + top - grid.getY() -
                              tokens_.integer("metric.canvas.stackStrip"));
        break;
    }
}

std::optional<RollHandover> CanvasPanel::giveRoll()
{
    if (!roll_.has_value())
        return std::nullopt;
    RollHandover roll;
    roll.lane = roll_->lane;
    roll.track = roll_->track;
    roll.top = roll_->top;
    roll.firstBeat = firstBeat();
    roll.zoom = zoom_;
    for (const auto& one : pickedNotes_)
        roll.picked.push_back({one.placement, one.clip, one.note});
    pickedNotes_.clear();
    closeRoll();
    return roll;
}

void CanvasPanel::takeRoll(const RollHandover& roll)
{
    const auto lane = shownLaneIndex(roll.lane);
    if (!lane.has_value() || state_.findTrack(roll.track) == nullptr)
        return;
    // Folding gives back the view it had before, as a roll unfolded here does.
    const auto before =
        roll_.has_value() ? roll_->before : SavedView{true, firstBeat(), zoom_, firstLanePixel()};
    roll_ = Roll{roll.lane, roll.track, before, roll.top};
    resized(); // the column is the keyboard's
    // The other view may have zoomed the rows meanwhile (the machine keeps one height), or set the magnet.
    rollRow_ = keptRollRow();
    rollMagnet_ = magnet::choiceOf(scaleHost_.magnet(true), magnet::rollDefault).key;
    velocityHeight_ = keptVelocityHeight();
    selection_.selectTrack(roll.track);
    setView(roll.firstBeat, roll.zoom);
    pickedNotes_.clear();
    for (const auto& one : roll.picked)
        pickedNotes_.push_back({one.placement, one.clip, one.note});
    ++version_;
    updateScrollBars();
    bringRollInSight(*lane, roll.track);
    if (inWindow_)
        rollWindow_.rollShown(roll.track);
    repaint();
}

std::optional<juce::Rectangle<int>> CanvasPanel::detachButtonBounds() const
{
    if (inWindow_ || !rollShown())
        return std::nullopt;
    const auto detach = rollBarLayout(rollBarSpace()).detach;
    return detach.isEmpty() ? std::nullopt : std::optional{detach};
}

void CanvasPanel::paintDetachButton(juce::Graphics& g, juce::Rectangle<int> area) const
{
    // Like « Gamme » beside it: a small button, its icon two squares, one out of the other.
    g.setColour(tokens_.colour("color.surface.raised"));
    g.fillRoundedRectangle(area.toFloat(), tokens_.number("radius.sm"));
    g.setColour(tokens_.colour("color.border.hairline"));
    g.drawRoundedRectangle(area.toFloat(), tokens_.number("radius.sm"), tokens_.number("stroke.hairline"));
    const auto inner = area.toFloat().reduced(tokens_.number("space.xs"));
    const auto side = std::min(inner.getWidth(), inner.getHeight());
    paintIcon(g, Icon::detach, inner.withSizeKeepingCentre(side, side), tokens_.colour("color.text.primary"));
}

void CanvasPanel::closeRoll()
{
    if (!roll_.has_value())
        return;
    // The suite written after a pause is the roll's: it leaves with it.
    if (suite_.has_value() && !suite_->fromProof)
        eraseSuite();
    const auto before = roll_->before;
    roll_.reset();
    pileFirst_ = 0;
    ++version_;
    resized(); // the column of the lane names comes back
    setView(before.firstBeat, before.zoom);
    setFirstLanePixel(before.lanePixel);
    updateScrollBars();
    repaint();
}

std::optional<domain::generation::Key> CanvasPanel::effectiveScale() const
{
    if (!roll_.has_value())
        return std::nullopt;
    const auto* track = state_.findTrack(roll_->track);
    if (track == nullptr || track->sample.has_value())
        return std::nullopt;
    return rollScale::effective(scale_, key_);
}

void CanvasPanel::paintScaleRows(juce::Graphics& g,
                                 const BandArea& area,
                                 juce::Rectangle<int> band,
                                 const domain::generation::Key& scale) const
{
    // Under the notes, in the block's picture: a note out of the scale is the
    // one to be seen, it keeps its colour. The rows out of the scale are
    // darkened; those of the scale keep the grid's own colour.
    const auto hairline = tokens_.integer("stroke.hairline");
    for (auto pitch = area.band.low; pitch <= area.band.high; ++pitch)
    {
        const auto fromTop = static_cast<double>(area.band.high - pitch);
        const auto top = area.area.getY() + static_cast<int>(std::lround(fromTop * area.row));
        const auto bottom = area.area.getY() + static_cast<int>(std::lround((fromTop + 1.0) * area.row));
        if (!domain::generation::inScale(pitch, scale))
        {
            g.setColour(tokens_.colour("color.grid.outOfKey"));
            g.fillRect(band.getX(), top, band.getWidth(), bottom - top);
        }
        else if (rollScale::isTonic(pitch, scale))
        {
            // The tonic, a fine line of the accent along its row.
            g.setColour(tokens_.colour("color.roll.tonicLine"));
            g.fillRect(band.getX(), bottom - hairline, band.getWidth(), hairline);
        }
    }
}

bool CanvasPanel::rollShown() const
{
    if (!roll_.has_value())
        return false;
    const auto lane = shownLaneIndex(roll_->lane);
    return lane.has_value() && rollOn(*lane) == roll_->track;
}

toolRow::Row CanvasPanel::toolRowOf() const
{
    toolRow::Row row;
    row.width = getWidth();
    row.left = tokens_.integer("space.md") + (titled_ ? 0 : tokens_.integer("metric.canvas.toolWidth"));
    row.toolWidth = tokens_.integer("metric.canvas.toolIconWidth");
    row.toolCount = 4;
    row.right = tokens_.integer("space.md");
    row.gap = tokens_.integer("space.sm");
    row.kept = decisionWidth();
    // A trial of « Humaniser avec Proof » takes the bar's place, and wants the zone's room.
    const auto margin = tokens_.integer("space.xs");
    row.minBar = humanize_.has_value()
                     ? tokens_.integer("metric.playlist.stemsStatusWidth")
                     : tokens_.integer("metric.canvas.rollChevron") + margin +
                           tokens_.integer("metric.canvas.rollMenuWidth") + margin + suiteChipLeast() +
                           (inWindow_ ? 0 : margin + tokens_.integer("metric.canvas.rollIcon"));
    return row;
}

juce::Rectangle<int> CanvasPanel::rollBarSpace() const
{
    // A trial of « Humaniser avec Proof » takes the bar's place (humanizeArea).
    if (!rollShown() || humanize_.has_value())
        return {};
    // The row of tools, after the tools (as their letters when the bar needs the
    // room): the bar sits at the right end, after what asks for a decision (decisionArea,
    // which keeps its place), and the text of the row (headerZone) yields.
    const auto plan = toolRowOf();
    if (!toolRow::barShown(plan))
        return {};
    auto row = getLocalBounds().removeFromTop(toolRowHeight());
    row.removeFromBottom(tokens_.integer("stroke.hairline"));
    row = row.withLeft(toolRow::toolsRight(plan) + plan.gap).withRight(toolRow::barRight(plan));
    return row.withTrimmedTop(tokens_.integer("space.xxs")).withTrimmedBottom(tokens_.integer("space.xxs"));
}

int CanvasPanel::decisionWidth() const
{
    const auto half = tokens_.integer("metric.playlist.headerWidth") / 2;
    if (humanize_.has_value())
        return 2 * half;
    if (takeIsOffered())
        return takeWordWidth(takeGridText()) + takeWordWidth(tr("Laisser"));
    if (stems_.stage() == StemHost::Stage::idle)
        return direction_.arrangementPending() ? 2 * half : 0;
    // « Annuler » while a separation runs; a failed one asks for nothing.
    return stems_.stage() == StemHost::Stage::failed ? 0 : half;
}

juce::Rectangle<int> CanvasPanel::decisionArea() const
{
    const auto width = decisionWidth();
    if (width == 0)
        return {};
    auto row = getLocalBounds().removeFromTop(toolRowHeight());
    auto zone = row.removeFromRight(tokens_.integer("metric.playlist.stemsStatusWidth"))
                    .reduced(tokens_.integer("space.xs"));
    return zone.removeFromRight(width);
}

juce::Rectangle<int> CanvasPanel::zoneRightOf(int left) const
{
    auto row = getLocalBounds().removeFromTop(toolRowHeight());
    auto zone = row.removeFromRight(tokens_.integer("metric.playlist.stemsStatusWidth"))
                    .reduced(tokens_.integer("space.xs"));
    zone.removeFromRight(decisionWidth());
    zone.setLeft(std::max(zone.getX(), left));
    return zone;
}

juce::Rectangle<int> CanvasPanel::headerZone() const
{
    // The text of the zone: the question, the progress, the failure. Left of what
    // asks for a decision (decisionArea) at the right end. A trial of « Humaniser » has it all.
    if (humanize_.has_value())
        return {};
    auto zone = zoneRightOf(0);
    if (!rollShown())
    {
        // Never over the tools (« Arrangement de la référence : 4 sections »
        // covered « Sélection E » at 675 px), the magnet, nor « … ».
        const auto plan = toolRowOf();
        auto left = toolRow::toolsRight(plan) + plan.gap;
        for (const auto& button : {canvasMagnetArea(), canvasMoreArea()})
            if (!button.isEmpty())
                left = std::max(left, button.getRight() + plan.gap);
        zone = zoneRightOf(left);
        return zone.getWidth() < tokens_.integer("metric.canvas.zoneMin") ? juce::Rectangle<int>{} : zone;
    }
    const auto bar = rollBarLayout(rollBarSpace());
    if (bar.empty())
        return zone;
    // The bar before the text; the text takes what is left between the tools and
    // the bar, cut by « … », hidden under metric.canvas.zoneMin.
    const auto plan = toolRowOf();
    const auto right = bar.left() - tokens_.integer("space.sm");
    const auto left = std::max(toolRow::toolsRight(plan) + plan.gap, right - zone.getWidth());
    if (right - left < tokens_.integer("metric.canvas.zoneMin"))
        return {};
    return {left, zone.getY(), right - left, zone.getHeight()};
}

juce::String CanvasPanel::rollChannelName() const
{
    const auto* track = roll_.has_value() ? state_.findTrack(roll_->track) : nullptr;
    return track != nullptr ? juce::String::fromUTF8(track->name.c_str()) : juce::String{};
}

CanvasPanel::RollBar CanvasPanel::rollBarLayout(juce::Rectangle<int> space) const
{
    // « <channel> ▾ », « Gamme », « Suite · Alt+S », then « Détacher » (not
    // in the big window), at the right end of the room. The name is written
    // whole while there is room, cut first when there is not; the chevron and
    // the rest are the least a bar is. Under that, no bar (the tools having
    // given way to their letters before): never over the tools.
    const auto margin = tokens_.integer("space.xs");
    const auto chevron = tokens_.integer("metric.canvas.rollChevron");
    const auto scale = tokens_.integer("metric.canvas.rollMenuWidth");
    const auto detach = inWindow_ ? 0 : tokens_.integer("metric.canvas.rollIcon");
    // The suite's chip gives up its width first, its words cut (at 14 px, the whole bar went
    // from a narrow page), down to « Suite ».
    const auto suite =
        std::min(suiteChipWidth(),
                 space.getWidth() - (chevron + margin + scale + margin + (detach > 0 ? margin + detach : 0)));
    if (suite < suiteChipLeast())
        return {};
    const auto fixed = scale + margin + suite + (detach > 0 ? margin + detach : 0);
    const auto font = lookAndFeel_.typography().sans("font.size.caption", "font.weight.semibold");
    const auto name = juce::GlyphArrangement::getStringWidthInt(font, rollChannelName());
    // « Aimant », before the channel's name: it goes when the name, cut, would be under what « Gamme » takes.
    const auto snap = tokens_.integer("metric.canvas.magnetWidth");
    const auto withSnap = space.getWidth() >= fixed + margin + snap + margin + scale + margin + chevron;
    const auto taken = fixed + (withSnap ? snap + margin : 0);
    const auto channel = std::min(name + margin + chevron, space.getWidth() - taken - margin);
    RollBar bar;
    auto row = space;
    if (detach > 0)
    {
        bar.detach = row.removeFromRight(detach);
        row.removeFromRight(margin);
    }
    bar.suite = row.removeFromRight(suite);
    row.removeFromRight(margin);
    bar.scale = row.removeFromRight(scale);
    row.removeFromRight(margin);
    if (withSnap)
    {
        bar.snap = row.removeFromRight(snap);
        row.removeFromRight(margin);
    }
    bar.channel = row.removeFromRight(channel);
    return bar;
}

void CanvasPanel::paintRollBar(juce::Graphics& g) const
{
    const auto bar = rollBarLayout(rollBarSpace());
    if (bar.empty())
        return;
    if (!bar.channel.isEmpty())
    {
        const auto margin = tokens_.integer("space.xs");
        const auto chevron = tokens_.integer("metric.canvas.rollChevron");
        g.setColour(tokens_.colour("color.text.primary"));
        g.setFont(lookAndFeel_.typography().sans("font.size.caption", "font.weight.semibold"));
        g.drawText(rollChannelName(),
                   bar.channel.withTrimmedRight(chevron + margin),
                   juce::Justification::centredLeft,
                   true);
        paintChannelChevron(g, bar.channel.withTrimmedLeft(bar.channel.getWidth() - chevron));
    }
    if (!bar.snap.isEmpty())
        paintMagnetButton(g, bar.snap, rollMagnet_);
    paintScaleButton(g, bar.scale);
    paintSuiteSwitch(g, bar.suite);
    if (!bar.detach.isEmpty())
        paintDetachButton(g, bar.detach);
}

std::optional<juce::Rectangle<int>> CanvasPanel::scaleButtonBounds() const
{
    if (!rollShown())
        return std::nullopt;
    return rollBarLayout(rollBarSpace()).scale;
}

std::optional<juce::Rectangle<int>> CanvasPanel::channelButtonBounds() const
{
    if (!rollShown())
        return std::nullopt;
    return rollBarLayout(rollBarSpace()).channel;
}

void CanvasPanel::paintScaleButton(juce::Graphics& g, juce::Rectangle<int> area) const
{
    // A small button: its hairline says it opens a menu. Its word keeps its
    // colour whatever is lit: a dimmer word reads as a control out of use.
    g.setColour(tokens_.colour("color.surface.raised"));
    g.fillRoundedRectangle(area.toFloat(), tokens_.number("radius.sm"));
    g.setColour(tokens_.colour("color.border.hairline"));
    g.drawRoundedRectangle(area.toFloat(), tokens_.number("radius.sm"), tokens_.number("stroke.hairline"));
    g.setColour(tokens_.colour("color.text.primary"));
    g.setFont(lookAndFeel_.typography().sans("font.size.caption", "font.weight.semibold"));
    g.drawText(tr("Gamme"), area, juce::Justification::centred, false);
}

void CanvasPanel::chooseScale(const rollScale::Choice& choice)
{
    scale_ = choice;
    scaleHost_.setChoice(rollScale::toText(choice));
    // The rows are drawn into the block's picture: it is made again.
    ++version_;
    repaint();
}

void CanvasPanel::showScaleMenu()
{
    const auto button = scaleButtonBounds();
    if (!button.has_value())
        return;

    juce::PopupMenu menu;
    const juce::String directionLabel =
        tr("Tonalité de la Direction ({1})", (key_.has_value() ? rollScale::keyLabel(*key_) : tr("aucune")));
    menu.addItem(directionItem, directionLabel, true, scale_.kind == rollScale::Choice::Kind::direction);
    menu.addItem(noneItem, tr("Aucune"), true, scale_.kind == rollScale::Choice::Kind::none);
    menu.addSeparator();
    const auto& all = rollScale::customKeys();
    for (std::size_t index = 0; index < all.size(); ++index)
        menu.addItem(firstScaleItem + static_cast<int>(index),
                     juce::String::fromUTF8(rollScale::keyLabel(all[index]).c_str()),
                     true,
                     scale_.kind == rollScale::Choice::Kind::custom && scale_.key == all[index]);

    juce::Component::SafePointer<CanvasPanel> safe{this};
    menu.showMenuAsync(
        juce::PopupMenu::Options{}.withTargetComponent(this).withTargetScreenArea(localAreaToGlobal(*button)),
        [safe](int chosen)
        {
            if (safe == nullptr || chosen <= 0)
                return;
            rollScale::Choice choice;
            if (chosen == noneItem)
                choice.kind = rollScale::Choice::Kind::none;
            else if (chosen >= firstScaleItem)
            {
                const auto& keys = rollScale::customKeys();
                const auto index = static_cast<std::size_t>(chosen - firstScaleItem);
                if (index >= keys.size())
                    return;
                choice.kind = rollScale::Choice::Kind::custom;
                choice.key = keys[index];
            }
            safe->chooseScale(choice);
        });
}

void CanvasPanel::paintRollNote(juce::Graphics& g,
                                juce::Rectangle<int> rect,
                                juce::Colour channel,
                                const domain::Note& note) const
{
    const auto radius = static_cast<float>(tokens_.integer("metric.canvas.noteRadius"));
    const auto body = rect.toFloat();
    g.setColour(channel);
    g.fillRoundedRectangle(body, radius);
    g.setColour(channel.darker());
    g.drawRoundedRectangle(body.reduced(static_cast<float>(tokens_.integer("stroke.hairline")) / 2.0f),
                           radius,
                           static_cast<float>(tokens_.integer("stroke.hairline")));

    // The velocity: a bar along the top, as long as the note is loud.
    const auto amount = static_cast<float>(note.velocity - domain::Note::lowestVelocity) /
                        static_cast<float>(domain::Note::highestVelocity - domain::Note::lowestVelocity);
    const auto bar = tokens_.integer("metric.canvas.noteVelocityBar");
    g.fillRect(
        body.withHeight(static_cast<float>(bar)).withWidth(body.getWidth() * std::clamp(amount, 0.0f, 1.0f)));

    // A note that glides: a rising stroke at its start, the slide of FL.
    if (note.glide)
    {
        g.setColour(channel.contrasting());
        g.drawLine(body.getX(),
                   body.getBottom(),
                   body.getX() + std::min(body.getWidth(), body.getHeight() * 2.0f),
                   body.getY(),
                   static_cast<float>(tokens_.integer("stroke.hairline")));
        g.setColour(channel.darker());
    }

    // What it sings, under it, from its left edge: a syllable may be longer than its note.
    if (!note.lyric.empty())
    {
        const auto font = lookAndFeel_.typography().sans("font.size.caption", "font.weight.regular");
        g.setColour(tokens_.colour("color.text.primary"));
        g.setFont(font);
        g.drawSingleLineText(juce::String::fromUTF8(note.lyric.c_str()),
                             rect.getX(),
                             rect.getBottom() + juce::roundToInt(font.getAscent()));
        g.setColour(channel.darker());
    }

    // Its name, « do4 », when there is room for it.
    if (rect.getWidth() < tokens_.integer("metric.canvas.noteNameMin") ||
        rect.getHeight() < tokens_.integer("metric.canvas.noteNameRow"))
        return;
    const auto degree = ((note.pitch % 12) + 12) % 12;
    g.setColour(channel.contrasting());
    // rule 9: inside a grid row
    g.setFont(lookAndFeel_.typography().sans("font.size.micro", "font.weight.regular"));
    g.drawText(juce::String::fromUTF8(rollScale::noteName(degree).c_str()) +
                   juce::String(note.pitch / 12 - 1),
               rect.reduced(tokens_.integer("space.xs"), 0),
               juce::Justification::centredLeft,
               false);
}

void CanvasPanel::paintRollKeys(juce::Graphics& g, const BandArea& area) const
{
    // A keyboard against the grid, a key per row, drawn as a piano:
    // the white keys whole, each named on the
    // right — the pitch 60 being do4 — the do in semibold on a grey of its own;
    // the black keys in front of them, three fifths of the width. Rows too short
    // for a name name the do only. A black key is named on itself, under the
    // pointer or held. The scale is said as the grid says it: a white key out of
    // it veiled as its row, the tonic's key an edge of its colour.
    const auto hairline = tokens_.integer("stroke.hairline");
    const auto radius = tokens_.number("radius.sm");
    const auto keys = rollKeysOf(area);
    const auto held =
        heldKey_.has_value() && heldKeyBand_.has_value() && heldKeyBand_->band.track == area.band.track
            ? heldKey_
            : std::nullopt;
    const auto scale = effectiveScale();
    const auto allNamed = area.row >= static_cast<double>(tokens_.integer("metric.canvas.noteNameRow"));
    const auto rowOf = [&](int pitch)
    {
        const auto fromTop = static_cast<double>(area.band.high - pitch);
        const auto top = area.area.getY() + static_cast<int>(std::lround(fromTop * area.row));
        const auto bottom = area.area.getY() + static_cast<int>(std::lround((fromTop + 1.0) * area.row));
        return juce::Rectangle<int>{keys.getX(), top, keys.getWidth(), std::max(1, bottom - top)};
    };
    // A black key's outline: short and rounded, as it is drawn.
    const auto blackOf = [&](int pitch)
    {
        const auto key = rowOf(pitch);
        return key.withWidth(key.getWidth() * 3 / 5).withTrimmedBottom(hairline);
    };
    const auto tonicEdge = [&](juce::Rectangle<int> key)
    {
        g.setColour(tokens_.colour("color.roll.tonic"));
        g.fillRect(key.withWidth(tokens_.integer("metric.canvas.rollTonicEdge")));
    };
    const auto name = [&](int pitch, juce::Rectangle<int> key, const char* colour, bool semibold)
    {
        const auto degree = ((pitch % 12) + 12) % 12;
        // rule 9: inside a grid row
        g.setFont(lookAndFeel_.typography().sans("font.size.micro",
                                                 semibold ? "font.weight.semibold" : "font.weight.regular"));
        g.setColour(tokens_.colour(colour));
        g.drawText(juce::String::fromUTF8(rollScale::noteName(degree).c_str()) + juce::String(pitch / 12 - 1),
                   key.reduced(tokens_.integer("space.xs"), 0),
                   juce::Justification::centredRight,
                   false);
    };

    // The white keys, under the black ones: whole, the do on its grey, a line
    // between two of them (in the middle of a black key's row, where they meet).
    for (auto pitch = area.band.high; pitch >= area.band.low; --pitch)
    {
        const auto key = rowOf(pitch);
        const auto degree = ((pitch % 12) + 12) % 12;
        g.setColour(tokens_.colour(degree == 0 ? "color.roll.keyOctave" : "color.roll.keyWhite"));
        g.fillRect(key);
        g.setColour(tokens_.colour("color.border.hairline"));
        if (isBlackKey(pitch))
            g.fillRect(key.getX(), key.getCentreY(), key.getWidth(), hairline);
        else if (pitch > area.band.low && !isBlackKey(pitch - 1))
            g.fillRect(key.getX(), key.getBottom() - hairline, key.getWidth(), hairline);
        if (isBlackKey(pitch))
            continue;
        if (scale.has_value() && !domain::generation::inScale(pitch, *scale))
        {
            g.setColour(tokens_.colour("color.grid.outOfKey"));
            g.fillRect(key);
        }
        if (held == pitch)
        {
            g.setColour(tokens_.colour("color.accent.primary"));
            g.fillRect(key);
        }
        else if (hoverKey_ == pitch)
        {
            g.setColour(tokens_.colour("color.roll.keyHover"));
            g.fillRect(key);
        }
        if (scale.has_value() && rollScale::isTonic(pitch, *scale))
            tonicEdge(key);
        if (held == pitch)
            name(pitch, key, "color.accent.onPrimary", degree == 0);
        else if (allNamed || degree == 0 || hoverKey_ == pitch)
            name(pitch, key, "color.roll.keyBlack", degree == 0);
    }

    // The black keys over them.
    for (auto pitch = area.band.high; pitch >= area.band.low; --pitch)
    {
        if (!isBlackKey(pitch))
            continue;
        const auto key = blackOf(pitch).toFloat();
        g.setColour(tokens_.colour(held == pitch ? "color.accent.primary" : "color.roll.keyBlack"));
        g.fillRoundedRectangle(key, radius);
        if (held != pitch && hoverKey_ == pitch)
        {
            g.setColour(tokens_.colour("color.roll.keyHover"));
            g.fillRoundedRectangle(key, radius);
        }
        if (scale.has_value() && rollScale::isTonic(pitch, *scale))
            tonicEdge(blackOf(pitch));
        if (held == pitch)
            name(pitch, blackOf(pitch), "color.accent.onPrimary", false);
        else if (hoverKey_ == pitch)
            name(pitch, blackOf(pitch), "color.roll.keyWhite", false);
    }
}

std::optional<int> CanvasPanel::litBlackKey() const
{
    if (!rollShown())
        return std::nullopt;
    const auto held =
        heldKey_.has_value() && heldKeyBand_.has_value() && heldKeyBand_->band.track == roll_->track
            ? heldKey_
            : std::nullopt;
    const auto lit = held.has_value() ? held : hoverKey_;
    if (lit.has_value() && isBlackKey(*lit))
        return lit;
    return std::nullopt;
}

juce::Rectangle<int> CanvasPanel::keysRepaintArea() const
{
    // The keyboard; a black key is named on itself.
    return headerArea();
}

bool CanvasPanel::canvasKey(const juce::KeyPress& key)
{
    // A trial of « Humaniser avec Proof »: Échap refuses it.
    if (key == juce::KeyPress::escapeKey && humanize_.has_value())
    {
        endHumanize(false);
        return true;
    }
    if (key == juce::KeyPress{'h', juce::ModifierKeys::ctrlModifier, 0} && !pickedNotes_.empty())
    {
        startHumanize();
        return true;
    }
    if (key == juce::KeyPress{'l', juce::ModifierKeys::ctrlModifier, 0} && !pickedNotes_.empty())
    {
        editLyrics();
        return true;
    }
    // Alt+G: the picked notes glide, or, when all of them already do, no longer do.
    if (key == juce::KeyPress{'g', juce::ModifierKeys::altModifier, 0} && !pickedNotes_.empty())
    {
        std::vector<std::pair<domain::ClipId, std::vector<domain::NoteId>>> rows;
        bool allGlide = true;
        for (const auto& picked : pickedNotes_)
        {
            const auto* clip = state_.findClip(picked.clip);
            if (clip == nullptr)
                continue;
            const auto note = std::find_if(clip->notes.begin(),
                                           clip->notes.end(),
                                           [&](const domain::Note& n) { return n.id == picked.note; });
            if (note == clip->notes.end())
                continue;
            allGlide = allGlide && note->glide;
            auto row =
                std::find_if(rows.begin(), rows.end(), [&](const auto& r) { return r.first == picked.clip; });
            if (row == rows.end())
                row = rows.insert(rows.end(), {picked.clip, {}});
            if (std::find(row->second.begin(), row->second.end(), picked.note) == row->second.end())
                row->second.push_back(picked.note);
        }
        if (rows.empty())
            return true;
        std::vector<std::unique_ptr<domain::Command>> commands;
        for (auto& [clip, notes] : rows)
            commands.push_back(std::make_unique<domain::SetNoteGlide>(clip, std::move(notes), !allGlide));
        static_cast<void>(
            executeNotes(std::move(commands), allGlide ? tr("ne plus glisser") : tr("glisser")));
        repaint();
        return true;
    }

    // Alt+V, as FL: the other channels' notes under the roll's, shown or hidden.
    if (key == juce::KeyPress{'v', juce::ModifierKeys::altModifier, 0})
    {
        ghostsShown_ = !ghostsShown_;
        ++version_;
        repaint();
        return true;
    }

    if (key == juce::KeyPress::escapeKey && roll_.has_value())
    {
        // In the big window, Échap brings the roll back unfolded in its band; a
        // second Échap, there, folds it.
        if (inWindow_)
            rollWindow_.attach();
        else
            closeRoll();
        return true;
    }

    // Ctrl+X: copied, then retired as Delete does (as FL).
    const auto cut = key == juce::KeyPress{'x', juce::ModifierKeys::ctrlModifier, 0};
    if (!pickedNotes_.empty() && (cut || key == juce::KeyPress{juce::KeyPress::deleteKey} ||
                                  key == juce::KeyPress{juce::KeyPress::backspaceKey}))
    {
        if (cut)
            copyPickedNotes();
        std::vector<std::unique_ptr<domain::Command>> commands;
        for (const auto& picked : pickedNotes_)
            commands.push_back(std::make_unique<domain::RemoveNote>(picked.clip, picked.note));
        if (executeNotes(std::move(commands),
                         tr(cut ? "couper{1| une note| des notes}" : "retirer{1| une note| des notes}",
                            pickedNotes_.size())))
            pickedNotes_.clear();
        return true;
    }

    const auto ctrl = juce::ModifierKeys::ctrlModifier;
    if (key == juce::KeyPress{'a', ctrl, 0})
    {
        pickAll();
        return true;
    }
    if (key == juce::KeyPress{'c', ctrl, 0} && !pickedNotes_.empty())
    {
        copyPickedNotes();
        return true;
    }
    if (key == juce::KeyPress{'b', ctrl, 0} && !pickedNotes_.empty())
    {
        duplicatePickedNotes();
        return true;
    }
    // Notes copied last, or the piano roll unfolded: Ctrl+V pastes notes or
    // nothing, never the blocks of an older copy at the playhead, out of sight.
    if (key == juce::KeyPress{'v', ctrl, 0} && (lastCopyWasNotes_ || clipboard_.empty() || roll_.has_value()))
    {
        static_cast<void>(pasteNotesUnderHand());
        return true;
    }

    if (!pickedNotes_.empty() && key == juce::KeyPress{'q', ctrl, 0})
    {
        editPickedNotes(tr("quantifier"),
                        [grid = keyStep()](domain::ClipId clip, std::vector<domain::NoteId> notes)
                            -> std::unique_ptr<domain::Command>
                        { return std::make_unique<domain::QuantizeNotes>(clip, std::move(notes), grid); });
        return true;
    }

    // FL's arrows: a semitone, alone or with Shift,
    // an octave with Ctrl; Shift with ← and → a step aside. While the computer's
    // keyboard plays a track, ← and → alone change its octave; with Shift held,
    // it leaves them to the notes (TypingKeyboard).
    if (!pickedNotes_.empty())
    {
        std::optional<noteArrows::Arrow> arrow;
        if (key.getKeyCode() == juce::KeyPress::upKey)
            arrow = noteArrows::Arrow::up;
        else if (key.getKeyCode() == juce::KeyPress::downKey)
            arrow = noteArrows::Arrow::down;
        else if (key.getKeyCode() == juce::KeyPress::leftKey)
            arrow = noteArrows::Arrow::left;
        else if (key.getKeyCode() == juce::KeyPress::rightKey)
            arrow = noteArrows::Arrow::right;
        const auto& mods = key.getModifiers();
        const auto asked =
            arrow.has_value()
                ? noteArrows::ask(*arrow, mods.isShiftDown(), mods.isCtrlDown(), mods.isAltDown(), keyStep())
                : std::nullopt;
        if (asked.has_value() && asked->semitones != 0)
        {
            const auto semitones = asked->semitones;
            editPickedNotes(
                tr("transposer"),
                [semitones](domain::ClipId clip,
                            std::vector<domain::NoteId> notes) -> std::unique_ptr<domain::Command>
                { return std::make_unique<domain::TransposeNotes>(clip, std::move(notes), semitones); });
            return true;
        }
        if (asked.has_value())
        {
            stepPickedNotes(asked->beats);
            return true;
        }
    }

    // Escape lets go of the picked notes, and only that: the whole song is
    // Shift+F, as everywhere.
    if (key == juce::KeyPress{juce::KeyPress::escapeKey} && !pickedNotes_.empty())
    {
        pickedNotes_.clear();
        repaint();
        return true;
    }
    return false;
}

// --- a track added to a pattern ------------------------------------------------------

std::vector<domain::TrackId> CanvasPanel::channelsMissingFrom(const std::vector<CanvasBand>& bands) const
{
    std::vector<domain::TrackId> missing;
    for (const auto& track : state_.tracks())
    {
        if (std::none_of(bands.begin(),
                         bands.end(),
                         [&track](const CanvasBand& band) { return band.track == track.id; }))
            missing.push_back(track.id);
    }
    return missing;
}

std::vector<domain::TrackId> CanvasPanel::channelsMissingFrom(const domain::Pattern& pattern) const
{
    std::vector<domain::TrackId> missing;
    for (const auto& track : state_.tracks())
    {
        if (pattern.findClipForTrack(track.id) == nullptr)
            missing.push_back(track.id);
    }
    return missing;
}

int CanvasPanel::addBandOf(int lane, const std::vector<CanvasBand>& bands) const
{
    // Never over the unfolded roll: its 20 px went to the rows, and the roll's
    // « Canal » menu already lists the whole rack.
    if (!notesGrabbable() || lane < 0 || lane >= freeLaneCount() || bands.empty() ||
        rollOn(lane).has_value() || channelsMissingFrom(bands).empty())
        return 0;
    return tokens_.integer("metric.canvas.addBand");
}

juce::Rectangle<int> CanvasPanel::addBandArea(int lane) const
{
    const auto bands = bandsOfLane(lane);
    const auto height = addBandOf(lane, bands);
    const auto areas = bandAreas(lane);
    if (height == 0 || areas.empty())
        return {};
    const auto grid = gridArea();
    auto bottom = 0;
    for (const auto& area : areas)
        bottom = std::max(
            {bottom, area.area.getBottom(), area.velocity.isEmpty() ? 0 : area.velocity.getBottom()});
    return {grid.getX(), bottom, grid.getWidth(), height};
}

std::optional<juce::Rectangle<int>> CanvasPanel::addBandIn(domain::PlacementId placementId) const
{
    const auto placement = shownPlacement(placementId);
    if (!placement.has_value())
        return std::nullopt;
    const auto lane = shownLaneIndex(placement->laneId);
    const auto* pattern = state_.findPattern(placement->patternId);
    if (!lane || pattern == nullptr)
        return std::nullopt;
    const auto area = addBandArea(*lane);
    if (area.isEmpty())
        return std::nullopt;
    return area.withLeft(xForBeat(placement->startBeats))
        .withRight(xForBeat(placement->startBeats + state_.playedLength(*placement)));
}

bool CanvasPanel::addBandMouseDown(const juce::MouseEvent& event)
{
    const auto point = event.getPosition();
    const auto lane = laneAtY(point.getY());
    if (lane < 0 || lane >= freeLaneCount() || !addBandArea(lane).contains(point))
        return false;
    // Only in a block: outside them the line is empty, and a click there lays
    // a block (the band of the chosen channel makes the
    // lines of its pattern taller, the strip with them).
    const auto hit = itemAt(point);
    if (!hit.has_value() || hit->audio)
        return false;
    const auto placement = shownPlacement(domain::PlacementId::parse(hit->id).value());
    if (!placement.has_value())
        return true;

    showAddChannelMenu(placement->patternId, juce::PopupMenu::Options{}.withMousePosition());
    return true;
}

void CanvasPanel::showAddChannelMenu(domain::PatternId patternId, juce::PopupMenu::Options options)
{
    const auto* pattern = state_.findPattern(patternId);
    if (pattern == nullptr)
        return;
    const auto missing = channelsMissingFrom(*pattern);
    juce::PopupMenu menu;
    menu.addSectionHeader(tr("Ajouter au pattern"));
    for (std::size_t index = 0; index < missing.size(); ++index)
    {
        const auto* track = state_.findTrack(missing[index]);
        menu.addItem(static_cast<int>(index) + 1,
                     juce::String::fromUTF8(track != nullptr ? track->name.c_str() : "?"));
    }

    juce::Component::SafePointer<CanvasPanel> safe{this};
    menu.showMenuAsync(std::move(options),
                       [safe, missing, patternId](int chosen)
                       {
                           if (safe == nullptr || chosen < 1 || chosen > static_cast<int>(missing.size()))
                               return;
                           auto row = patternEditing::rowFor(
                               safe->state_, patternId, missing[static_cast<std::size_t>(chosen - 1)]);
                           if (row.opening.empty())
                               return;
                           domain::GroupOptions group{};
                           group.label = tr("ajouter une piste au pattern");
                           static_cast<void>(safe->bus_.executeGroup(std::move(row.opening), group));
                       });
}

void CanvasPanel::paintAddBand(juce::Graphics& g,
                               int lane,
                               juce::Rectangle<int> block,
                               juce::Rectangle<int> content) const
{
    const auto area = addBandArea(lane).getIntersection(block).getIntersection(content);
    if (area.isEmpty())
        return;
    g.setColour(tokens_.colour("color.surface.raised"));
    g.fillRect(area);

    // A plus of the accent, then the words, in the colour of a control in use
    // (it was small grey text, and out of sight).
    auto row = area.reduced(tokens_.integer("space.sm"), 0);
    const auto side = static_cast<float>(row.getHeight()) / 2.0f;
    const auto plus = row.removeFromLeft(static_cast<int>(side)).toFloat().withSizeKeepingCentre(side, side);
    g.setColour(tokens_.colour("color.accent.primary"));
    g.drawLine(
        plus.getX(), plus.getCentreY(), plus.getRight(), plus.getCentreY(), tokens_.number("stroke.focus"));
    g.drawLine(
        plus.getCentreX(), plus.getY(), plus.getCentreX(), plus.getBottom(), tokens_.number("stroke.focus"));
    row.removeFromLeft(tokens_.integer("space.xs"));
    g.setColour(tokens_.colour("color.text.primary"));
    g.setFont(lookAndFeel_.typography().sans("font.size.caption", "font.weight.regular"));
    g.drawText(tr("Ajouter un canal"), row, juce::Justification::centredLeft, true);
}

// --- the channel menu of the roll ----------------------------------------------

const domain::Pattern* CanvasPanel::rolledPattern() const
{
    if (!roll_.has_value())
        return nullptr;
    const auto laid = [this](const domain::Pattern& pattern)
    {
        return std::any_of(state_.arrangement().begin(),
                           state_.arrangement().end(),
                           [&](const domain::Placement& placed)
                           { return placed.laneId == roll_->lane && placed.patternId == pattern.id; });
    };
    // The pattern being edited, when it is on the roll's line: a line may carry
    // blocks of several, and the roll was unfolded in one of them.
    if (const auto* shown = patternEditing::current(state_, selection_); shown != nullptr && laid(*shown))
        return shown;
    for (const auto& placed : state_.arrangement())
    {
        if (placed.laneId == roll_->lane)
            return state_.findPattern(placed.patternId);
    }
    return nullptr;
}

std::vector<domain::TrackId> CanvasPanel::rollChannels() const
{
    std::vector<domain::TrackId> channels;
    if (rolledPattern() != nullptr)
        for (const auto& track : state_.tracks())
            channels.push_back(track.id);
    return channels;
}

bool CanvasPanel::rollChannelPlays(domain::TrackId track) const
{
    const auto* pattern = rolledPattern();
    const auto* clip = pattern != nullptr ? pattern->findClipForTrack(track) : nullptr;
    return clip != nullptr && !clip->notes.empty();
}

bool CanvasPanel::channelWheel(const juce::MouseEvent& event, const juce::MouseWheelDetails& wheel)
{
    const auto button = channelButtonBounds();
    if (!button.has_value() || !button->contains(event.getPosition()) || wheel.deltaY == 0.0f)
        return false;
    // As FL: the channels with notes in the pattern; with Ctrl, every one.
    std::vector<domain::TrackId> channels;
    for (const auto track : rollChannels())
        if (event.mods.isCtrlDown() || rollChannelPlays(track) || track == roll_->track)
            channels.push_back(track);
    const auto at = std::find(channels.begin(), channels.end(), roll_->track);
    const auto lane = shownLaneIndex(roll_->lane);
    if (at == channels.end() || channels.size() < 2 || !lane.has_value())
        return true;
    const auto index = static_cast<std::ptrdiff_t>(at - channels.begin());
    const auto count = static_cast<std::ptrdiff_t>(channels.size());
    const auto next = (index + (wheel.deltaY < 0.0f ? 1 : -1) + count) % count;
    openRoll(*lane, channels[static_cast<std::size_t>(next)], gridArea().getCentre());
    return true;
}

void CanvasPanel::paintChannelChevron(juce::Graphics& g, juce::Rectangle<int> area) const
{
    // A chevron pointing down: it opens a menu.
    const auto side = std::min(area.getWidth(), area.getHeight());
    paintIcon(g,
              Icon::chevronDown,
              area.withSizeKeepingCentre(side, side).toFloat(),
              tokens_.colour("color.text.secondary"));
}

void CanvasPanel::showChannelMenu()
{
    const auto button = channelButtonBounds();
    const auto* pattern = rolledPattern();
    if (!button.has_value() || pattern == nullptr)
        return;

    // FL's « Target channel »: every channel of the rack, ticked when it plays in the
    // pattern, the roll's own in the accent. One without notes takes the roll; its first note opens its
    // row, as « + Ajouter un canal au pattern… » did.
    const auto channels = rollChannels();
    juce::PopupMenu menu;
    for (std::size_t index = 0; index < channels.size(); ++index)
    {
        const auto* track = state_.findTrack(channels[index]);
        juce::PopupMenu::Item item{juce::String::fromUTF8(track != nullptr ? track->name.c_str() : "?")};
        item.itemID = static_cast<int>(index) + 1;
        item.isTicked = rollChannelPlays(channels[index]);
        if (channels[index] == roll_->track)
            item.colour = tokens_.colour("color.accent.primary");
        menu.addItem(item);
    }

    const auto target = localAreaToGlobal(*button);
    const auto patternId = pattern->id;
    // The line by its identifier: the menu does not block the message thread, and
    // a line can go (a phrase to the copilot) or another come above it meanwhile.
    const auto lineOfRoll = roll_->lane;
    juce::Component::SafePointer<CanvasPanel> safe{this};
    menu.showMenuAsync(juce::PopupMenu::Options{}.withTargetComponent(this).withTargetScreenArea(target),
                       [safe, channels, patternId, lineOfRoll](int chosen)
                       {
                           if (safe == nullptr || chosen < 1 || chosen > static_cast<int>(channels.size()))
                               return;
                           const auto channel = channels[static_cast<std::size_t>(chosen - 1)];
                           const auto lane = safe->shownLaneIndex(lineOfRoll);
                           if (!lane.has_value() || safe->state_.findTrack(channel) == nullptr)
                               return;
                           // The roll goes to that channel: its middle in the middle, the
                           // others of the pattern left in outline; the pattern stays the one
                           // edited, so a channel without a row has its band on the line.
                           if (safe->state_.findPattern(patternId) != nullptr)
                               safe->selection_.selectPattern(patternId);
                           safe->openRoll(*lane, channel, safe->gridArea().getCentre());
                       });
}

// --- « Humaniser avec Proof » --------------------------------------------------------

namespace
{

juce::String feelName(domain::humanize::Feel feel)
{
    switch (feel)
    {
    case domain::humanize::Feel::chords:
        return tr("accords");
    case domain::humanize::Feel::melody:
        return tr("mélodie");
    case domain::humanize::Feel::bass:
        return tr("basse");
    case domain::humanize::Feel::kick:
        return tr("kick");
    case domain::humanize::Feel::snare:
        return tr("snare");
    case domain::humanize::Feel::hats:
        return tr("charleston");
    case domain::humanize::Feel::percussion:
        return tr("percussions");
    }
    return {};
}

constexpr std::array<domain::humanize::Feel, 7> feels{domain::humanize::Feel::chords,
                                                      domain::humanize::Feel::melody,
                                                      domain::humanize::Feel::bass,
                                                      domain::humanize::Feel::kick,
                                                      domain::humanize::Feel::snare,
                                                      domain::humanize::Feel::hats,
                                                      domain::humanize::Feel::percussion};

} // namespace

void CanvasPanel::startHumanize()
{
    beginHumanize(pickedNotes_, false);
}

void CanvasPanel::beginHumanize(std::vector<PickedNote> notes, bool fromProof)
{
    if (notes.empty())
        return;
    if (humanize_.has_value())
        endHumanize(true);
    eraseSuite(); // the trial's keys are its own
    HumanizeTrial trial;
    trial.notes = std::move(notes);
    trial.fromProof = fromProof;
    // The chance is drawn here, by the caller, once a trial: the rules are a pure function of it.
    trial.seed = static_cast<std::uint64_t>(juce::Random::getSystemRandom().nextInt64());
    humanize_ = std::move(trial);
    applyHumanize();
    if (!humanize_.has_value())
        return;

    // Heard at once, the pattern alone, as « Arranger comme la référence » is.
    const auto placement = shownPlacement(humanize_->notes.front().placement);
    if (placement.has_value())
    {
        static_cast<void>(bus_.execute(
            std::make_unique<domain::TransportSetMode>(domain::PlayMode::pattern, placement->patternId)));
        if (!clock_.isPlaying())
            static_cast<void>(bus_.execute(std::make_unique<domain::TransportPlay>()));
    }
    publishTrial();
    repaint();
}

bool CanvasPanel::humanizeCurrent() const
{
    // The history as the trial left it: its entry on top of the stack it went to. An entry of anyone
    // else's since closes the trial untouched.
    return humanize_.has_value() && humanize_->group.has_value() &&
           (humanize_->after ? bus_.undoGroup() : bus_.redoGroup()) == humanize_->group;
}

void CanvasPanel::applyHumanize()
{
    auto& trial = *humanize_;
    // The last application taken back first: the rules start from where the notes were.
    if (trial.applied)
    {
        if (!humanizeCurrent())
        {
            humanize_.reset();
            repaint();
            return;
        }
        if (trial.after)
            static_cast<void>(bus_.undo());
        trial.applied = false;
        trial.after = false;
    }

    std::vector<std::unique_ptr<domain::Command>> commands;
    std::optional<domain::humanize::Feel> shown;
    std::vector<domain::ClipId> rows;
    for (const auto& one : trial.notes)
        if (std::find(rows.begin(), rows.end(), one.clip) == rows.end())
            rows.push_back(one.clip);
    for (const auto rowId : rows)
    {
        std::vector<domain::NoteId> picked;
        for (const auto& one : trial.notes)
            if (one.clip == rowId)
                picked.push_back(one.note);
        // The same rules, in one place, as the MCP door's notes.humanize.
        for (auto& command : domain::humanize::rowCommands(
                 state_, rowId, picked, trial.feel, trial.amount, trial.seed, &shown))
            commands.push_back(std::move(command));
    }
    trial.shown = shown;
    if (commands.empty())
    {
        repaint();
        return;
    }

    // One entry; what it did said in the history: the feel and the amount (the values are in the commands,
    // a replay needs nothing else). The pattern's length is not touched.
    domain::GroupOptions group{};
    group.label = tr("humaniser {1}", humanizeLine());
    if (bus_.executeGroup(std::move(commands), group).ok())
    {
        trial.applied = true;
        trial.after = true;
        trial.group = bus_.undoGroup();
    }
    repaint();
}

std::string CanvasPanel::humanizeLine() const
{
    const auto& trial = *humanize_;
    return tr(
        "{1}{1| note| notes} · {2} · {3} %",
        trial.notes.size(),
        feelName(trial.feel.value_or(trial.shown.value_or(domain::humanize::Feel::melody))).toStdString(),
        static_cast<int>(std::lround(trial.amount * 100.0)));
}

void CanvasPanel::toggleHumanize()
{
    // « Avant » undoes the entry, « Après » does it again: heard at the same level, nothing copied.
    // Nothing applied (an amount that moves nothing): nothing to hear before or after.
    if (humanize_->applied && humanizeCurrent())
    {
        if (humanize_->after ? bus_.undo().ok() : bus_.redo().ok())
            humanize_->after = !humanize_->after;
    }
    else if (humanize_->applied)
        humanize_.reset();
    repaint();
}

void CanvasPanel::endHumanize(bool keep)
{
    if (!humanize_.has_value())
        return;
    if (humanize_->applied && humanizeCurrent())
    {
        if (keep && !humanize_->after)
            static_cast<void>(bus_.redo());
        else if (!keep && humanize_->after)
            static_cast<void>(bus_.undo());
        // What is kept orders the Proof panel's doors, wherever the trial came from.
        if (keep)
            proof_.count(proof::key(proof::Action::humanize));
    }
    humanize_.reset();
    publishTrial();
    repaint(getLocalBounds().removeFromTop(toolRowHeight()));
}

juce::Rectangle<int> CanvasPanel::humanizeArea() const
{
    if (!humanize_.has_value())
        return {};
    // In the roll bar's place while the trial lasts: its controls are what the hand needs then. At most the
    // zone's width, by « Garder ».
    const auto plan = toolRowOf();
    auto row = getLocalBounds().removeFromTop(toolRowHeight());
    row = row.withLeft(toolRow::toolsRight(plan) + plan.gap)
              .withRight(toolRow::barRight(plan))
              .withTrimmedTop(tokens_.integer("space.xs"))
              .withTrimmedBottom(tokens_.integer("space.xs"));
    const auto widest = tokens_.integer("metric.playlist.stemsStatusWidth");
    return row.getWidth() > widest ? row.withLeft(row.getRight() - widest) : row;
}

juce::Rectangle<int> CanvasPanel::humanizeFeelButton() const
{
    auto area = humanizeArea();
    return area.removeFromLeft(area.getWidth() * 9 / 20);
}

juce::Rectangle<int> CanvasPanel::humanizeAmountButton() const
{
    auto area = humanizeArea();
    area.removeFromLeft(area.getWidth() * 9 / 20);
    return area.removeFromLeft(area.getWidth() * 4 / 11);
}

juce::Rectangle<int> CanvasPanel::humanizeToggleButton() const
{
    auto area = humanizeArea();
    area.removeFromLeft(area.getWidth() * 9 / 20);
    area.removeFromLeft(area.getWidth() * 4 / 11);
    return area;
}

bool CanvasPanel::takeIsOffered() const
{
    // Never over another decision: a trial, a separation, the arrangement's question. The group alone: asked
    // at each image, the take's notes are copied only by the click.
    if (humanize_.has_value() || stems_.stage() != StemHost::Stage::idle || direction_.arrangementPending())
        return false;
    const auto group = live_.writtenTakeGroup();
    return group.has_value() && group != takeLeft_;
}

std::optional<LiveHost::WrittenTake> CanvasPanel::takeOffered() const
{
    if (!takeIsOffered())
        return std::nullopt;
    auto take = live_.writtenTake();
    if (!take.has_value() || take->rows.empty())
        return std::nullopt;
    return take;
}

juce::String CanvasPanel::takeGridText() const
{
    const auto& step = magnet::choiceOf(rollMagnet_, magnet::rollDefault);
    // Without a magnet the roll writes anywhere; the take is set on its default, the sixteenth.
    const auto key = step.beats > 0.0 ? step.key : magnet::rollDefault;
    return tr("Caler sur la grille ({1})", std::string{key});
}

int CanvasPanel::takeWordWidth(const juce::String& word) const
{
    const auto font = lookAndFeel_.typography().sans("font.size.caption", "font.weight.regular");
    return juce::GlyphArrangement::getStringWidthInt(font, word) + tokens_.integer("space.md") * 2;
}

juce::Rectangle<int> CanvasPanel::takeGridButton() const
{
    if (!takeIsOffered())
        return {};
    return decisionArea().removeFromLeft(takeWordWidth(takeGridText()));
}

juce::Rectangle<int> CanvasPanel::takeLeaveButton() const
{
    if (!takeIsOffered())
        return {};
    return decisionArea().removeFromRight(takeWordWidth(tr("Laisser")));
}

void CanvasPanel::paintTakeOffer(juce::Graphics& g) const
{
    const auto grid = takeGridButton();
    if (grid.isEmpty())
        return;
    // The offer is the accent's (accent.fill, a filled pill), « Laisser » a plain word beside it.
    const auto pill = grid.reduced(tokens_.integer("space.xxs")).toFloat();
    g.setColour(tokens_.colour("color.accent.fill"));
    g.fillRoundedRectangle(pill, pill.getHeight() / 2.0f);
    g.setFont(lookAndFeel_.typography().sans("font.size.caption", "font.weight.regular"));
    g.setColour(tokens_.colour("color.accent.onFill"));
    g.drawText(takeGridText(), grid, juce::Justification::centred, false);
    g.setColour(tokens_.colour("color.text.secondary"));
    g.drawText(tr("Laisser"), takeLeaveButton(), juce::Justification::centred, false);
}

bool CanvasPanel::takeMouseDown(juce::Point<int> point)
{
    const auto take = takeOffered();
    if (!take.has_value())
        return false;
    if (takeLeaveButton().contains(point))
    {
        takeLeft_ = take->group;
        repaint();
        return true;
    }
    if (!takeGridButton().contains(point))
        return false;
    const auto& step = magnet::choiceOf(rollMagnet_, magnet::rollDefault);
    const auto& used = step.beats > 0.0 ? step : magnet::choiceOf(magnet::rollDefault, magnet::rollDefault);
    std::vector<std::unique_ptr<domain::Command>> commands;
    for (const auto& [row, notes] : take->rows)
        commands.push_back(std::make_unique<domain::QuantizeNotes>(row, notes, used.beats));
    domain::GroupOptions group{};
    group.label = tr("caler la prise au {1}", std::string{used.key});
    static_cast<void>(bus_.executeGroup(std::move(commands), group));
    repaint();
    return true;
}

juce::Rectangle<int> CanvasPanel::humanizeKeepButton() const
{
    if (!humanize_.has_value())
        return {};
    return decisionArea().removeFromLeft(tokens_.integer("metric.playlist.headerWidth") / 2);
}

juce::Rectangle<int> CanvasPanel::humanizeRefuseButton() const
{
    if (!humanize_.has_value())
        return {};
    return decisionArea().removeFromRight(tokens_.integer("metric.playlist.headerWidth") / 2);
}

void CanvasPanel::paintHumanize(juce::Graphics& g) const
{
    if (!humanize_.has_value())
        return;
    g.setFont(lookAndFeel_.typography().sans("font.size.caption", "font.weight.regular"));
    g.setColour(tokens_.colour("color.text.primary"));
    for (const auto& [button, text] :
         {std::pair{humanizeKeepButton(), tr("Garder")}, std::pair{humanizeRefuseButton(), tr("Refuser")}})
        g.drawText(text, button, juce::Justification::centred, false);
    if (humanizeArea().isEmpty())
        return;
    g.setColour(tokens_.colour("color.state.selected"));
    g.fillRect(humanizeArea());
    const auto margin = tokens_.integer("space.xs");
    g.setColour(tokens_.colour("color.text.primary"));
    g.drawText(
        tr("Humaniser : {1} ▾",
           feelName(humanize_->feel.value_or(humanize_->shown.value_or(domain::humanize::Feel::melody)))),
        humanizeFeelButton().reduced(margin, 0),
        juce::Justification::centredLeft,
        true);
    g.drawText(juce::String{domain::percent(static_cast<int>(std::lround(humanize_->amount * 100.0)))},
               humanizeAmountButton(),
               juce::Justification::centred,
               false);
    // What is heard, and the word that changes it.
    g.drawText(tr(humanize_->after ? "Après · écouter avant" : "Avant · écouter après"),
               humanizeToggleButton().reduced(margin, 0),
               juce::Justification::centredRight,
               true);
}

bool CanvasPanel::humanizeMouseDown(juce::Point<int> point)
{
    if (!humanize_.has_value())
        return false;
    if (humanizeKeepButton().contains(point) || humanizeRefuseButton().contains(point))
    {
        endHumanize(humanizeKeepButton().contains(point));
        return true;
    }
    if (humanizeFeelButton().contains(point))
    {
        showHumanizeFeelMenu();
        return true;
    }
    if (humanizeAmountButton().contains(point))
    {
        // « un peu ··· beaucoup », a click a step: 10, 25, 50, 100 %.
        constexpr std::array<double, 4> steps{0.10, 0.25, 0.50, 1.00};
        const auto next = std::find_if(
            steps.begin(), steps.end(), [this](double step) { return step > humanize_->amount + 1e-9; });
        humanize_->amount = next != steps.end() ? *next : steps.front();
        applyHumanize();
        return true;
    }
    if (humanizeToggleButton().contains(point))
    {
        toggleHumanize();
        return true;
    }
    return humanizeArea().contains(point);
}

bool CanvasPanel::humanizeWheel(const juce::MouseEvent& event, const juce::MouseWheelDetails& wheel)
{
    if (!humanize_.has_value() || !humanizeAmountButton().contains(event.getPosition()) ||
        wheel.deltaY == 0.0f)
        return false;
    humanize_->amount = std::clamp(humanize_->amount + (wheel.deltaY > 0.0f ? 0.05 : -0.05), 0.05, 1.0);
    applyHumanize();
    return true;
}

void CanvasPanel::showHumanizeFeelMenu()
{
    juce::PopupMenu menu;
    for (std::size_t index = 0; index < feels.size(); ++index)
        menu.addItem(
            static_cast<int>(index) + 1, feelName(feels[index]), true, humanize_->feel == feels[index]);
    juce::Component::SafePointer<CanvasPanel> safe{this};
    menu.showMenuAsync(juce::PopupMenu::Options{}.withTargetComponent(this).withTargetScreenArea(
                           localAreaToGlobal(humanizeFeelButton())),
                       [safe](int chosen)
                       {
                           if (safe == nullptr || !safe->humanize_.has_value() || chosen < 1 ||
                               chosen > static_cast<int>(feels.size()))
                               return;
                           safe->humanize_->feel = feels[static_cast<std::size_t>(chosen - 1)];
                           safe->applyHumanize();
                       });
}

// --- velocities ------------------------------------------------------------------

int CanvasPanel::yForVelocity(juce::Rectangle<int> strip, int velocity) const
{
    const auto handle = tokens_.integer("metric.canvas.velocityHandle");
    const auto lane = strip.withTrimmedTop(handle * 2).withTrimmedBottom(handle);
    const auto amount = static_cast<double>(velocity - domain::Note::lowestVelocity) /
                        static_cast<double>(domain::Note::highestVelocity - domain::Note::lowestVelocity);
    return lane.getBottom() - static_cast<int>(std::lround(amount * lane.getHeight()));
}

int CanvasPanel::velocityAtY(juce::Rectangle<int> strip, int y) const
{
    const auto handle = tokens_.integer("metric.canvas.velocityHandle");
    const auto lane = strip.withTrimmedTop(handle * 2).withTrimmedBottom(handle);
    const auto amount = static_cast<double>(lane.getBottom() - y) / std::max(1, lane.getHeight());
    const auto range = domain::Note::highestVelocity - domain::Note::lowestVelocity;
    return std::clamp(domain::Note::lowestVelocity + static_cast<int>(std::lround(amount * range)),
                      domain::Note::lowestVelocity,
                      domain::Note::highestVelocity);
}

// As in the piano roll: with two picked notes or more in the row, only those.
bool CanvasPanel::velocityEditable(domain::ClipId clip, domain::NoteId note) const
{
    const auto inRow = std::count_if(
        pickedNotes_.begin(), pickedNotes_.end(), [clip](const PickedNote& one) { return one.clip == clip; });
    return inRow < 2 || isPickedNote(note);
}

void CanvasPanel::paintVelocityStrip(juce::Graphics& g,
                                     const domain::Placement& placement,
                                     const domain::Pattern& pattern,
                                     const BandArea& area,
                                     juce::Rectangle<int> clip,
                                     bool stroke) const
{
    const auto strip = area.velocity.getIntersection(clip);
    if (strip.isEmpty())
        return;
    const auto hairline = tokens_.integer("stroke.hairline");

    g.saveState();
    g.reduceClipRegion(strip);
    g.setColour(tokens_.colour("color.surface.sunken"));
    g.fillRect(strip);
    // The guide at 100, the velocity a written note gets.
    g.setColour(tokens_.colour("color.grid.beat"));
    g.fillRect(strip.getX(), yForVelocity(area.velocity, 100), strip.getWidth(), hairline);

    const auto* row = pattern.findClipForTrack(area.band.track);
    if (row != nullptr)
    {
        const auto stem = tokens_.integer("metric.canvas.velocityStem");
        const auto radius = tokens_.number("metric.canvas.velocityHandle");
        for (const auto& note : row->notes)
        {
            if (note.startBeats >= pattern.lengthBeats)
                continue;
            auto velocity = note.velocity;
            if (stroke && velocityStroke_.has_value())
            {
                for (const auto& [id, value] : velocityStroke_->values)
                    if (id == note.id)
                        velocity = value;
            }
            const auto x = xForBeat(originOf(placement) + note.startBeats);
            const auto top = yForVelocity(area.velocity, velocity);
            g.setColour(tokens_.colour(!velocityEditable(row->id, note.id) ? "color.note.fillSoft"
                                       : isPickedNote(note.id)             ? "color.note.selected"
                                                                           : "color.note.fill"));
            g.fillRect(x, top, stem, area.velocity.getBottom() - top);
            g.fillEllipse(juce::Rectangle<float>{radius * 2.0f, radius * 2.0f}.withCentre(juce::Point<float>{
                static_cast<float>(x) + static_cast<float>(stem) / 2.0f, static_cast<float>(top)}));
        }
    }
    g.setColour(tokens_.colour("color.border.hairline"));
    g.fillRect(strip.getX(), area.velocity.getBottom() - hairline, strip.getWidth(), hairline);
    g.restoreState();
}

std::optional<juce::Rectangle<int>> CanvasPanel::velocityStripIn(domain::PlacementId placementId) const
{
    const auto placement = shownPlacement(placementId);
    if (!placement.has_value())
        return std::nullopt;
    const auto lane = shownLaneIndex(placement->laneId);
    if (!lane)
        return std::nullopt;
    for (const auto& area : bandAreas(static_cast<int>(lane.value())))
    {
        if (area.velocity.isEmpty())
            continue;
        const auto* pattern = state_.findPattern(placement->patternId);
        if (pattern == nullptr)
            return std::nullopt;
        const auto left = xForBeat(placement->startBeats);
        const auto right = xForBeat(placement->startBeats + state_.playedLength(*placement));
        const auto grid = gridArea();
        return area.velocity.withLeft(std::max(left, grid.getX()))
            .withRight(std::min(right, grid.getRight()));
    }
    return std::nullopt;
}

std::optional<juce::Point<int>>
CanvasPanel::velocityPointIn(domain::PlacementId placementId, domain::NoteId noteId, int velocity) const
{
    const auto strip = velocityStripIn(placementId);
    const auto placement = shownPlacement(placementId);
    const auto* pattern = placement.has_value() ? state_.findPattern(placement->patternId) : nullptr;
    if (!strip.has_value() || pattern == nullptr)
        return std::nullopt;
    for (const auto& row : pattern->clips)
    {
        for (const auto& note : row.notes)
        {
            if (note.id == noteId)
                return juce::Point<int>{xForBeat(originOf(*placement) + note.startBeats),
                                        yForVelocity(*strip, velocity)};
        }
    }
    return std::nullopt;
}

bool CanvasPanel::velocityMouseDown(const juce::MouseEvent& event)
{
    if (!notesGrabbable() || event.mods.isRightButtonDown() || event.mods.isCtrlDown())
        return false;
    const auto point = event.getPosition();
    const auto lane = laneAtY(point.getY());
    if (lane < 0 || lane >= freeLaneCount())
        return false;

    for (const auto& area : bandAreas(lane))
    {
        if (area.velocity.isEmpty() || !area.velocity.contains(point))
            continue;
        // Outside a block the line is empty: a click there lays one, as on
        // any line (the chosen channel's band and its strip
        // are on every line of the chosen pattern).
        const auto hit = itemAt(point);
        if (!hit.has_value() || hit->audio)
            return false;
        const auto placement = shownPlacement(domain::PlacementId::parse(hit->id).value());
        const auto* pattern = placement.has_value() ? state_.findPattern(placement->patternId) : nullptr;
        const auto* row = pattern != nullptr ? pattern->findClipForTrack(area.band.track) : nullptr;
        if (row == nullptr)
            return true;

        VelocityStroke stroke{};
        stroke.placement = placement->id;
        stroke.pattern = pattern->id;
        stroke.clip = row->id;
        stroke.track = area.band.track;
        stroke.lane = lane;
        stroke.last = point;
        velocityStroke_ = stroke;
        strokeVelocity(point);
        return true;
    }
    return false;
}

// A stem is crossed when the line from the last point to this one passes
// over it, give or take its head: a click next to a stem still reaches it.
void CanvasPanel::strokeVelocity(juce::Point<int> to)
{
    auto& stroke = *velocityStroke_;
    const auto placement = shownPlacement(stroke.placement);
    const auto* pattern = state_.findPattern(stroke.pattern);
    const auto* row = pattern != nullptr ? pattern->findClipForTrack(stroke.track) : nullptr;
    if (!placement.has_value() || row == nullptr)
        return;

    BandArea area{};
    for (const auto& candidate : bandAreas(stroke.lane))
        if (!candidate.velocity.isEmpty())
            area = candidate;
    if (area.velocity.isEmpty())
        return;

    const auto from = stroke.last;
    const auto reach = tokens_.integer("metric.canvas.velocityHandle") * 2;
    const auto left = std::min(from.getX(), to.getX()) - reach;
    const auto right = std::max(from.getX(), to.getX()) + reach;
    for (const auto& note : row->notes)
    {
        if (!velocityEditable(row->id, note.id) || note.startBeats >= pattern->lengthBeats)
            continue;
        const auto x = xForBeat(originOf(*placement) + note.startBeats);
        if (x < left || x > right)
            continue;
        const auto span = to.getX() - from.getX();
        const auto along =
            span == 0 ? 1.0 : std::clamp(static_cast<double>(x - from.getX()) / span, 0.0, 1.0);
        const auto y = static_cast<int>(std::lround(from.getY() + along * (to.getY() - from.getY())));
        const auto velocity = velocityAtY(area.velocity, y);
        const auto found = std::find_if(stroke.values.begin(),
                                        stroke.values.end(),
                                        [&note](const auto& entry) { return entry.first == note.id; });
        // A stem the hand has passed keeps its value: the next segment only
        // reaches it through its margin, at its own start.
        const auto crossed = x >= std::min(from.getX(), to.getX()) && x <= std::max(from.getX(), to.getX());
        if (found == stroke.values.end())
            stroke.values.emplace_back(note.id, velocity);
        else if (crossed)
            found->second = velocity;
    }
    stroke.last = to;
    repaint();
}

void CanvasPanel::commitVelocityStroke()
{
    const auto stroke = std::move(*velocityStroke_);
    velocityStroke_.reset();

    const auto* pattern = state_.findPattern(stroke.pattern);
    const auto* row = pattern != nullptr ? pattern->findClipForTrack(stroke.track) : nullptr;
    if (row == nullptr)
        return;

    std::vector<std::unique_ptr<domain::Command>> commands;
    for (const auto& [id, velocity] : stroke.values)
    {
        const auto found = std::find_if(row->notes.begin(),
                                        row->notes.end(),
                                        [id = id](const domain::Note& note) { return note.id == id; });
        if (found != row->notes.end() && found->velocity != velocity)
            commands.push_back(std::make_unique<domain::SetNoteVelocity>(row->id, id, velocity));
    }
    if (!commands.empty())
    {
        domain::GroupOptions group{};
        group.label = commands.size() > 1 ? tr("vélocités") : tr("vélocité");
        static_cast<void>(bus_.executeGroup(std::move(commands), group));
    }
    repaint();
}

// Alt + wheel on a note: its velocity, a few steps a notch, one entry per
// gesture (the grammar: Alt + wheel tunes what is under the hand). On
// a picked note, every picked note, each by the same steps and each bounded
// on its own (Ctrl + wheel is the zoom).
bool CanvasPanel::velocityWheel(const juce::MouseEvent& event, const juce::MouseWheelDetails& wheel)
{
    if (!event.mods.isAltDown() || event.mods.isCtrlDown() || wheel.deltaY == 0.0f)
        return false;
    catchUp();
    const auto spot = spotAt(event.getPosition());
    if (!spot.has_value() || !spot->note.has_value())
        return false;

    std::vector<std::pair<domain::ClipId, domain::Note>> notes{{spot->clip, *spot->note}};
    if (isPickedNote(spot->note->id))
    {
        notes.clear();
        for (const auto& one : pickedNotes_)
        {
            const auto* clip = state_.findClip(one.clip);
            if (clip == nullptr)
                continue;
            for (const auto& note : clip->notes)
                if (note.id == one.note)
                    notes.emplace_back(one.clip, note);
        }
    }

    const auto step = tokens_.integer("metric.canvas.velocityWheelStep") * (wheel.deltaY > 0.0f ? 1 : -1);
    if (notes.size() > 1)
    {
        // The group of this wheel, still on top of the history and on the same notes, is undone and
        // laid again from the velocities before the wheel: each note bounded notch by notch, one entry.
        const auto now = juce::Time::getMillisecondCounter();
        const auto same =
            wheelGroup_.has_value() && now - lastVelocityWheelMs_ <= velocityWheelRestMs &&
            std::equal(notes.begin(),
                       notes.end(),
                       wheelGroup_->before.begin(),
                       wheelGroup_->before.end(),
                       [](const auto& a, const auto& b) { return a.second.id == b.second.id; }) &&
            (!wheelGroup_->laid || (bus_.undoGroup() == wheelGroup_->group && !bus_.canRedo()));
        if (!same || (wheelGroup_->laid && !bus_.undo().ok()))
        {
            wheelGroup_ = WheelGroup{notes, {}, std::nullopt, false};
            for (const auto& [clip, note] : notes)
                wheelGroup_->now.push_back(note.velocity);
        }
        std::vector<std::unique_ptr<domain::Command>> commands;
        for (std::size_t index = 0; index < wheelGroup_->before.size(); ++index)
        {
            const auto& [clip, note] = wheelGroup_->before[index];
            auto& velocity = wheelGroup_->now[index];
            velocity =
                std::clamp(velocity + step, domain::Note::lowestVelocity, domain::Note::highestVelocity);
            if (velocity != note.velocity)
                commands.push_back(std::make_unique<domain::SetNoteVelocity>(clip, note.id, velocity));
        }
        lastVelocityWheelMs_ = now;
        domain::GroupOptions group{};
        group.label = tr("vélocité à la molette");
        wheelGroup_->laid = !commands.empty() && bus_.executeGroup(std::move(commands), group).ok();
        wheelGroup_->group = wheelGroup_->laid ? bus_.undoGroup() : std::nullopt;
        return true;
    }
    for (const auto& [clip, note] : notes)
    {
        const auto velocity =
            std::clamp(note.velocity + step, domain::Note::lowestVelocity, domain::Note::highestVelocity);
        if (velocity == note.velocity)
            continue;
        lastVelocityWheelMs_ = juce::Time::getMillisecondCounter();
        if (!velocityWheelGesture_.has_value() || bus_.openGesture() != velocityWheelGesture_)
            velocityWheelGesture_ = bus_.beginGesture(tr("vélocité à la molette"));
        domain::ExecuteOptions options;
        options.gesture = velocityWheelGesture_;
        static_cast<void>(
            bus_.execute(std::make_unique<domain::SetNoteVelocity>(clip, note.id, velocity), options));
    }
    return true;
}

void CanvasPanel::closeVelocityWheel(bool onlyWhenRested)
{
    if (onlyWhenRested && juce::Time::getMillisecondCounter() - lastVelocityWheelMs_ <= velocityWheelRestMs)
        return;
    wheelGroup_.reset();
    if (!velocityWheelGesture_.has_value())
        return;
    if (bus_.openGesture() == velocityWheelGesture_)
        static_cast<void>(bus_.endGesture(*velocityWheelGesture_));
    velocityWheelGesture_.reset();
}

// --- quantise, transpose -----------------------------------------------------------

// One command per row the picked notes are in, the rows of several patterns
// together: one history entry. A row the command refuses — a note pushed past
// the keyboard — refuses the whole group, and nothing moves.
bool CanvasPanel::draggedByHand(domain::NoteId note) const
{
    if (!noteDrag_.has_value())
        return false;
    if (noteDrag_->note == note)
        return true;
    const auto& held = noteDrag_->held;
    return std::any_of(held.begin(), held.end(), [note](const auto& one) { return one.note == note; });
}

bool CanvasPanel::heldByHand(domain::NoteId note) const
{
    // Copied, the notes stay in their place: only their copies are held.
    return draggedByHand(note) && !noteDrag_->copy;
}

domain::Note CanvasPanel::heldNote(const domain::Note& note) const
{
    if (!noteDrag_.has_value())
        return note;
    const auto& held = noteDrag_->held;
    if (std::none_of(held.begin(), held.end(), [&note](const auto& one) { return one.note == note.id; }))
        return note;
    auto drawn = note;
    drawn.startBeats += noteDrag_->shiftBeats;
    drawn.pitch += noteDrag_->shiftPitch;
    drawn.lengthBeats += noteDrag_->shiftLength;
    return drawn;
}

void CanvasPanel::dragHeldNotes(double start, int pitch)
{
    // The grabbed note leads; the others follow by the same steps, and the
    // whole stops where the first of them would leave its pattern or the keys.
    // The notes still inside their room decide how far to the right; a note already past its room
    // follows the group, and is not taken back: the same rule as Shift + right.
    std::vector<noteArrows::Held> inRoom;
    for (const auto& one : noteDrag_->held)
        inRoom.push_back({one.start, one.moveRoom});
    const auto step = noteDrag_->step;
    const auto reach = noteArrows::groupReach(inRoom, step > 0.0 ? step : magnet::shortestNote);
    auto beats = std::min(start - noteDrag_->grabbedStart, reach);
    auto semitones = pitch - noteDrag_->grabbedPitch;
    for (const auto& one : noteDrag_->held)
    {
        beats = std::max(beats, -one.start);
        semitones = std::clamp(semitones, -one.pitch, 127 - one.pitch);
    }
    if (std::abs(beats - noteDrag_->shiftBeats) < dragTolerance(step) && semitones == noteDrag_->shiftPitch)
        return;
    noteDrag_->shiftBeats = beats;
    noteDrag_->shiftPitch = semitones;
    repaint();
}

void CanvasPanel::stretchHeldNotes(double length)
{
    // The grabbed note leads; the others grow or shrink by as much as it
    // does, and the whole stops where the first of them would be shorter
    // than a sixteenth or leave its block, as one note alone does: a note
    // already that short shrinks no more, nor do the others.
    auto beats = length - noteDrag_->grabbedLength;
    const auto step = noteDrag_->step;
    const auto shortest = step > 0.0 ? step : magnet::shortestNote;
    for (const auto& one : noteDrag_->held)
        beats = std::clamp(beats,
                           std::min(0.0, shortest - one.length),
                           std::max(0.0, one.patternLength - one.start - one.length));
    noteLength_ = noteDrag_->grabbedLength + beats;
    if (std::abs(beats - noteDrag_->shiftLength) < dragTolerance(step))
        return;
    noteDrag_->shiftLength = beats;
    repaint();
}

void CanvasPanel::dropHeldNotes()
{
    if (noteDrag_->resize)
    {
        const auto beats = noteDrag_->shiftLength;
        if (std::abs(beats) < dragTolerance(noteDrag_->step))
            return;
        std::vector<std::unique_ptr<domain::Command>> commands;
        for (const auto& one : noteDrag_->held)
            commands.push_back(std::make_unique<domain::ResizeNote>(one.clip, one.note, one.length + beats));
        static_cast<void>(executeNotes(
            std::move(commands),
            tr(beats > 0.0 ? "allonger {1} notes" : "raccourcir {1} notes", noteDrag_->held.size())));
        return;
    }

    const auto beats = noteDrag_->shiftBeats;
    const auto semitones = noteDrag_->shiftPitch;
    if (std::abs(beats) < dragTolerance(noteDrag_->step) && semitones == 0)
        return;

    std::vector<std::unique_ptr<domain::Command>> commands;
    if (noteDrag_->copy)
    {
        // Each copy is the note, every field kept, under an identifier drawn here.
        const auto hand = !choosing();
        std::vector<PickedNote> copies;
        for (const auto& one : noteDrag_->held)
        {
            const auto* clip = state_.findClip(one.clip);
            if (clip == nullptr)
                continue;
            const auto found = std::find_if(clip->notes.begin(),
                                            clip->notes.end(),
                                            [&one](const domain::Note& n) { return n.id == one.note; });
            const auto picked = std::find_if(pickedNotes_.begin(),
                                             pickedNotes_.end(),
                                             [&one](const PickedNote& p) { return p.note == one.note; });
            if (found == clip->notes.end() || picked == pickedNotes_.end())
                continue;
            auto copy = *found;
            copy.id = domain::NoteId::generate();
            copy.pitch = one.pitch + semitones;
            copy.startBeats = one.start + beats;
            commands.push_back(std::make_unique<domain::AddNote>(one.clip, copy));
            copies.push_back({picked->placement, one.clip, copy.id});
        }
        const auto count = copies.size();
        if (executeNotes(std::move(commands), tr("dupliquer {1}{1| note| notes}", count)))
        {
            pickedNotes_ = std::move(copies);
            if (hand && pickedNotes_.size() == 1)
                handNote_ = pickedNotes_.front().note;
        }
        return;
    }
    for (const auto& one : noteDrag_->held)
        commands.push_back(
            std::make_unique<domain::MoveNote>(one.clip, one.note, one.pitch + semitones, one.start + beats));

    static_cast<void>(executeNotes(std::move(commands), tr("déplacer {1} notes", noteDrag_->held.size())));
}

void CanvasPanel::editPickedNotes(
    const std::string& verb,
    const std::function<std::unique_ptr<domain::Command>(domain::ClipId, std::vector<domain::NoteId>)>& make)
{
    std::vector<std::pair<domain::ClipId, std::vector<domain::NoteId>>> rows;
    for (const auto& one : pickedNotes_)
    {
        auto row =
            std::find_if(rows.begin(), rows.end(), [&one](const auto& r) { return r.first == one.clip; });
        if (row == rows.end())
        {
            rows.emplace_back(one.clip, std::vector<domain::NoteId>{});
            row = std::prev(rows.end());
        }
        row->second.push_back(one.note);
    }

    std::vector<std::unique_ptr<domain::Command>> commands;
    for (auto& [clip, notes] : rows)
        commands.push_back(make(clip, std::move(notes)));

    static_cast<void>(
        executeNotes(std::move(commands), tr("{1} {2}{2| note| notes}", verb, pickedNotes_.size())));
    repaint();
}

void CanvasPanel::stepPickedNotes(double beats)
{
    // Each note in its own room: the shortest among the blocks of its pattern that show it
    // (stepRoomOf), whichever block it was picked through. The last note of a pattern, which
    // ends the pattern, still moves on, and the pattern follows.
    std::vector<noteArrows::Held> held;
    std::vector<std::unique_ptr<domain::Command>> commands;
    for (const auto& one : pickedNotes_)
    {
        const auto* clip = state_.findClip(one.clip);
        const auto shown = shownPlacement(one.placement);
        if (clip == nullptr || !shown.has_value())
            continue;
        const auto note = std::find_if(clip->notes.begin(),
                                       clip->notes.end(),
                                       [&one](const domain::Note& n) { return n.id == one.note; });
        if (note == clip->notes.end())
            continue;
        held.push_back({note->startBeats, stepRoomOf(shown->patternId, note->startBeats)});
        commands.push_back(
            std::make_unique<domain::MoveNote>(one.clip, one.note, note->pitch, note->startBeats + beats));
    }
    if (commands.empty() || !noteArrows::fits(held, beats, std::abs(beats)))
        return;
    const auto count = commands.size();
    static_cast<void>(executeNotes(std::move(commands), tr("déplacer {1}{1| note| notes}", count)));
    repaint();
}

// --- copy, paste -----------------------------------------------------------------

void CanvasPanel::pickAll()
{
    forgetHand();
    pickedNotes_.clear();
    selected_.clear();

    if (!roll_.has_value())
    {
        selected_ = items();
        repaint();
        return;
    }

    // Each note once, through the first block that shows its pattern: on the
    // line of the unfolded roll and in its channel, or in the pattern alone.
    std::vector<domain::PatternId> seen;
    for (const auto& block : content().blocks)
    {
        if (block.item.audio)
            continue;
        const auto placementId = domain::PlacementId::parse(block.item.id);
        const auto placement = placementId ? shownPlacement(placementId.value()) : std::nullopt;
        if (!placement.has_value() || (roll_.has_value() && placement->laneId != roll_->lane) ||
            std::find(seen.begin(), seen.end(), placement->patternId) != seen.end())
            continue;
        seen.push_back(placement->patternId);
        const auto* pattern = state_.findPattern(placement->patternId);
        if (pattern == nullptr)
            continue;
        for (const auto& row : pattern->clips)
        {
            if (roll_.has_value() && row.trackId != roll_->track)
                continue;
            for (const auto& note : row.notes)
                pickedNotes_.push_back({placement->id, row.id, note.id});
        }
    }
    repaint();
}

void CanvasPanel::copyPickedNotes()
{
    std::vector<PickedInBlock> picked;
    for (const auto& one : pickedNotes_)
    {
        const auto placement = shownPlacement(one.placement);
        const auto* pattern = placement.has_value() ? state_.findPattern(placement->patternId) : nullptr;
        if (pattern == nullptr)
            continue;
        for (const auto& row : pattern->clips)
        {
            if (row.id != one.clip)
                continue;
            for (const auto& note : row.notes)
                if (note.id == one.note)
                    picked.push_back({originOf(*placement), row.trackId, note});
        }
    }

    auto copied = copyFromBlocks(picked);
    if (copied.rows.empty())
        return;
    notesClipboard_.notes = std::move(copied);
    lastCopyWasNotes_ = true;
}

// Into the block under the hand, at the sixteenth under the hand: pasting in
// a block writes into its pattern, and every block of it shows the copy. Each
// row goes to the track it was copied from, its row opened when the pattern
// has none. What falls past the pattern's end is left out, and the history
// says how many.
bool CanvasPanel::pasteNotesUnderHand()
{
    if (!notesClipboard_.notes.has_value() || !notesGrabbable())
        return false;

    const auto point = pointer_;
    const auto hit = gridArea().contains(point) ? itemAt(point) : std::nullopt;
    if (!hit.has_value() || hit->audio)
        return false;
    const auto placement = shownPlacement(domain::PlacementId::parse(hit->id).value());
    const auto* pattern = placement.has_value() ? state_.findPattern(placement->patternId) : nullptr;
    if (pattern == nullptr)
        return false;

    const auto at = std::clamp(magnet::floorTo(beatAtX(point.getX()) - originOf(*placement), rollStep({})),
                               0.0,
                               std::max(0.0, roomOf(*placement) - magnet::shortestNote));
    auto plan = planPaste(state_, pattern->id, *notesClipboard_.notes, {}, at, true);
    if (plan.commands.empty())
        return true;

    const auto pasted = plan.pasted;
    const auto placementId = placement->id;
    const auto patternId = pattern->id;
    if (executeNotes(std::move(plan.commands), tr("coller {1} notes", pasted.size())))
        pickPasted(placementId, patternId, pasted);
    return true;
}

// Right after the copy, in the same pattern, the pattern lengthened to the
// bar when it has to be: what Ctrl+B does in the piano roll. Notes picked in
// several patterns have no one "after": nothing is done.
void CanvasPanel::duplicatePickedNotes()
{
    const auto first = pickedNotes_.front().placement;
    const auto placement = shownPlacement(first);
    if (!placement.has_value())
        return;
    for (const auto& one : pickedNotes_)
    {
        const auto other = shownPlacement(one.placement);
        if (!other.has_value() || other->patternId != placement->patternId)
            return;
    }

    // Through one block: the same pattern seen through several is the same
    // notes.
    for (auto& one : pickedNotes_)
        one.placement = first;
    copyPickedNotes();
    if (!notesClipboard_.notes.has_value())
        return;

    const auto& copied = *notesClipboard_.notes;
    const auto at = duplicateAt(copied, copied.originBeats, state_.beatsPerBar());
    auto plan = planPaste(state_, placement->patternId, copied, {}, at, true);
    if (plan.commands.empty())
        return;

    const auto pasted = plan.pasted;
    const auto patternId = placement->patternId;
    if (executeNotes(std::move(plan.commands), tr("dupliquer {1} notes", pasted.size())))
        pickPasted(first, patternId, pasted);
}

// The copies become the picked notes: a second Ctrl+B goes on, a Ctrl+Z
// shows what it takes away.
void CanvasPanel::pickPasted(domain::PlacementId placement,
                             domain::PatternId patternId,
                             const std::vector<domain::NoteId>& notes)
{
    pickedNotes_.clear();
    selected_.clear();
    const auto* pattern = state_.findPattern(patternId);
    if (pattern == nullptr)
        return;
    for (const auto& row : pattern->clips)
    {
        for (const auto& note : row.notes)
        {
            if (std::find(notes.begin(), notes.end(), note.id) != notes.end())
                pickedNotes_.push_back({placement, row.id, note.id});
        }
    }
    repaint();
}

bool CanvasPanel::frameKey(const juce::KeyPress& key)
{
    if (key.getKeyCode() != 'F' && key.getKeyCode() != 'f')
        return false;

    if (key.getModifiers().isShiftDown())
    {
        showWholeSong();
        return true;
    }

    // The selected blocks, their lines from the first.
    if (!selected_.empty())
    {
        auto from = 0.0;
        auto to = 0.0;
        auto lane = laneCount();
        auto first = true;
        for (const auto& item : selected_)
        {
            const auto start = startOf(item);
            if (!start.has_value())
                continue;
            from = first ? *start : std::min(from, *start);
            to = first ? *start + lengthOf(item) : std::max(to, *start + lengthOf(item));
            lane = std::min(lane, std::max(0, laneOf(item)));
            first = false;
        }
        if (!first)
        {
            const auto pixels = gridArea().getWidth();
            const framing::Span span{from, to, 60, 60};
            const auto width = framing::beatWidthFor(span, pixels, fitBeatWidth(), widestBeatWidth());
            setView(framing::firstBeatFor(span, width, pixels), width);
            setFirstLanePixel(laneTop(lane));
            return true;
        }
    }

    // On the canvas, the block under the hand, at any scale: dezoomed no note is grabbable and
    // nothing is hovered, yet that is where F is wanted.
    if (!hoveredPlacement_.isNil())
    {
        frameBlock(hoveredPlacement_);
        return true;
    }
    if (const auto hit = gridArea().contains(pointer_) ? itemAt(pointer_) : std::nullopt;
        hit.has_value() && !hit->audio)
    {
        if (const auto parsed = domain::PlacementId::parse(hit->id); parsed)
        {
            frameBlock(parsed.value());
            return true;
        }
    }

    showWholeSong();
    return true;
}

// --- the view ------------------------------------------------------------------

void CanvasPanel::frameBlock(domain::PlacementId placementId)
{
    const auto placement = shownPlacement(placementId);
    const auto* pattern = placement.has_value() ? state_.findPattern(placement->patternId) : nullptr;
    if (pattern == nullptr || pattern->lengthBeats <= 0.0)
        return;
    const auto lane = shownLaneIndex(placement->laneId);
    if (!lane)
        return;

    selection_.selectPattern(pattern->id);

    // At least the scale of notes, a little over it so the rounding cannot
    // leave the view one hair short; the whole block when it fits wider.
    const auto grid = gridArea();
    const auto width = static_cast<double>(std::max(1, grid.getWidth()));
    const auto scale = canvasScale();
    const auto notes = 4.0 * scale.grabStep * 1.001;
    const auto played = std::max(state_.playedLength(*placement), stepBeats);
    const auto wanted = std::clamp(
        std::max(notes, width * (1.0 - 2.0 * frameMargin) / played), fitBeatWidth(), widestBeatWidth());
    setView(placement->startBeats - width * frameMargin / wanted, wanted);
    setFirstLanePixel(laneTop(static_cast<int>(lane.value())));
}

void CanvasPanel::showWholeSong()
{
    setView(0.0, std::nullopt);
    setFirstLanePixel(0);
}

} // namespace daw::ui
