// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/ui/panels/CanvasPanel.h"

#include "daw/domain/Tr.h"
#include "daw/domain/commands/LaneCommands.h"
#include "daw/domain/commands/NoteEditCommands.h"
#include "daw/domain/commands/PatternCommands.h"
#include "daw/domain/commands/SampleCommands.h"
#include "daw/domain/commands/TrackCommands.h"
#include "daw/domain/commands/TransportCommands.h"
#include "daw/domain/direction/Direction.h"
#include "daw/domain/lyrics/Lyrics.h"
#include "daw/domain/project/PatternNames.h"
#include "daw/ui/DialogLayout.h"
#include "daw/ui/Icons.h"
#include "daw/ui/Skeleton.h"
#include "daw/ui/model/AutomationEditing.h"
#include "daw/ui/model/DirectionHost.h"
#include "daw/ui/model/LaneEditing.h"
#include "daw/ui/model/Magnet.h"
#include "daw/ui/model/PatternCopy.h"
#include "daw/ui/model/PatternEditing.h"
#include "daw/ui/model/StepBrush.h"

#include <algorithm>
#include <cmath>
#include <memory>
#include <string>

namespace daw::ui
{
namespace
{

// Sixteen bars on screen at least, and four bars of room after the last
// laying, so there is always somewhere to click the next one.
constexpr double minimumVisibleBeats = 64.0;
constexpr double roomAfterSongBeats = 16.0;

// A notch of the wheel is about a quarter of a unit in JUCE. Zoom doubles over
// four notches; a scroll moves an eighth of the view per notch, the lanes two
// lanes' worth.
constexpr double zoomPerWheelUnit = 2.0;
constexpr double viewPerWheelUnit = 0.5;
constexpr double lanesPerWheelUnit = 8.0;

// How far right the view may go: 999 bars of 4/4. The timeline itself ends
// four bars after the song, but a person lays the next thing beyond it, the
// way FL's playlist lets them: scrolling past the end extends the view.
constexpr double longestViewBeats = 999.0 * 4.0;

enum LaneMenu
{
    renameItem = 1,
    removeItem = 2,
    renameLineItem = 3,
    insertLineItem = 4,
    removeLineItem = 5
};

// A sample the browser hands over, by its drag description.
constexpr const char* samplePrefix = "sample:";

CanvasPanel::MidiReader& midiReader()
{
    static CanvasPanel::MidiReader reader;
    return reader;
}

CanvasPanel::MidiExporter& midiExporter()
{
    static CanvasPanel::MidiExporter exporter;
    return exporter;
}

[[nodiscard]] bool isMidiFile(const juce::File& file)
{
    return file.hasFileExtension(".mid;.midi") && midiReader() != nullptr;
}

[[nodiscard]] std::optional<juce::File> sampleFrom(const juce::DragAndDropTarget::SourceDetails& details)
{
    const auto description = details.description.toString();
    if (!description.startsWith(samplePrefix))
        return std::nullopt;

    return juce::File{description.fromFirstOccurrenceOf(samplePrefix, false, false)};
}

[[nodiscard]] double ceilToBar(double beats, double bar)
{
    return std::ceil(beats / bar - 1e-9) * bar;
}

} // namespace

CanvasPanel::CanvasPanel(const PanelContext& context)
    : tokens_(context.tokens)
    , lookAndFeel_(context.lookAndFeel)
    , bus_(context.bus)
    , state_(context.state)
    , project_(context.project)
    , selection_(context.selection)
    , plugins_(context.plugins)
    , clock_(context.clock)
    , samples_(context.samples)
    , live_(context.live)
    , listening_(context.listening)
    , stems_(context.stems)
    , direction_(context.direction)
    , bar_(context.tokens, context.lookAndFeel)
    , notesClipboard_(context.clipboard)
    , scaleHost_(context.rollScale)
    , rollWindow_(context.rollWindow)
    , proof_(context.proof)
    , suiteHost_(context.suite)
    , base_(context.base)
    , kit_(context.kit)
    , copilot_(context.copilot)
{
    titled_ = context.titled;
    // The same canvas in the big window of the piano roll.
    inWindow_ = context.id == "roll";
    if (!inWindow_)
    {
        rollWindow_.dock(
            {this, [this] { return giveRoll(); }, [this](const RollHandover& roll) { takeRoll(roll); }});
        proof_.attach(this);
    }
    scale_ = rollScale::fromText(scaleHost_.choice());
    rollMagnet_ = magnet::choiceOf(scaleHost_.magnet(true), magnet::rollDefault).key;
    canvasMagnet_ = magnet::choiceOf(scaleHost_.magnet(false), magnet::canvasDefault).key;
    rollRow_ = keptRollRow();
    velocityHeight_ = keptVelocityHeight();

    // The window serves the zone of the playlist and the band of the
    // canvas, one at a time.
    bar_.onKey = [this](const juce::KeyPress& key)
    { return bandGen_.has_value() ? bandGenKey(key) : zoneKey(key); };
    bar_.onVariant = [this](int delta)
    { bandGen_.has_value() ? showBandVariant(delta) : showZoneVariant(delta); };
    bar_.onAccept = [this] { bandGen_.has_value() ? acceptBand() : acceptZone(); };
    bar_.onListen = [this] { bandGen_.has_value() ? toggleBandListening() : toggleZoneListening(); };
    bar_.onClose = [this] { bandGen_.has_value() ? closeBand() : closeZone(); };
    bar_.onAskAssistant = [this] { askAssistant(); };
    bar_.onHeightChanged = [this] { resized(); };
    addChildComponent(bar_);
    setLookAndFeel(&lookAndFeel_);
    setOpaque(true); // paint() fills the whole rectangle: what is behind is never painted

    // The playlist takes the keys it knows — Ctrl+C, Ctrl+V, Ctrl+B, Delete —
    // and lets the others go up to the view: Space and Ctrl+Z still work
    // after a click here.
    setWantsKeyboardFocus(true);

    for (auto* bar : {&horizontal_, &vertical_})
    {
        bar->setAutoHide(false);
        bar->addListener(this);
        addAndMakeVisible(*bar);
    }

    project_.addChangeListener(this);
    selection_.addChangeListener(this);
    samples_.addChangeListener(this);
    stems_.addChangeListener(this);
    direction_.addChangeListener(this);
    suiteHost_.addChangeListener(this);
    base_.addChangeListener(this);
    makeDepartures();
    notesHandled_ = selection_.notesRequests();
    referenceSections_ = domain::direction::onGrid(domain::direction::combine(state_.direction()));
    static_cast<void>(previews_.refresh(state_));
    colours_.refresh(state_);
    static_cast<void>(bands_.refresh(state_));
    tempoLaneShown_ = tempoLaneHeight() > 0;
}

CanvasPanel::~CanvasPanel()
{
    if (!inWindow_)
    {
        rollWindow_.undock(this);
        proof_.detach(this);
    }
    closeSuite();
    stopZoneListening();
    horizontal_.removeListener(this);
    vertical_.removeListener(this);
    samples_.removeChangeListener(this);
    stems_.removeChangeListener(this);
    direction_.removeChangeListener(this);
    suiteHost_.removeChangeListener(this);
    base_.removeChangeListener(this);
    selection_.removeChangeListener(this);
    project_.removeChangeListener(this);
    setLookAndFeel(nullptr);
}

void CanvasPanel::resized()
{
    fitColumn();
    placeBar();
    const auto thickness = tokens_.integer("metric.scrollbar.thickness");
    auto area = bodyArea();
    area.removeFromTop(toolRowHeight());

    auto bottom = area.removeFromBottom(thickness);
    bottom.removeFromLeft(columnWidth());
    bottom.removeFromRight(thickness);
    horizontal_.setBounds(bottom);

    area.removeFromTop(rulerHeight() + tempoLaneHeight());
    vertical_.setBounds(area.removeFromRight(thickness));

    updateScrollBars();
    updateDepartures();
}

void CanvasPanel::changeListenerCallback(juce::ChangeBroadcaster* source)
{
    // The departures go when music comes, whatever brought it.
    updateDepartures();
    if (source == &base_)
        return;

    // The separation moved, or the arrangement: the header only.
    if (source == &stems_ || source == &direction_)
    {
        repaint(getLocalBounds().removeFromTop(toolRowHeight()));
        return;
    }

    // The suite switched, here or in the other canvas: « Suite · Alt+S » says it.
    if (source == &suiteHost_)
    {
        if (suiteHost_.held() && suite_.has_value() && !suite_->fromProof)
            closeSuite(); // not refused: Montre-moi took it back
        repaint();
        return;
    }

    // A waveform came back from its thread: draw it, nothing else changed.
    if (source == &samples_)
    {
        repaint();
        return;
    }

    // The project changed: the previews whose notes changed are rebuilt, the
    // others are kept. Here, and never at paint time.
    const auto notesOnly = source == &project_ && project_.onlyNotesSince(handledRevision_);
    if (source == &project_)
    {
        handledRevision_ = project_.revision();
        static_cast<void>(previews_.refresh(state_));
        colours_.refresh(state_);
        // An entry of anyone else's since the trial of « Humaniser »: closed untouched, its header gone.
        // « Avant », « Après », the amount: the Proof panel's card follows.
        if (humanize_.has_value() && humanize_->applied && !humanizeCurrent())
            humanize_.reset();
        if (humanize_.has_value() || proof_.trial().action == proof::Action::humanize)
            publishTrial();
        const auto combined = domain::direction::combine(state_.direction());
        key_ = combined.key;
        referenceSections_ = domain::direction::onGrid(combined);
        contentChanged();
    }

    // On the canvas a note can make its line taller or shorter, and every
    // line under it moves: the whole panel is repainted.
    auto reshaped = source == &project_;

    // A proposal in a band follows the project, as the piano roll's did; a suite in grey is
    // erased when its row changed.
    if (source == &project_)
    {
        refreshBand();
        followSuite();
    }

    // A channel's notes asked for, in the rack or on its line.
    if (source == &selection_ && selection_.notesRequests() != notesHandled_)
    {
        notesHandled_ = selection_.notesRequests();
        showChannelNotes(selection_.notesTrack());
    }

    // A slider asked to see its automation line: its lane comes into view.
    // The chosen track carries the velocity strip: the lines change height.
    // Another pattern chosen: a proposal in a band of the one left is closed,
    // with its range, as the view of the pattern alone closed them when it
    // changed (the canvas keeps the song).
    if (source == &selection_ && selection_.pattern() != stripPattern_ && bandGen_.has_value() &&
        bandGen_->where.pattern != selection_.pattern())
    {
        closeBand();
        bandRange_.reset();
    }

    // Another pattern chosen: the pencil lays it, not the sample clicked
    // before.
    if (source == &selection_ && selection_.pattern() != stripPattern_)
        brushAudio_ = {};

    if (source == &selection_ && (selection_.track() != stripTrack_ || selection_.pattern() != stripPattern_))
    {
        stripTrack_ = selection_.track();
        stripPattern_ = selection_.pattern();
        ++version_;
        updateScrollBars();
        reshaped = true;
    }

    if (source == &selection_ && selection_.automationRequests() != automationRequests_)
    {
        automationRequests_ = selection_.automationRequests();
        revealAutomation(selection_.automationLine());
    }

    // A proposal whose zone changed under it answers another question.
    if (source == &project_ && zoneProposal_.has_value() && zoneProposal_->stale(state_))
    {
        closeZone();
        bar_.setVisible(true);
        bar_.showMessage(tr("Le projet a changé sous la zone : écris de nouveau ta demande."));
        resized();
        reshaped = true;
    }

    // A block an undo took away is no longer selectable.
    const auto all = items();
    selected_.erase(std::remove_if(selected_.begin(),
                                   selected_.end(),
                                   [&all](const Item& item)
                                   { return std::find(all.begin(), all.end(), item) == all.end(); }),
                    selected_.end());

    // The tempo lane comes with the first change past the origin and leaves
    // with the last: the lanes under it move, and so does the scroll bar.
    const auto automated = tempoLaneHeight() > 0;
    if (automated != tempoLaneShown_)
    {
        tempoLaneShown_ = automated;
        resized();
        reshaped = true;
    }

    // A song that grew or shrank moves the bounds of the view: an undo that
    // takes the last bars away must not leave the view past the end.
    updateScrollBars();

    // Only notes changed — a note dragged in the piano roll, a step of the
    // rack: what changed here is the picture of their pattern, in each block
    // that lays it. Those blocks are repainted, not the playlist.
    if (notesOnly && !reshaped && !move_.has_value())
    {
        const auto& rebuilt = previews_.rebuilt();
        const auto outline = tokens_.integer("stroke.hairline") * 2;
        for (const auto& block : content().blocks)
        {
            if (!block.clip.has_value() &&
                std::find(rebuilt.begin(), rebuilt.end(), block.pattern) != rebuilt.end())
                repaint(blockBounds(block, 0.0, 0).expanded(outline).getIntersection(gridArea()));
        }
        return;
    }

    // A step of a point being dragged changed that point's line and nothing
    // else on this screen: its lane is repainted, not the playlist.
    // The segments on either side of the point move with it, so the lane is
    // the smallest honest rectangle.
    if (source == &project_ && automationDrag_.has_value())
    {
        if (const auto lane = laneOfAutomation(automationDrag_->line); lane.has_value())
        {
            repaint(laneArea(*lane).getIntersection(gridArea()));
            return;
        }
    }

    repaint();
}

// --- lanes ------------------------------------------------------------------

int CanvasPanel::freeLaneCount() const
{
    return static_cast<int>(state_.lanes().size());
}

const std::vector<CanvasPanel::Lane>& CanvasPanel::lanes() const
{
    return content().lanes;
}

const CanvasPanel::Content& CanvasPanel::content() const
{
    if (content_.built && content_.revision == project_.revision())
        return content_;

    Content fresh;
    fresh.revision = project_.revision();
    fresh.built = true;

    auto& all = fresh.lanes;
    for (const auto& lane : state_.lanes())
        all.push_back(Lane{Lane::Kind::line, lane.id, {}, {}});

    // One more, empty: laying or dropping something there makes a line.
    all.push_back(Lane{Lane::Kind::fresh, {}, {}, {}});

    // Strip by strip, in the order automationEditing::ordered gives them.
    const auto lines = automationEditing::ordered(state_);
    const auto addLinesOf = [&](domain::TrackId strip)
    {
        for (const auto* line : lines)
        {
            if (automationEditing::stripOf(state_, *line) == strip)
                all.push_back(Lane{Lane::Kind::automation, {}, strip, line->id});
        }
    };

    for (const auto& track : state_.tracks())
        addLinesOf(track.id);
    for (const auto& bus : state_.buses())
        addLinesOf(bus.id);
    addLinesOf(domain::ProjectState::masterTrackId());

    // What each lane is called, once.
    for (std::size_t lane = 0; lane < all.size(); ++lane)
    {
        const auto& entry = all[lane];
        if (entry.kind == Lane::Kind::line)
            fresh.laneLabels.push_back(laneLabel(state_.lanes()[lane], static_cast<int>(lane)));
        else if (entry.kind == Lane::Kind::fresh)
            fresh.laneLabels.push_back(tr("+ Nouvelle ligne"));
        else if (const auto* line = state_.findAutomationLine(entry.line); line != nullptr)
        {
            std::string parameterName;
            if (line->target.kind == domain::AutomationTarget::Kind::pluginParameter)
                for (const auto& parameter : plugins_.parameters(line->target.plugin))
                    if (parameter.id == line->target.paramId)
                        parameterName = parameter.name;
            fresh.laneLabels.push_back(
                juce::String::fromUTF8(automationEditing::label(state_, *line, parameterName).c_str()));
        }
        else
            fresh.laneLabels.emplace_back();
    }

    // The blocks, in the order they are drawn: layings, then samples.
    const auto laneIndex = [this](domain::LaneId id)
    {
        const auto index = state_.laneIndex(id);
        return index ? static_cast<int>(index.value()) : -1;
    };
    for (const auto& placement : state_.arrangement())
    {
        Block block{};
        block.item = Item{false, placement.id.toString()};
        block.start = placement.startBeats;
        block.lane = laneIndex(placement.laneId);
        block.pattern = placement.patternId;
        if (const auto* pattern = state_.findPattern(placement.patternId); pattern != nullptr)
        {
            block.length = state_.playedLength(placement);
            block.label = juce::String::fromUTF8(patternEditing::displayName(state_, *pattern).c_str());
        }
        fresh.blocks.push_back(std::move(block));
    }
    for (const auto& clip : state_.audioClips())
    {
        Block block{};
        block.item = Item{true, clip.id.toString()};
        block.start = clip.startBeats;
        block.lane = laneIndex(clip.laneId);
        block.clip = clip.id;
        block.length = lengthOf(block.item);
        block.label = juce::String::fromUTF8(clip.sample.name.c_str());
        fresh.blocks.push_back(std::move(block));
    }

    for (const auto& block : fresh.blocks)
        fresh.end = std::max(fresh.end, block.start + block.length);

    // The runs: the layings of a line in time, one following the other of the same pattern.
    std::vector<std::size_t> order;
    const auto font = lookAndFeel_.typography().sans("font.size.caption", "font.weight.semibold");
    // Built at every edit: a name laid many times is measured once.
    std::map<juce::String, int> widths;
    const auto widthOf = [&widths, &font](const juce::String& text)
    {
        const auto [at, fresh] = widths.try_emplace(text, 0);
        if (fresh)
            at->second = juce::GlyphArrangement::getStringWidthInt(font, text);
        return at->second;
    };
    for (std::size_t index = 0; index < fresh.blocks.size(); ++index)
    {
        auto& block = fresh.blocks[index];
        block.runEnd = block.start + block.length;
        block.labelWidth = widthOf(block.label);
        if (block.item.audio)
            continue;
        order.push_back(index);
        if (block.label.startsWith("Pattern ") &&
            block.label.fromFirstOccurrenceOf(" ", false, false).containsOnly("0123456789"))
        {
            block.shortLabel = block.label.fromFirstOccurrenceOf(" ", false, false);
            block.shortWidth = widthOf(block.shortLabel);
        }
    }
    std::sort(order.begin(),
              order.end(),
              [&fresh](std::size_t a, std::size_t b)
              {
                  const auto& x = fresh.blocks[a];
                  const auto& y = fresh.blocks[b];
                  return x.lane != y.lane ? x.lane < y.lane : x.start < y.start;
              });
    for (std::size_t at = 1; at < order.size(); ++at)
    {
        const auto& before = fresh.blocks[order[at - 1]];
        auto& block = fresh.blocks[order[at]];
        block.follows = before.lane == block.lane && before.pattern == block.pattern &&
                        std::abs(before.start + before.length - block.start) < 1e-9;
    }
    for (auto at = order.size(); at-- > 1;)
        if (const auto& block = fresh.blocks[order[at]]; block.follows)
            fresh.blocks[order[at - 1]].runEnd = block.runEnd;

    content_ = std::move(fresh);
    ++contentBuilds_;
    return content_;
}

int CanvasPanel::laneCount() const
{
    return static_cast<int>(lanes().size());
}

juce::String CanvasPanel::laneLabel(const domain::Lane& lane, int rank) const
{
    if (!lane.name.empty())
        return juce::String::fromUTF8(lane.name.c_str());

    // Unnamed, a line says what it was made for, as the playlist did: the
    // pattern it came with, or the track whose audio it held.
    for (const auto& pattern : state_.patterns())
    {
        if (domain::ProjectState::laneOfPattern(pattern.id) == lane.id)
            return juce::String::fromUTF8(patternEditing::displayName(state_, pattern).c_str());
    }
    for (const auto& track : state_.tracks())
    {
        if (domain::ProjectState::laneOfTrack(track.id) == lane.id)
            return juce::String::fromUTF8(track.name.c_str());
    }
    return tr("Ligne {1}", rank + 1);
}

void CanvasPanel::placeBar()
{
    // The generation window, docked under the playlist: the grid shrinks, it
    // is never covered.
    if (bar_.isVisible())
        bar_.setBounds(getLocalBounds().removeFromBottom(bar_.preferredHeight()));
}

juce::Rectangle<int> CanvasPanel::bodyArea() const
{
    auto area = getLocalBounds();
    if (bar_.isVisible())
        area.removeFromBottom(bar_.preferredHeight());
    return area;
}

juce::Rectangle<int> CanvasPanel::headerArea() const
{
    auto area = bodyArea();
    area.removeFromTop(toolRowHeight() + rulerHeight() + tempoLaneHeight());
    area.removeFromBottom(tokens_.integer("metric.scrollbar.thickness"));
    return area.removeFromLeft(columnWidth());
}

int CanvasPanel::columnWidth() const
{
    return tokens_.integer(rollColumn_ ? "metric.canvas.rollKeys" : "metric.playlist.headerWidth");
}

int CanvasPanel::toolRowHeight() const
{
    return tokens_.integer(rollColumn_ ? "metric.canvas.rollToolRow" : "metric.panel.headerHeight");
}

int CanvasPanel::rulerHeight() const
{
    return tokens_.integer(rollColumn_ ? "metric.canvas.rollRuler" : "metric.playlist.rulerHeight");
}

void CanvasPanel::fitColumn()
{
    // Counted with the keyboard's column: the grid is wider, so the zoom is too; notes not
    // grabbable there are not with the lane names' column either.
    rollColumn_ = roll_.has_value();
    if (rollColumn_)
        rollColumn_ = notesGrabbable();
}

void CanvasPanel::refitColumn()
{
    const auto was = rollColumn_;
    fitColumn();
    if (rollColumn_ != was)
        resized();
}

juce::Rectangle<int> CanvasPanel::freshLineArea() const
{
    const auto lane = freeLaneCount();
    const auto header = headerArea();
    auto area =
        header.withY(gridArea().getY() + laneTop(lane) - firstLanePixel()).withHeight(laneHeightOf(lane));
    const auto font = lookAndFeel_.typography().sans("font.size.caption", "font.weight.semibold");
    const auto words = juce::GlyphArrangement::getStringWidthInt(font, juce::String{tr("+ Nouvelle ligne")}) +
                       2 * tokens_.integer("space.sm");
    area.setWidth(std::max(area.getWidth(), words));
    return area.getIntersection(header.getUnion(gridArea()));
}

juce::Rectangle<int> CanvasPanel::rulerArea() const
{
    auto area = bodyArea();
    area.removeFromTop(toolRowHeight());
    area.removeFromLeft(columnWidth());
    area.removeFromRight(tokens_.integer("metric.scrollbar.thickness"));
    return area.removeFromTop(rulerHeight());
}

juce::Rectangle<int> CanvasPanel::gridArea() const
{
    auto area = bodyArea();
    area.removeFromTop(toolRowHeight() + rulerHeight() + tempoLaneHeight());
    area.removeFromLeft(columnWidth());
    area.removeFromRight(tokens_.integer("metric.scrollbar.thickness"));
    area.removeFromBottom(tokens_.integer("metric.scrollbar.thickness"));
    return area;
}

double CanvasPanel::timelineBeats() const
{
    if (heldTimeline_.has_value())
        return *heldTimeline_;
    const auto wanted = std::max(minimumVisibleBeats, content().end + roomAfterSongBeats);
    return std::ceil(wanted / barBeats()) * barBeats();
}

double CanvasPanel::barBeats() const
{
    return state_.beatsPerBar();
}

double CanvasPanel::fitBeatWidth() const
{
    const auto width = static_cast<double>(std::max(1, gridArea().getWidth()));
    const auto floor = static_cast<double>(tokens_.integer("metric.playlist.beatWidthMin"));
    return std::max(floor, width / timelineBeats());
}

double CanvasPanel::widestBeatWidth() const
{
    return std::max(fitBeatWidth(), static_cast<double>(tokens_.integer("metric.canvas.beatWidthMax")));
}

double CanvasPanel::beatWidth() const
{
    const auto fit = fitBeatWidth();
    return std::clamp(zoom_.value_or(fit), fit, widestBeatWidth());
}

double CanvasPanel::viewBeats() const
{
    return static_cast<double>(std::max(1, gridArea().getWidth())) / beatWidth();
}

double CanvasPanel::firstBeat() const
{
    // Past the end of the song is allowed, up to the longest view: a view
    // left there by an undo stays where the hand left it, as in FL.
    return std::clamp(firstBeat_, 0.0, std::max(0.0, longestViewBeats - viewBeats()));
}

double CanvasPanel::beatAtX(int x) const
{
    return firstBeat() + static_cast<double>(x - gridArea().getX()) / beatWidth();
}

int CanvasPanel::xForBeat(double beats) const
{
    return gridArea().getX() + static_cast<int>(std::lround((beats - firstBeat()) * beatWidth()));
}

int CanvasPanel::lanesHeight() const
{
    return laneTop(laneCount());
}

int CanvasPanel::laneTop(int lane) const
{
    const auto& edges = laneEdges();
    if (lane < 0)
        return 0;
    if (static_cast<std::size_t>(lane) < edges.size())
        return edges[static_cast<std::size_t>(lane)];
    return edges.back() +
           (lane - static_cast<int>(edges.size()) + 1) * tokens_.integer("metric.playlist.laneHeight");
}

int CanvasPanel::laneHeightOf(int lane) const
{
    return laneTop(lane + 1) - laneTop(lane);
}

int CanvasPanel::laneAtContentY(int y) const
{
    const auto laneHeight = tokens_.integer("metric.playlist.laneHeight");
    if (y < 0)
        return -1;
    // The last edge at or above y: its lane. Past the last lane, as many
    // playlist lines as fit, the way the playlist counts.
    const auto& edges = laneEdges();
    const auto after = std::upper_bound(edges.begin(), edges.end(), y);
    const auto lane = static_cast<int>(after - edges.begin()) - 1;
    if (after != edges.end())
        return lane;
    return lane + (laneHeight > 0 ? (y - edges.back()) / laneHeight : 0);
}

int CanvasPanel::firstLanePixel() const
{
    return std::clamp(firstLanePixel_, 0, std::max(0, lanesHeight() - gridArea().getHeight()));
}

juce::Point<int> CanvasPanel::pointFor(int lane, double beats) const
{
    return {xForBeat(beats), gridArea().getY() + laneTop(lane) + laneHeightOf(lane) / 2 - firstLanePixel()};
}

int CanvasPanel::laneAtY(int y) const
{
    const auto grid = gridArea();
    if (y < grid.getY() || y >= grid.getBottom())
        return -1;

    const auto lane = laneAtContentY(y - grid.getY() + firstLanePixel());
    return lane >= 0 && lane < laneCount() ? lane : -1;
}

void CanvasPanel::setView(double first, std::optional<double> zoom)
{
    zoom_ = zoom;

    // Zooming out stops at the width that fits: past it there is nothing
    // more to see, and "fit" becomes the state again, so the view follows
    // the song as it grows.
    if (zoom_.has_value() && *zoom_ <= fitBeatWidth())
        zoom_.reset();
    refitColumn(); // zoomed out of the notes, the song's column

    firstBeat_ = first;
    firstBeat_ = firstBeat();
    updateScrollBars();
    repaint();
}

void CanvasPanel::setFirstLanePixel(int pixel)
{
    firstLanePixel_ = pixel;
    firstLanePixel_ = firstLanePixel();
    updateScrollBars();
    repaint();
}

void CanvasPanel::updateScrollBars()
{
    // The bar covers the song, and the view when it went past the song.
    horizontal_.setRangeLimits(
        0.0, std::max(timelineBeats(), firstBeat() + viewBeats()), juce::dontSendNotification);
    horizontal_.setCurrentRange(firstBeat(), viewBeats(), juce::dontSendNotification);
    horizontal_.setSingleStepSize(barBeats());

    // While a roll is shown the bar is its 128 pitches; the other lines stay with the wheel,
    // over their strips.
    if (const auto pitches = rollShown() ? rollPitches() : std::nullopt; pitches.has_value())
    {
        vertical_.setRangeLimits(
            0.0,
            static_cast<double>(domain::Note::highestPitch - domain::Note::lowestPitch + 1),
            juce::dontSendNotification);
        vertical_.setCurrentRange(static_cast<double>(domain::Note::highestPitch - pitches->second),
                                  static_cast<double>(pitches->second - pitches->first + 1),
                                  juce::dontSendNotification);
        vertical_.setSingleStepSize(1.0);
    }
    else
    {
        vertical_.setRangeLimits(0.0,
                                 static_cast<double>(std::max(lanesHeight(), gridArea().getHeight())),
                                 juce::dontSendNotification);
        vertical_.setCurrentRange(static_cast<double>(firstLanePixel()),
                                  static_cast<double>(gridArea().getHeight()),
                                  juce::dontSendNotification);
        vertical_.setSingleStepSize(static_cast<double>(tokens_.integer("metric.playlist.laneHeight")));
    }

    // An empty canvas has nothing to scroll: no bar on it.
    const auto empty = state_.lanes().empty() && laneCount() == 1;
    horizontal_.setVisible(!empty);
    vertical_.setVisible(!empty);
}

void CanvasPanel::scrollBarMoved(juce::ScrollBar* bar, double newRangeStart)
{
    // The hand takes the view: what was gliding stops where it is.
    pageTurn_.reset();
    zoomGlide_.reset();

    if (bar == &horizontal_)
    {
        handHoldsView_ = true;
        setView(newRangeStart, zoom_);
    }
    else if (bar == &vertical_)
    {
        if (!rollShown())
        {
            setFirstLanePixel(static_cast<int>(std::lround(newRangeStart)));
            return;
        }
        const auto top = domain::Note::highestPitch - static_cast<int>(std::lround(newRangeStart));
        if (top != roll_->top)
        {
            roll_->top = top;
            ++version_;
            repaint();
        }
    }
}

void CanvasPanel::paintOverChildren(juce::Graphics& g)
{
    // A line on the bar per pitch that has notes in the line's blocks: where the notes out of sight are,
    // and no row lost for it.
    const auto bar = vertical_.getBounds();
    if (!rollShown() || !vertical_.isVisible() || !g.clipRegionIntersects(bar))
        return;
    std::array<bool, domain::Note::highestPitch + 1> used{};
    for (const auto& placement : state_.arrangement())
    {
        if (placement.laneId != roll_->lane)
            continue;
        const auto* pattern = state_.findPattern(placement.patternId);
        const auto* row = pattern != nullptr ? pattern->findClipForTrack(roll_->track) : nullptr;
        if (row == nullptr)
            continue;
        for (const auto& note : row->notes)
            used[static_cast<std::size_t>(note.pitch)] = true;
    }
    const auto all = domain::Note::highestPitch - domain::Note::lowestPitch + 1;
    const auto thickness = tokens_.integer("stroke.hairline");
    g.setColour(tokens_.colour("color.note.fill"));
    for (auto pitch = domain::Note::lowestPitch; pitch <= domain::Note::highestPitch; ++pitch)
        if (used[static_cast<std::size_t>(pitch)])
            g.fillRect(bar.getX() + thickness,
                       bar.getY() + (domain::Note::highestPitch - pitch) * bar.getHeight() / all,
                       bar.getWidth() - 2 * thickness,
                       thickness);
}

void CanvasPanel::mouseWheelMove(const juce::MouseEvent& event, const juce::MouseWheelDetails& wheel)
{
    // The grip held: a unit a notch, and a pull goes on from there.
    if (rowGrip_.has_value())
    {
        gripRollRow(rollRow_ + rowNotches(wheel.deltaY));
        rowGrip_->startY = event.getPosition().getY();
        rowGrip_->startRow = rollRow_;
        return;
    }

    if (suiteWheel(event, wheel) || tempoWheel(event, wheel) || automationWheel(event, wheel) ||
        bandGenWheel(event, wheel) || velocityWheel(event, wheel) || channelWheel(event, wheel) ||
        humanizeWheel(event, wheel))
        return;

    const auto grid = gridArea();

    // Ctrl over the roll's keyboard: the height of its rows.
    if ((event.mods.isCtrlDown() || event.mods.isCommandDown()) &&
        zoomRollRows(event.getPosition(), wheel.deltaY))
        return;

    // Over the ruler the wheel zooms, as in FL; elsewhere Ctrl makes it zoom.
    if (rulerArea().contains(event.getPosition()) || event.mods.isCtrlDown() || event.mods.isCommandDown())
    {
        zoomAround(event.getPosition(), std::pow(zoomPerWheelUnit, static_cast<double>(wheel.deltaY)), true);
        return;
    }

    // Scrolling takes the view from any glide.
    pageTurn_.reset();
    zoomGlide_.reset();

    // Sideways: a trackpad's own horizontal swipe, or Shift and the wheel.
    const auto sideways =
        wheel.deltaX != 0.0f ? wheel.deltaX : (event.mods.isShiftDown() ? wheel.deltaY : 0.0f);
    if (sideways != 0.0f)
    {
        handHoldsView_ = true;
        setView(firstBeat() - static_cast<double>(sideways) * viewPerWheelUnit * viewBeats(), zoom_);
        return;
    }

    const auto laneHeight = static_cast<double>(tokens_.integer("metric.playlist.laneHeight"));

    // Over the folded stack of the roll's line, the wheel scrolls its rows.
    if (const auto piled = roll_.has_value() ? shownLaneIndex(roll_->lane) : std::nullopt;
        piled.has_value() && wheel.deltaY != 0.0f && pileArea(*piled).contains(event.getPosition()))
    {
        scrollPile(wheel.deltaY > 0.0f ? -1 : 1);
        return;
    }

    // Over the unfolded piano roll the wheel moves its pitches, as in FL's;
    // the lines stay where they are.
    if (roll_.has_value() && rollOn(laneAtY(event.getPosition().getY())).has_value())
    {
        const auto rows = static_cast<double>(wheel.deltaY) * lanesPerWheelUnit * laneHeight /
                          static_cast<double>(rollRow_);
        const auto step = static_cast<int>(std::lround(rows));
        const auto moved = step != 0 ? step : (wheel.deltaY > 0.0f ? 1 : -1);
        const auto wheelLane = laneAtY(event.getPosition().getY());
        const auto wheelBands = bandsOfLane(wheelLane);
        const auto rolled = rollRows(wheelLane, otherBands(wheelLane, wheelBands));
        const auto top = std::clamp(
            roll_->top + moved, domain::Note::lowestPitch + rolled - 1, domain::Note::highestPitch);
        if (top != roll_->top)
        {
            roll_->top = top;
            ++version_;
            updateScrollBars();
            repaint();
            // The keys moved under a pointer that did not.
            updateHoverKey(event.getPosition());
        }
        return;
    }

    setFirstLanePixel(firstLanePixel() - static_cast<int>(std::lround(static_cast<double>(wheel.deltaY) *
                                                                      lanesPerWheelUnit * laneHeight)));
}

void CanvasPanel::zoomAround(juce::Point<int> anchorPoint, double factor, bool glides)
{
    // Around the pointer: the beat under it stays under it, and on the
    // canvas, where the lines grow with the zoom, the row under it too.
    const auto grid = gridArea();
    const auto x = std::clamp(anchorPoint.getX(), grid.getX(), grid.getRight());
    const auto y = std::clamp(anchorPoint.getY(), grid.getY(), grid.getBottom());
    const auto anchor = beatAtX(x);

    const auto contentY = y - grid.getY() + firstLanePixel();
    const auto lane = laneAtContentY(contentY);
    const auto height = std::max(1, laneHeightOf(lane));
    const auto within = static_cast<double>(contentY - laneTop(lane)) / static_cast<double>(height);
    pageTurn_.reset();
    handHoldsView_ = true;

    // On the fluid pace the zoom glides to where the notches say, from
    // where it is; another notch aims further from the same place.
    if (glides && FrameTicker::animates())
    {
        const auto aimed = zoomGlide_.has_value() ? zoomGlide_->width.to : beatWidth();
        const auto target = std::clamp(aimed * factor, fitBeatWidth(), widestBeatWidth());
        zoomGlide_ = ZoomGlide{Glide{beatWidth(),
                                     target,
                                     FrameTicker::nowMs(),
                                     static_cast<double>(tokens_.integer("motion.duration.zoom"))},
                               anchor,
                               x,
                               lane,
                               within,
                               y};
        return;
    }

    const auto clamped = std::clamp(beatWidth() * factor, fitBeatWidth(), widestBeatWidth());
    setView(anchor - static_cast<double>(x - grid.getX()) / clamped, clamped);
    keepRowUnder(lane, within, y);
}

void CanvasPanel::keepRowUnder(int lane, double within, int y)
{
    if (lane < 0)
        return;
    const auto top = laneTop(lane) + static_cast<int>(std::lround(within * laneHeightOf(lane)));
    setFirstLanePixel(top - (y - gridArea().getY()));
}

void CanvasPanel::followPlayhead()
{
    // Only while the song plays, only when the song does not fit, and never
    // under a hand that is moving blocks or drawing a band.
    const auto fits = fitBeatWidth() * timelineBeats() <= static_cast<double>(gridArea().getWidth()) + 0.5;
    if (!clock_.isPlaying())
        handHoldsView_ = false;
    if (!clock_.isPlaying() || state_.transport().mode != domain::PlayMode::song || move_.has_value() ||
        band_.has_value() || (!zoom_.has_value() && fits) || (guideStays_ && roll_.has_value()))
        return;

    const auto beats = clock_.positionBeats();
    const auto first = firstBeat();
    if (beats >= first && beats < first + viewBeats())
    {
        handHoldsView_ = false;
        return;
    }
    if (handHoldsView_)
        return;

    // A page turn, the way FL turns it: the playhead goes back to the left
    // edge, on a bar line. On the fluid pace the view slides there, slowing
    // as it arrives, while the playhead goes on where it really is.
    const auto page = std::floor(beats / barBeats()) * barBeats();
    if (FrameTicker::animates())
    {
        if (!pageTurn_.has_value())
            pageTurn_ = Glide{first,
                              page,
                              FrameTicker::nowMs(),
                              static_cast<double>(tokens_.integer("motion.duration.page"))};
        return;
    }
    setView(page, zoom_);
}

void CanvasPanel::glide()
{
    const auto now = FrameTicker::nowMs();
    if (pageTurn_.has_value())
    {
        setView(pageTurn_->at(now), zoom_);
        if (pageTurn_->done(now))
            pageTurn_.reset();
    }

    // The zoom, around the beat under the pointer when the wheel turned.
    if (zoomGlide_.has_value())
    {
        const auto width = zoomGlide_->width.at(now);
        setView(zoomGlide_->anchorBeats -
                    static_cast<double>(zoomGlide_->anchorX - gridArea().getX()) / width,
                width);
        keepRowUnder(zoomGlide_->anchorLane, zoomGlide_->anchorWithin, zoomGlide_->anchorY);
        if (zoomGlide_->width.done(now))
            zoomGlide_.reset();
    }
}

double CanvasPanel::canvasStep() const
{
    const auto beats = magnet::choiceOf(canvasMagnet_, magnet::canvasDefault).beats;
    return beats == magnet::bar ? barBeats() : beats;
}

double CanvasPanel::blockStep(juce::ModifierKeys mods) const
{
    if (mods.isAltDown())
        return magnet::none;
    const auto step = canvasStep();
    return mods.isShiftDown() && step > 0.0 ? std::min(1.0, step) : step;
}

double CanvasPanel::snap(double beats, bool fine) const
{
    const auto step = canvasStep();
    return std::max(
        0.0, magnet::floorAtPixel(beats, fine && step > 0.0 ? std::min(1.0, step) : step, 1.0 / beatWidth()));
}

// --- items ------------------------------------------------------------------

std::vector<CanvasPanel::Item> CanvasPanel::items() const
{
    std::vector<Item> all;
    for (const auto& block : content().blocks)
        all.push_back(block.item);
    return all;
}

std::optional<double> CanvasPanel::startOf(const Item& item) const
{
    if (item.audio)
    {
        const auto id = domain::AudioClipId::parse(item.id);
        const auto* clip = id ? state_.findAudioClip(id.value()) : nullptr;
        return clip != nullptr ? std::optional<double>{clip->startBeats} : std::nullopt;
    }

    const auto id = domain::PlacementId::parse(item.id);
    const auto placement = id ? shownPlacement(id.value()) : std::nullopt;
    return placement.has_value() ? std::optional<double>{placement->startBeats} : std::nullopt;
}

double CanvasPanel::lengthOf(const Item& item) const
{
    if (item.audio)
    {
        const auto id = domain::AudioClipId::parse(item.id);
        const auto* clip = id ? state_.findAudioClip(id.value()) : nullptr;
        if (clip == nullptr)
            return 0.0;

        // A recording lasts seconds, and the grid is in beats: read through
        // the tempo where it starts. Drawing only — the Edit uses the real
        // sequence.
        const auto bpm = state_.tempoAt(clip->startBeats);
        return clip->sample.playedSeconds(bpm) * bpm / 60.0;
    }

    const auto id = domain::PlacementId::parse(item.id);
    const auto placement = id ? shownPlacement(id.value()) : std::nullopt;
    return placement.has_value() ? state_.playedLength(*placement) : 0.0;
}

int CanvasPanel::laneOf(const Item& item) const
{
    domain::LaneId laneId{};
    if (item.audio)
    {
        const auto id = domain::AudioClipId::parse(item.id);
        const auto* clip = id ? state_.findAudioClip(id.value()) : nullptr;
        if (clip == nullptr)
            return -1;
        laneId = clip->laneId;
    }
    else
    {
        const auto id = domain::PlacementId::parse(item.id);
        const auto placement = id ? shownPlacement(id.value()) : std::nullopt;
        if (!placement.has_value())
            return -1;
        laneId = placement->laneId;
    }

    const auto index = shownLaneIndex(laneId);
    return index.value_or(-1);
}

juce::Rectangle<int> CanvasPanel::bounds(const Item& item, double offsetBeats, int laneOffset) const
{
    for (const auto& block : content().blocks)
    {
        if (block.item == item)
            return blockBounds(block, offsetBeats, laneOffset);
    }
    return {};
}

juce::Rectangle<int> CanvasPanel::blockBounds(const Block& block, double offsetBeats, int laneOffset) const
{
    if (block.lane < 0)
        return {};

    // A block being dragged is drawn on the line it would land on, the empty
    // one under the last included.
    const auto lane = std::clamp(block.lane + laneOffset, 0, freeLaneCount());

    const auto grid = gridArea();
    const auto left = xForBeat(std::max(0.0, block.start + offsetBeats));
    const auto right = xForBeat(std::max(0.0, block.start + offsetBeats) + block.length);

    return juce::Rectangle<int>{
        left, grid.getY() + laneTop(lane) - firstLanePixel(), std::max(1, right - left), laneHeightOf(lane)}
        .withTrimmedTop(tokens_.integer("metric.playlist.blockInset"))
        .withTrimmedBottom(tokens_.integer("metric.playlist.blockInset"));
}

bool CanvasPanel::blockFollows(domain::PlacementId placement) const
{
    for (const auto& block : content().blocks)
        if (!block.item.audio && block.item.id == placement.toString())
            return block.follows;
    return false;
}

juce::Rectangle<int> CanvasPanel::blockArea(domain::PlacementId placement) const
{
    for (const auto& block : content().blocks)
        if (!block.item.audio && block.item.id == placement.toString())
            return blockBounds(block, 0.0, 0);
    return {};
}

std::optional<CanvasPanel::Item> CanvasPanel::itemAt(juce::Point<int> point) const
{
    // The last one drawn wins, which is the one on top.
    std::optional<Item> found;
    for (const auto& block : content().blocks)
    {
        if (blockBounds(block, 0.0, 0).contains(point))
            found = block.item;
    }
    return found;
}

bool CanvasPanel::isSelected(const Item& item) const
{
    return std::find(selected_.begin(), selected_.end(), item) != selected_.end();
}

bool CanvasPanel::choosing() const
{
    // Only what is drawn chosen: a block or a note an undo took away is no choice.
    const auto block =
        std::any_of(selected_.begin(),
                    selected_.end(),
                    [this](const Item& item)
                    {
                        return startOf(item).has_value() &&
                               std::find(handBlocks_.begin(), handBlocks_.end(), item) == handBlocks_.end();
                    });
    const auto note =
        std::any_of(pickedNotes_.begin(),
                    pickedNotes_.end(),
                    [this](const PickedNote& one)
                    {
                        const auto* clip = state_.findClip(one.clip);
                        return one.note != handNote_ && clip != nullptr &&
                               std::any_of(clip->notes.begin(),
                                           clip->notes.end(),
                                           [&one](const domain::Note& n) { return n.id == one.note; });
                    });
    return block || note;
}

void CanvasPanel::forgetHand()
{
    handBlocks_.clear();
    handNote_ = {};
}

// --- painting ---------------------------------------------------------------

void CanvasPanel::paint(juce::Graphics& g)
{
    const auto started = juce::Time::getMillisecondCounterHiRes();
    g.fillAll(tokens_.colour("color.surface.sunken"));

    auto header = getLocalBounds().removeFromTop(toolRowHeight());
    g.setColour(tokens_.colour("color.surface.panel"));
    g.fillRect(header);
    g.setColour(tokens_.colour("color.border.hairline"));
    g.fillRect(header.removeFromBottom(tokens_.integer("stroke.hairline")));

    header.removeFromLeft(tokens_.integer("space.md"));
    g.setColour(tokens_.colour("color.text.tertiary"));
    g.setFont(lookAndFeel_.typography().caps("font.size.micro"));
    if (!titled_)
        g.drawText(tr("TOILE"), header, juce::Justification::centredLeft, false);
    paintTools(g);
    paintRollBar(g);
    paintStems(g);
    if (humanize_.has_value())
        paintHumanize(g);
    else
        paintArrange(g);
    paintTakeOffer(g);

    // Nothing but the line that makes a line: nothing to arrange yet.
    if (state_.lanes().empty() && laneCount() == 1)
    {
        paintEmpty(g);
        return;
    }

    paintRuler(g, rulerArea());
    paintRowGrip(g);
    paintTempoLane(g);
    paintLanes(g, gridArea(), headerArea());
    paintBlocks(g, gridArea());
    // A silenced line under a veil: its blocks are there and play nothing.
    for (int lane = 0; lane < freeLaneCount(); ++lane)
        if (state_.lanes()[static_cast<std::size_t>(lane)].muted)
        {
            g.setColour(tokens_.colour("color.control.disabledVeil"));
            g.fillRect(gridArea()
                           .withY(gridArea().getY() + laneTop(lane) - firstLanePixel())
                           .withHeight(laneHeightOf(lane))
                           .getIntersection(gridArea()));
        }
    // A clip just dropped, ringed once.
    if (dropShown_.has_value())
        for (const auto& block : content().blocks)
            if (block.clip == dropShown_)
            {
                const auto ring = blockBounds(block, 0.0, 0).getIntersection(gridArea()).toFloat();
                g.setColour(tokens_.colour("color.accent.primary"));
                g.drawRoundedRectangle(ring, tokens_.number("radius.sm"), tokens_.number("stroke.focus"));
            }
    // Past the block if need be: drawn over the blocks, not inside one.
    paintSuite(g, gridArea());
    paintSuiteSaid(g, gridArea());
    paintBlockStroke(g);
    paintVelocityEdge(g);
    paintZone(g, gridArea());
    paintAutomation(g, gridArea());
    paintPlayhead(g);
    paintDepartures(g);

    if (band_.has_value())
    {
        g.setColour(tokens_.colour("color.state.selected"));
        g.fillRect(*band_);
        g.setColour(tokens_.colour("color.accent.primary"));
        g.drawRect(*band_, tokens_.integer("stroke.hairline"));
    }

    // Only a repaint of the whole panel says what drawing the song costs; a
    // playhead column says nothing.
    if (g.getClipBounds().getWidth() >= getWidth() / 2)
        lastPaintMs_ = juce::Time::getMillisecondCounterHiRes() - started;
}

void CanvasPanel::paintEmpty(juce::Graphics& g) const
{
    // The departures say what to do, in their one sentence (the hint ran under them).
    if (departuresShown())
    {
        paintDepartures(g);
        return;
    }
    g.setColour(tokens_.colour("color.text.tertiary"));
    g.setFont(lookAndFeel_.typography().sans("font.size.caption", "font.weight.regular"));
    g.drawText(tr("« + Pattern » dans le transport pour écrire, ou dépose un sample ici"),
               getLocalBounds(),
               juce::Justification::centred,
               false);
}

void CanvasPanel::paintRuler(juce::Graphics& g, juce::Rectangle<int> area) const
{
    g.setColour(tokens_.colour("color.surface.panel"));
    g.fillRect(area);

    g.setFont(lookAndFeel_.typography().sans("font.size.caption", "font.weight.regular"));

    g.saveState();
    g.reduceClipRegion(area);

    // A number every bar while they fit, every fourth bar, every sixteenth.
    const auto bar = barBeats();
    const auto barWidth = static_cast<int>(beatWidth() * bar);
    const auto roomy = tokens_.integer("space.xl");
    const auto every = barWidth >= roomy ? 1 : (barWidth * 4 >= roomy ? 4 : 16);

    const auto firstBar = static_cast<int>(firstBeat() / bar) / every * every;
    const auto lastBar = static_cast<int>(std::ceil((firstBeat() + viewBeats()) / bar));

    for (int number = firstBar; number <= lastBar; number += every)
    {
        const auto x = xForBeat(number * bar);
        g.setColour(tokens_.colour("color.text.tertiary"));
        g.drawText(juce::String(number + 1),
                   juce::Rectangle<int>{
                       x + tokens_.integer("space.xs"), area.getY(), barWidth * every, area.getHeight()},
                   juce::Justification::centredLeft,
                   false);
    }

    g.restoreState();

    // The loop, in SONG: the range on the ruler, its edges drawn.
    const auto& transport = state_.transport();
    if (transport.mode == domain::PlayMode::song && transport.looping)
    {
        const auto left = xForBeat(transport.loopStartBeats);
        const auto right = xForBeat(transport.loopEndBeats);
        const auto loop =
            juce::Rectangle<int>{left, area.getY(), right - left, area.getHeight()}.getIntersection(area);
        g.setColour(tokens_.colour("color.state.selected"));
        g.fillRect(loop);
        g.setColour(tokens_.colour("color.accent.primary"));
        const auto edge = tokens_.integer("stroke.playhead");
        g.fillRect(left, area.getY(), edge, area.getHeight());
        g.fillRect(right - edge, area.getY(), edge, area.getHeight());
    }

    // The reference's sections, while the pointer is over the ruler: a thin
    // band at its foot, one shade per section, no letter.
    if (rulerShowsSections())
    {
        const auto thickness = tokens_.integer("space.xs");
        for (std::size_t index = 0; index < referenceSections_.size(); ++index)
        {
            const auto& section = referenceSections_[index];
            const auto left = xForBeat(section.fromBeats);
            const auto right = xForBeat(section.toBeats);
            const auto band =
                juce::Rectangle<int>{left, area.getBottom() - thickness, right - left, thickness}
                    .getIntersection(area);
            g.setColour(tokens_.colour(index % 2 == 0 ? "color.accent.primary" : "color.text.tertiary"));
            g.fillRect(band.withTrimmedRight(tokens_.integer("stroke.hairline")));
        }
    }

    g.setColour(tokens_.colour("color.border.hairline"));
    g.fillRect(area.getX(),
               area.getBottom() - tokens_.integer("stroke.hairline"),
               area.getWidth(),
               tokens_.integer("stroke.hairline"));
}

// --- the ruler -----------------------------------------------------------------

bool CanvasPanel::rulerMouseDown(const juce::MouseEvent& event)
{
    const auto point = event.getPosition();
    if (!rulerArea().contains(point))
        return false;

    // The ruler is the song's: pattern mode plays from the pattern's own
    // start, which is nowhere on this timeline.
    if (state_.transport().mode != domain::PlayMode::song)
        return true;

    if (event.mods.isPopupMenu())
    {
        loopFrom_ = beatAtX(point.getX());
        loopDrawn_ = false;
        return true;
    }

    rulerHeld_ = true;
    static_cast<void>(
        bus_.execute(std::make_unique<domain::TransportSetPosition>(snap(beatAtX(point.getX()), true))));
    return true;
}

bool CanvasPanel::rulerMouseDrag(const juce::MouseEvent& event)
{
    const auto under = beatAtX(event.getPosition().getX());
    const auto beat = snap(under, true);
    if (rulerHeld_)
    {
        if (std::abs(state_.transport().positionBeats - beat) > 1e-9)
            static_cast<void>(bus_.execute(std::make_unique<domain::TransportSetPosition>(beat)));
        return true;
    }
    if (!loopFrom_.has_value())
        return false;

    // On the nearest bars, a bar at least: a loop of nothing would never advance.
    const auto bar = barBeats();
    const auto nearest = [bar](double beats) { return std::max(0.0, std::round(beats / bar) * bar); };
    const auto from = nearest(std::min(*loopFrom_, under));
    const auto to = std::max(from + bar, nearest(std::max(*loopFrom_, under)));
    loopDrawn_ = true;
    const auto& transport = state_.transport();
    if (!transport.looping || std::abs(transport.loopStartBeats - from) > 1e-9 ||
        std::abs(transport.loopEndBeats - to) > 1e-9)
        static_cast<void>(bus_.execute(std::make_unique<domain::TransportSetLoop>(true, from, to)));
    return true;
}

bool CanvasPanel::rulerMouseUp()
{
    if (rulerHeld_)
    {
        rulerHeld_ = false;
        return true;
    }
    if (!loopFrom_.has_value())
        return false;
    if (!loopDrawn_ && state_.transport().looping)
        static_cast<void>(bus_.execute(std::make_unique<domain::TransportSetLoop>(false, 0.0, 0.0)));
    loopFrom_.reset();
    return true;
}

juce::Rectangle<int> CanvasPanel::laneLedBounds(int lane) const
{
    if (lane < 0 || lane >= freeLaneCount() || roll_.has_value() || thinStrip(lane))
        return {};
    const auto header = headerArea();
    auto title =
        header.withY(gridArea().getY() + laneTop(lane) - firstLanePixel()).withHeight(laneHeightOf(lane));
    if (!bandsOfLane(lane).empty())
        title = title.removeFromTop(canvasChrome());
    const auto size = tokens_.integer("metric.playlist.laneLed");
    return juce::Rectangle<int>{size, size}.withCentre(
        {header.getRight() - tokens_.integer("space.sm") - size / 2, title.getCentreY()});
}

void CanvasPanel::paintLanes(juce::Graphics& g, juce::Rectangle<int> grid, juce::Rectangle<int> headers) const
{
    const auto hairline = tokens_.integer("stroke.hairline");
    const auto* shown = patternEditing::current(state_, selection_);

    g.saveState();
    g.reduceClipRegion(grid.getUnion(headers));

    // Bar lines first, under everything, and only the ones in sight.
    const auto barLength = barBeats();
    const auto firstBar = static_cast<int>(firstBeat() / barLength);
    const auto lastBar = static_cast<int>(std::ceil((firstBeat() + viewBeats()) / barLength));
    for (int bar = firstBar; bar <= lastBar; ++bar)
    {
        const auto x = xForBeat(bar * barLength);
        g.setColour(tokens_.colour(bar % 4 == 0 ? "color.grid.bar" : "color.grid.beat"));
        g.fillRect(x, grid.getY(), hairline, grid.getHeight());
    }

    g.setColour(tokens_.colour("color.surface.panel"));
    g.fillRect(headers);

    const auto& shownContent = content();
    const auto& all = shownContent.lanes;
    const auto clip = g.getClipBounds();
    juce::Rectangle<int> freshTitle;
    juce::String freshLabel;
    for (int lane = 0; lane < static_cast<int>(all.size()); ++lane)
    {
        const auto y = grid.getY() + laneTop(lane) - firstLanePixel();
        const auto laneHeight = laneHeightOf(lane);
        if (y + laneHeight <= std::max(grid.getY(), clip.getY()))
            continue;
        if (y >= std::min(grid.getBottom(), clip.getBottom()))
            break;

        auto name = headers.withY(y).withHeight(laneHeight);
        auto title = name;
        const auto& label = shownContent.laneLabels[static_cast<std::size_t>(lane)];
        const auto& entry = all[static_cast<std::size_t>(lane)];

        if (entry.kind == Lane::Kind::line)
        {
            // The line the pattern being edited was made for is lit: one
            // choice, three screens, as before lines were free.
            // Not an unfolded one: its keyboard says it, and the whole column would be lit.
            if (shown != nullptr && domain::ProjectState::laneOfPattern(shown->id) == entry.id &&
                !(roll_.has_value() && roll_->lane == entry.id))
            {
                g.setColour(tokens_.colour("color.state.selected"));
                g.fillRect(name);
            }
        }
        else if (entry.kind == Lane::Kind::automation)
        {
            // The line a slider's right-click asked for is the lit one.
            if (entry.line == shownAutomation_)
            {
                g.setColour(tokens_.colour("color.state.selected"));
                g.fillRect(name);
            }
        }

        g.setColour(tokens_.colour("color.border.hairline"));
        g.fillRect(grid.getX(), y + laneHeight - hairline, grid.getWidth(), hairline);
        g.fillRect(name.getX(), name.getBottom() - hairline, name.getWidth(), hairline);

        if (thinStrip(lane))
            continue;

        // On the canvas, the name sits over its band names.
        if (entry.kind == Lane::Kind::line && !bandsOfLane(lane).empty())
        {
            title = name.removeFromTop(canvasChrome());
            paintBandNames(g, lane, headers.withY(y).withHeight(laneHeight), label);
        }

        // An unfolded roll's line is not named: its block says its pattern.
        if (entry.kind == Lane::Kind::line && rollOn(lane).has_value())
            continue;
        if (entry.kind == Lane::Kind::fresh)
        {
            // Past the column under a roll: drawn last, over its hairline.
            freshTitle = freshLineArea().withY(title.getY()).withHeight(title.getHeight());
            freshLabel = label;
            continue;
        }
        // The light of the line, lit while it plays; its name gives it the room.
        const auto led = laneLedBounds(lane);
        // Greyed even where the light has no room (a roll unfolded, a thin strip): the veil says why.
        const auto silenced = state_.lanes()[static_cast<std::size_t>(lane)].muted;
        if (!led.isEmpty())
        {
            title.setRight(led.getX());
            g.setColour(tokens_.colour(silenced ? "color.grid.bar" : "color.accent.fill"));
            g.fillEllipse(led.toFloat());
            g.setColour(tokens_.colour("color.border.control"));
            g.drawEllipse(led.toFloat().reduced(tokens_.number("stroke.hairline") * 0.5f),
                          tokens_.number("stroke.hairline"));
        }
        g.setColour(tokens_.colour(silenced                 ? "color.text.disabled"
                                   : lane < freeLaneCount() ? "color.text.primary"
                                                            : "color.text.secondary"));
        g.setFont(lookAndFeel_.typography().sans("font.size.caption", "font.weight.semibold"));
        g.drawText(
            label, title.reduced(tokens_.integer("space.sm"), 0), juce::Justification::centredLeft, true);
    }

    g.setColour(tokens_.colour("color.border.hairline"));
    g.fillRect(headers.getRight() - hairline, headers.getY(), hairline, headers.getHeight());

    if (!freshTitle.isEmpty())
    {
        g.setColour(tokens_.colour("color.surface.panel"));
        g.fillRect(freshTitle.withTrimmedBottom(hairline));
        g.setColour(tokens_.colour("color.text.secondary"));
        g.setFont(lookAndFeel_.typography().sans("font.size.caption", "font.weight.semibold"));
        g.drawText(freshLabel,
                   freshTitle.reduced(tokens_.integer("space.sm"), 0),
                   juce::Justification::centredLeft,
                   true);
    }

    g.restoreState();
}

void CanvasPanel::paintBlocks(juce::Graphics& g, juce::Rectangle<int> grid) const
{
    const auto radius = tokens_.number("radius.sm");
    const auto* shown = patternEditing::current(state_, selection_);

    g.saveState();
    g.reduceClipRegion(grid);

    // Only what the repaint asked for: a window moved over the playlist
    // uncovers a strip, and the blocks outside it are not visited twice.
    const auto visible = g.getClipBounds();

    // Maj + drag: the selection stays where it is, and its copy is drawn where the hand takes it,
    // over the rest. Pressed and not moved yet, nothing is carried: a click draws no other picture of
    // the block (the picture of a moved block is a flat fill, one frame of it was a flash).
    const auto carried = move_.has_value() && (move_->offsetBeats != 0.0 || move_->laneOffset != 0);
    const auto copying = carried && move_->copy;
    std::vector<std::pair<const Block*, bool>> drawn;
    for (const auto& listed : content().blocks)
        drawn.emplace_back(&listed, carried && !copying && isSelected(listed.item));
    for (const auto& listed : content().blocks)
        if (copying && isSelected(listed.item))
            drawn.emplace_back(&listed, true);

    // The names, painted after every block: a run's name lies over the blocks that follow its first.
    struct Name
    {
        juce::Rectangle<int> area;
        const Block* block{nullptr}; // its name only, the same in the hand
        const domain::Pattern* laid{nullptr};
        bool thin{false};
    };
    std::vector<Name> names;

    for (const auto& [listedBlock, moving] : drawn)
    {
        const auto& listed = *listedBlock;
        // Stretched by the hand with others: drawn as long as it will be.
        const auto stretch = heldStretch(listed.item);
        std::optional<Block> stretched;
        if (stretch != 0.0)
        {
            stretched = listed;
            stretched->length += stretch;
        }
        const auto& entry = stretched.has_value() ? *stretched : listed;
        const auto& item = entry.item;
        const auto block =
            blockBounds(entry, moving ? move_->offsetBeats : 0.0, moving ? move_->laneOffset : 0);
        // In the hand, a block is its own run.
        const auto held = moving || stretch != 0.0;
        const auto reach = !held && entry.runEnd > entry.start + entry.length + 1e-9
                               ? block.withRight(xForBeat(entry.runEnd))
                               : block;
        if (block.isEmpty() || !reach.intersects(visible))
            continue;
        const auto nameOf = [&](const domain::Pattern* laid)
        {
            names.push_back({reach.reduced(tokens_.integer("space.xs"), 0)
                                 .removeFromTop(tokens_.integer("metric.playlist.labelHeight") +
                                                tokens_.integer("stroke.hairline")),
                             &listed,
                             laid,
                             thinStrip(laneAtY(block.getY()))});
        };
        // Out of sight, its run in it: its name only, the body is not painted for nothing.
        if (!block.intersects(visible))
        {
            if (!entry.follows)
                nameOf(item.audio ? nullptr : state_.findPattern(entry.pattern));
            continue;
        }

        // The layings of the pattern being edited are lit: an edit in the rack
        // lands in every one of them, and the screen says so before the ear
        // does.
        const auto lit = !item.audio && shown != nullptr && entry.pattern == shown->id;

        // Each block in its track's colour, lit when it is the pattern being
        // edited; a sample in the colour of the track it plays on.
        const auto* audio =
            item.audio && entry.clip.has_value() ? state_.findAudioClip(*entry.clip) : nullptr;
        const auto* laid = item.audio ? nullptr : state_.findPattern(entry.pattern);
        g.setColour(audio != nullptr  ? trackColour(audio->trackId, true)
                    : laid != nullptr ? patternColour(*laid, lit)
                                      : tokens_.colour("color.note.fillSoft"));
        g.fillRoundedRectangle(block.toFloat(), radius);

        // The content, under the name band, when the block is wide enough to
        // show it as more than a smear.
        auto content = block.reduced(tokens_.integer("space.xs"), tokens_.integer("stroke.hairline"));
        content.removeFromTop(tokens_.integer("metric.playlist.labelHeight"));
        if (block.getWidth() >= tokens_.integer("metric.playlist.previewMinWidth") && !content.isEmpty())
        {
            if (entry.clip.has_value())
            {
                if (const auto* clip = state_.findAudioClip(*entry.clip); clip != nullptr)
                {
                    // Nothing yet the first time: the sample is being measured
                    // on another thread, and the block fills in when it is.
                    if (const auto peaks = samples_.waveform(clip->sample); peaks != nullptr)
                    {
                        // An edited clip draws what it plays. shortcut: reshaped at each
                        // paint, cache it by edit if long clips show in a repaint's profile.
                        if (clip->sample.edit.has_value())
                            paintWaveform(g,
                                          peaks->edited(*clip->sample.edit, state_.tempoAt(clip->startBeats)),
                                          block,
                                          content,
                                          grid);
                        else
                            paintWaveform(g, *peaks, block, content, grid);
                    }
                    else
                    {
                        // Measured on another thread: where it will be drawn.
                        Skeleton::paintAtRest(
                            g,
                            tokens_,
                            content.toFloat().withSizeKeepingCentre(static_cast<float>(content.getWidth()),
                                                                    content.getHeight() / 2.0f));
                    }
                }
            }
            else if (!moving)
            {
                // On the canvas the block is its bands, drawn at every scale;
                // a block being moved keeps its picture until it lands.
                auto placement = shownPlacement(domain::PlacementId::parse(item.id).value());
                const auto* pattern =
                    placement.has_value() ? state_.findPattern(placement->patternId) : nullptr;
                if (pattern != nullptr && stretch != 0.0)
                    placement->lengthBeats = entry.length;
                if (pattern != nullptr)
                    paintCanvasBlock(g, *placement, *pattern, block, entry.lane, grid);
            }
            else if (const auto* preview = previews_.find(entry.pattern); preview != nullptr)
            {
                paintPreview(g, *preview, content);
            }
        }

        // A selected block is outlined, so a selection of twenty reads at a
        // glance and a single one does not look like the pattern being edited.
        if (isSelected(item))
        {
            g.setColour(tokens_.colour("color.note.selected"));
            g.drawRoundedRectangle(
                block.toFloat(), radius, static_cast<float>(tokens_.integer("stroke.hairline") * 2));
        }

        if (!held && entry.follows)
            continue;
        nameOf(laid);
    }

    // rule 9: inside a grid row
    const auto font = lookAndFeel_.typography().sans("font.size.micro", "font.weight.semibold");
    const auto ink = tokens_.colour("color.note.label");
    for (auto& [label, named, laid, thin] : names)
    {
        // The channels the pattern holds, a dot each in its colour, at the
        // right of the name: which instruments a block
        // plays, read before opening it.
        if (laid != nullptr && laid->clips.size() > 1)
        {
            const auto dot = tokens_.integer("space.sm");
            const auto gap = tokens_.integer("space.xs");
            const auto room = static_cast<int>(laid->clips.size()) * (dot + gap);
            // A long run's end is mostly out of sight: its dots are not painted for nothing.
            if (room * 2 < label.getWidth() && label.withLeft(label.getRight() - room).intersects(visible))
            {
                auto dots = label.removeFromRight(room);
                for (const auto& row : laid->clips)
                {
                    const auto at = dots.removeFromLeft(dot + gap).withSizeKeepingCentre(dot, dot);
                    g.setColour(trackColour(row.trackId, true));
                    g.fillEllipse(at.toFloat());
                    // Ringed: the block's own channel shares its colour.
                    g.setColour(ink);
                    g.drawEllipse(at.toFloat(), static_cast<float>(tokens_.integer("stroke.hairline")));
                }
            }
        }
        // A run begun left of the view keeps its name in sight, at the grid's edge.
        label.setLeft(std::max(label.getX(), grid.getX() + tokens_.integer("space.xs")));
        if (thin || label.getWidth() <= 0)
            continue;

        // Too long: « Pattern 4 » says « 4 »; still too long, it fades at the edge, never « … ».
        const auto shorter = named->labelWidth > label.getWidth() && named->shortLabel.isNotEmpty();
        const auto& text = shorter ? named->shortLabel : named->label;
        g.setFont(font);
        if ((shorter ? named->shortWidth : named->labelWidth) > label.getWidth())
        {
            const auto fade = static_cast<float>(tokens_.integer("metric.canvas.nameFade"));
            const auto right = static_cast<float>(label.getRight());
            g.setGradientFill(
                juce::ColourGradient{ink, right - fade, 0.0f, ink.withAlpha(0.0f), right, 0.0f, false});
        }
        else
        {
            g.setColour(ink);
        }
        g.drawText(text, label, juce::Justification::centredLeft, false);
    }

    g.restoreState();
}

juce::Colour CanvasPanel::trackColour(domain::TrackId track, bool lit) const
{
    return tokens_.colour((lit ? "color.track.fill." : "color.track.soft.") +
                          juce::String{colours_.ofTrack(track)});
}

juce::Colour CanvasPanel::patternColour(const domain::Pattern& pattern, bool lit) const
{
    return tokens_.colour((lit ? "color.track.fill." : "color.track.soft.") +
                          juce::String{colours_.ofPattern(pattern)});
}

void CanvasPanel::paintPreview(juce::Graphics& g,
                               const PatternPreview& preview,
                               juce::Rectangle<int> area) const
{
    // The geometry was computed once, when the notes changed; a repaint only
    // scales it to the block.
    const auto box = area.toFloat();
    const auto thinnest = static_cast<float>(tokens_.integer("metric.playlist.previewNoteMinHeight"));

    g.setColour(tokens_.colour("color.preview.note"));
    for (const auto& note : preview.notes)
    {
        g.fillRect(box.getX() + note.x * box.getWidth(),
                   box.getY() + note.y * box.getHeight(),
                   std::max(thinnest, note.width * box.getWidth()),
                   std::max(thinnest, note.height * box.getHeight()));
    }
}

void CanvasPanel::paintWaveform(juce::Graphics& g,
                                const WaveformPeaks& peaks,
                                juce::Rectangle<int> block,
                                juce::Rectangle<int> area,
                                juce::Rectangle<int> visible) const
{
    // Only the columns on screen: a sample of several minutes laid under a
    // zoomed view draws the few hundred pixels that show, not the whole of it.
    const auto shown = area.getIntersection(visible);
    if (shown.isEmpty() || block.getWidth() <= 0 || peaks.seconds <= 0.0)
        return;

    const auto secondsPerPixel = peaks.seconds / static_cast<double>(block.getWidth());
    const auto from = static_cast<double>(shown.getX() - block.getX()) * secondsPerPixel;
    const auto to = static_cast<double>(shown.getRight() - block.getX()) * secondsPerPixel;
    const auto columns = peaks.columns(from, to, shown.getWidth());

    const auto middle = static_cast<float>(area.getCentreY());
    const auto half = static_cast<float>(area.getHeight()) * 0.5f;
    const auto stroke = static_cast<float>(tokens_.integer("metric.playlist.waveStroke"));

    g.setColour(tokens_.colour("color.preview.wave"));
    for (std::size_t column = 0; column < columns.size(); ++column)
    {
        const auto x = static_cast<float>(shown.getX()) + static_cast<float>(column);
        const auto top = middle - std::clamp(columns[column].maximum, -1.0f, 1.0f) * half;
        const auto bottom = middle - std::clamp(columns[column].minimum, -1.0f, 1.0f) * half;
        g.fillRect(x, top, stroke, std::max(stroke, bottom - top));
    }
}

std::vector<juce::Rectangle<int>> CanvasPanel::playheadBars() const
{
    const auto beats = clock_.displayBeats();
    const auto stroke = tokens_.integer("stroke.playhead");
    const auto grid = gridArea();
    const auto inSight = [this](double at) { return at >= firstBeat() && at <= firstBeat() + viewBeats(); };

    std::vector<juce::Rectangle<int>> bars;
    const auto& transport = state_.transport();
    if (transport.mode == domain::PlayMode::song)
    {
        if (inSight(beats))
        {
            const auto ruler = rulerArea();
            bars.emplace_back(xForBeat(beats), ruler.getY(), stroke, grid.getBottom() - ruler.getY());
        }
        return bars;
    }

    // Pattern mode plays the pattern of the selector alone while the canvas
    // keeps the song: the playhead runs in each of its blocks, where the
    // loop is in it, and only over the part a cut left. Only while it plays:
    // stopped, a line in each block read as a cut.
    const auto local = patternEditing::localBeats(state_, transport.auditionedPattern, beats);
    if (!local.has_value() || !clock_.isPlaying())
        return bars;
    const auto marker = tokens_.integer("metric.canvas.patHeadMarker");
    for (const auto& block : content().blocks)
    {
        if (block.item.audio || block.pattern != transport.auditionedPattern)
            continue;
        const auto placement = shownPlacement(domain::PlacementId::parse(block.item.id).value());
        if (!placement.has_value())
            continue;
        const auto at = originOf(*placement) + *local;
        if (at < block.start || at >= block.start + block.length || !inSight(at))
            continue;
        // The marker's width, centred on the beat: what is drawn there, its mark in the name strip
        // and its line under it.
        const auto bounds = blockBounds(block, 0.0, 0).getIntersection(grid);
        if (!bounds.isEmpty())
            bars.emplace_back(xForBeat(at) - marker / 2, bounds.getY(), marker, bounds.getHeight());
    }
    return bars;
}

void CanvasPanel::paintPlayhead(juce::Graphics& g) const
{
    if (state_.transport().mode == domain::PlayMode::song)
    {
        g.setColour(tokens_.colour("color.accent.live"));
        for (const auto& bar : playheadBars())
            g.fillRect(bar);
        return;
    }

    // In each block of the pattern played: a mark in the name strip and a thin
    // line under it, in the accent; never across the name, where a white line read as a cut.
    const auto hairline = tokens_.integer("stroke.hairline");
    const auto label = tokens_.integer("metric.playlist.labelHeight") + hairline;
    g.setColour(tokens_.colour("color.accent.primary"));
    for (const auto& bar : playheadBars())
    {
        const auto x = static_cast<float>(bar.getCentreX());
        const auto top = static_cast<float>(bar.getY());
        const auto half = static_cast<float>(bar.getWidth()) / 2.0f;
        juce::Path mark;
        mark.addTriangle(x - half, top, x + half, top, x, top + half);
        g.fillPath(mark);
        g.fillRect(bar.getCentreX(), bar.getY() + label, hairline, std::max(0, bar.getHeight() - label));
    }
}

void CanvasPanel::frame()
{
    closeTempoWheel(true);
    closeAutomationWheel(true);
    closeVelocityWheel(true);
    glide();
    followPlayhead();
    moveSuite();

    // A take: the grid again whenever its notes moved — a note came, or one
    // held grew. Nothing while no take is recorded.
    std::size_t signature = 0;
    if (live_.recording() == LiveHost::Recording::recording)
    {
        for (const auto& note : live_.takeNotes())
            signature = signature * 31U + static_cast<std::size_t>(note.pitch) * 7U +
                        static_cast<std::size_t>(std::lround((note.startBeats + note.lengthBeats) * 64.0));
        signature += 1;
    }
    if (signature != takeSignature_)
    {
        takeSignature_ = signature;
        repaint();
    }

    // An audio take is written where the view may not be: the view goes to
    // it, its line and its bar, when it ends. The big roll's window
    // keeps its roll.
    if (!inWindow_ && live_.recording() != LiveHost::Recording::idle)
    {
        if (!clipsBeforeTake_.has_value())
        {
            clipsBeforeTake_.emplace();
            for (const auto& clip : state_.audioClips())
                clipsBeforeTake_->push_back(clip.id);
        }
    }
    else if (clipsBeforeTake_.has_value())
    {
        const auto before = std::exchange(clipsBeforeTake_, std::nullopt).value();
        for (const auto& clip : state_.audioClips())
        {
            if (std::find(before.begin(), before.end(), clip.id) != before.end())
                continue;
            const auto index = state_.laneIndex(clip.laneId);
            if (!index)
                break;
            const auto lane = static_cast<int>(index.value());
            const auto height = laneHeightOf(lane);
            const auto top = laneTop(lane);
            const auto visible = gridArea().getHeight();
            if (top < firstLanePixel() || top + height > firstLanePixel() + visible)
                setFirstLanePixel(top - std::max(0, visible - height) / 2);
            if (clip.startBeats < firstBeat() || clip.startBeats >= firstBeat() + viewBeats())
                setView(std::floor(clip.startBeats / barBeats()) * barBeats(), zoom_);
            repaint();
            break;
        }
    }

    // Only the columns the playhead leaves and reaches are repainted.
    auto wanted = playheadBars();
    if (wanted == paintedPlayhead_)
        return;

    const auto margin = tokens_.integer("stroke.hairline");
    for (const auto& bar : paintedPlayhead_)
        repaint(bar.expanded(margin, 0));
    for (const auto& bar : wanted)
        repaint(bar.expanded(margin, 0));

    paintedPlayhead_ = std::move(wanted);
    ++playheadMoves_;
}

// --- editing ----------------------------------------------------------------

std::optional<domain::LaneId>
CanvasPanel::lineFor(int lane, std::vector<std::unique_ptr<domain::Command>>& commands) const
{
    if (lane < 0 || lane > freeLaneCount())
        return std::nullopt;
    if (lane < freeLaneCount())
        return state_.lanes()[static_cast<std::size_t>(lane)].id;

    // The identifier is drawn here, by the caller, like every identifier in
    // this project: the command engenders none.
    const auto fresh = domain::LaneId::generate();
    commands.push_back(std::make_unique<domain::CreateLane>(fresh, std::string{}, state_.lanes().size()));
    return fresh;
}

void CanvasPanel::placeAt(int lane, double beats)
{
    // The pattern of the selector, on any line, as FL does
    // (until then the line a pattern was made for laid that pattern). With no
    // pattern chosen, the one the line was made for.
    if (const auto* clip = brushClip(); clip != nullptr)
    {
        if (lane < 0 || lane > freeLaneCount())
            return;
        BlockStroke stroke{};
        stroke.lane = lane;
        stroke.length = clip->sample.playedSeconds(state_.tempoAt(beats)) * state_.tempoAt(beats) / 60.0;
        stroke.starts = {beats};
        stroke.pressedBeats = beats;
        stroke.audio = clip->id;
        blockStroke_ = stroke;
        repaint();
        return;
    }

    const auto* pattern = patternEditing::current(state_, selection_);
    if (pattern == nullptr && lane >= 0 && lane < freeLaneCount())
    {
        const auto laneId = state_.lanes()[static_cast<std::size_t>(lane)].id;
        for (const auto& candidate : state_.patterns())
        {
            if (domain::ProjectState::laneOfPattern(candidate.id) == laneId)
                pattern = &candidate;
        }
    }
    if (pattern == nullptr || lane < 0 || lane > freeLaneCount())
        return;
    selection_.selectPattern(pattern->id);

    // The stroke starts here; the release lays it.
    blockStroke_ = BlockStroke{lane, pattern->id, pattern->lengthBeats, {beats}, beats};
    repaint();
}

void CanvasPanel::commitBlockStroke()
{
    if (!blockStroke_.has_value())
        return;
    const auto stroke = std::move(*blockStroke_);
    blockStroke_.reset();
    repaint();

    std::vector<std::unique_ptr<domain::Command>> commands;
    const auto line = lineFor(stroke.lane, commands);
    if (const auto* clip = state_.findAudioClip(stroke.audio); clip != nullptr && line.has_value())
    {
        // The same sample, on the channel it plays on: audio.place, one per
        // start, each identifier made here.
        std::vector<Item> laidClips;
        for (const auto start : stroke.starts)
        {
            const auto clipId = domain::AudioClipId::generate();
            commands.push_back(
                std::make_unique<domain::PlaceAudio>(clipId, clip->trackId, clip->sample, start, *line));
            laidClips.push_back(Item{true, clipId.toString()});
        }
        domain::GroupOptions group{};
        group.label = laidClips.size() == 1 ? tr("poser un sample") : tr("peindre des samples");
        if (bus_.executeGroup(std::move(commands), group).ok())
        {
            selected_ = std::move(laidClips);
            handBlocks_ = selected_;
        }
        return;
    }
    if (!line.has_value() || state_.findPattern(stroke.pattern) == nullptr)
        return;

    std::vector<Item> placed;
    domain::PlacementId last{};
    for (const auto start : stroke.starts)
    {
        last = domain::PlacementId::generate();
        commands.push_back(std::make_unique<domain::PlacePattern>(last, stroke.pattern, start, *line));
        placed.push_back(Item{false, last.toString()});
    }

    domain::GroupOptions group{};
    group.label = placed.size() == 1 ? tr("poser un pattern") : tr("peindre des blocs");
    const auto single = placed.size() == 1 ? last : domain::PlacementId{};
    if (bus_.executeGroup(std::move(commands), group).ok())
    {
        laidByClick_ = single;
        laidByClickAt_ = juce::Time::getMillisecondCounter();
        selected_ = std::move(placed);
        handBlocks_ = selected_;
    }
}

const domain::AudioClip* CanvasPanel::brushClip() const
{
    return brushAudio_.isNil() ? nullptr : state_.findAudioClip(brushAudio_);
}

juce::String CanvasPanel::brushName() const
{
    if (const auto* clip = brushClip(); clip != nullptr)
        return juce::String::fromUTF8(clip->sample.name.c_str());
    const auto* pattern = patternEditing::current(state_, selection_);
    return pattern != nullptr ? juce::String::fromUTF8(pattern->name.c_str()) : juce::String{};
}

void CanvasPanel::paintBlockStroke(juce::Graphics& g) const
{
    if (!blockStroke_.has_value())
        return;
    const auto* clip = state_.findAudioClip(blockStroke_->audio);
    const auto* pattern = state_.findPattern(blockStroke_->pattern);
    if (pattern == nullptr && clip == nullptr)
        return;

    g.saveState();
    g.reduceClipRegion(gridArea());
    for (const auto start : blockStroke_->starts)
    {
        Block shown{};
        shown.lane = blockStroke_->lane;
        shown.start = start;
        shown.length = blockStroke_->length;
        const auto area = blockBounds(shown, 0.0, 0);
        g.setColour(clip != nullptr ? trackColour(clip->trackId, false) : patternColour(*pattern, false));
        g.fillRect(area);
        g.setColour(clip != nullptr ? trackColour(clip->trackId, true) : patternColour(*pattern, true));
        g.drawRect(area, tokens_.integer("stroke.hairline"));
    }
    g.restoreState();
}

// A .mid dropped on the canvas: one new pattern, a channel per track of the file, placed under
// the pointer, in one group of existing commands, one Ctrl+Z. The file's tempo and meter only into a project
// that plays nothing yet; otherwise the history's name says the project's were kept.
void CanvasPanel::dropMidi(const juce::File& file, juce::Point<int> at)
{
    const auto song = midiReader()(file);
    if (!song.has_value())
    {
        sayMidiRefused(
            file,
            tr("Proof ne sait pas le lire : le fichier est abîmé, ou il compte le temps en images de "
               "vidéo (SMPTE) au lieu de temps musicaux."));
        return;
    }
    if (std::all_of(
            song->tracks.begin(), song->tracks.end(), [](const auto& track) { return track.notes.empty(); }))
    {
        sayMidiRefused(file, tr("Il n'a aucune note : rien à poser."));
        return;
    }

    domain::midi::Laying laying;
    laying.song = *song;
    laying.name = file.getFileNameWithoutExtension().toStdString();
    laying.atBeats = snap(beatAtX(at.getX()), false);
    // On the line under the pointer; below the lines, on a line of its own, as a dropped sample.
    std::vector<std::unique_ptr<domain::Command>> line;
    laying.lane = lineFor(laneAtY(at.getY()), line).value_or(domain::LaneId{});
    for (const auto& track : laying.song.tracks)
    {
        if (track.notes.empty())
            continue;
        laying.tracks.push_back(domain::TrackId::generate());
        laying.inserts.push_back(domain::TrackId::generate());
        laying.rows.push_back(domain::ClipId::generate());
        laying.instruments.push_back(domain::PluginId::generate());
        for (std::size_t index = 0; index < track.notes.size(); ++index)
            laying.noteIds.push_back(domain::NoteId::generate());
    }
    laying.pattern = domain::PatternId::generate();
    laying.placement = domain::PlacementId::generate();
    for (std::size_t index = 1; index < laying.song.tempo.size(); ++index)
        laying.tempoIds.push_back(domain::TempoPointId::generate());

    const auto takesTempo = domain::midi::takesTempo(state_);
    auto commands = domain::midi::commandsFor(state_, laying);
    if (!commands.ok())
    {
        sayMidiRefused(file, tr("Proof n'a pas pu le poser dans ce projet."));
        return;
    }
    // The new line first: the block is placed on it.
    auto laid = std::move(line);
    for (auto& command : commands.value())
        laid.push_back(std::move(command));
    domain::GroupOptions group{};
    group.label = tr(takesTempo ? "{1}" : "{1} (le tempo du projet gardé)",
                     domain::midi::groupLabel(file.getFileName().toStdString()));
    if (!bus_.executeGroup(std::move(laid), group).ok())
    {
        sayMidiRefused(file, tr("Proof n'a pas pu le poser dans ce projet."));
        return;
    }
    selected_ = {Item{false, laying.placement.toString()}};
    handBlocks_ = selected_;
    repaint();
}

void CanvasPanel::sayMidiRefused(const juce::File& file, const juce::String& why)
{
    auto* window = new juce::AlertWindow(
        tr("Pas posé : {1}", file.getFileName()), why, juce::MessageBoxIconType::NoIcon, this);
    window->addButton(tr("Fermer"), 0, juce::KeyPress(juce::KeyPress::returnKey));
    dialogs::show(window, this, [](int) {});
}

void CanvasPanel::dropSample(const juce::File& file, juce::Point<int> at)
{
    auto sample = samples_.import(file);
    if (!sample)
        return;

    // A recording gets a track of its own, named after it, the way FL gives a
    // dropped sample a playlist track: two commands, one thing the user did,
    // one Ctrl+Z.
    const auto trackId = domain::TrackId::generate();
    const auto clipId = domain::AudioClipId::generate();
    const auto beats = snap(beatAtX(at.getX()), false);

    std::vector<std::unique_ptr<domain::Command>> commands;
    commands.push_back(std::make_unique<domain::AddTrack>(
        trackId, samples_.titleOf(file).toStdString(), 0.0, domain::TrackId::generate()));

    // On the line under the pointer; below the lines, on a line of its own,
    // the track's.
    const auto line = lineFor(laneAtY(at.getY()), commands);
    commands.push_back(std::make_unique<domain::PlaceAudio>(
        clipId, trackId, sample.value(), beats, line.value_or(domain::LaneId{})));

    domain::GroupOptions group{};
    group.label = tr("déposer {1}", sample.value().name);

    if (!bus_.executeGroup(std::move(commands), group).ok())
        return;

    selected_ = {Item{true, clipId.toString()}};
    handBlocks_ = selected_;
    brushAudio_ = clipId;

    // Where it landed is shown: dropped under the lines, its line is the last one, maybe out
    // of sight. The canvas scrolls to it and the clip is ringed once, for motion.duration.swap.
    if (const auto* placed = state_.findAudioClip(clipId); placed != nullptr)
        if (const auto index = state_.laneIndex(placed->laneId); index)
        {
            const auto lane = static_cast<int>(index.value());
            const auto top = laneTop(lane);
            const auto height = laneHeightOf(lane);
            if (top < firstLanePixel() || top + height > firstLanePixel() + gridArea().getHeight())
                setFirstLanePixel(top - (gridArea().getHeight() - height) / 2);
        }
    dropShown_ = clipId;
    juce::Timer::callAfterDelay(tokens_.integer("motion.duration.swap"),
                                [safe = juce::Component::SafePointer<CanvasPanel>{this}, clipId]
                                {
                                    if (safe == nullptr || safe->dropShown_ != clipId)
                                        return;
                                    safe->dropShown_.reset();
                                    safe->repaint();
                                });

    // Pattern mode plays the auditioned pattern and nothing of the
    // arrangement: a clip dropped there would stay silent until SONG. A drop
    // on the playlist is a gesture on the song, so the song is what plays.
    if (state_.transport().mode == domain::PlayMode::pattern)
        static_cast<void>(bus_.execute(
            std::make_unique<domain::TransportSetMode>(domain::PlayMode::song, domain::PatternId{})));
}

void CanvasPanel::moveSelection(double offsetBeats, int laneOffset, bool copy)
{
    if (selected_.empty() || (offsetBeats == 0.0 && laneOffset == 0))
        return;

    // Never before the origin: the whole selection stops where its earliest
    // block would cross it, so the shape of the selection is kept.
    double earliest = 0.0;
    bool first = true;
    for (const auto& item : selected_)
    {
        if (const auto start = startOf(item); start.has_value())
        {
            earliest = first ? *start : std::min(earliest, *start);
            first = false;
        }
    }
    const auto offset = std::max(offsetBeats, -earliest);

    // Never above the first line either, for the same reason; below the last
    // one, the blocks that would fall off land on one new line.
    auto topmost = freeLaneCount();
    for (const auto& item : selected_)
        topmost = std::min(topmost, std::max(0, laneOf(item)));
    const auto lines = std::max(laneOffset, -topmost);
    if (offset == 0.0 && lines == 0)
        return;

    std::vector<std::unique_ptr<domain::Command>> commands;
    std::optional<domain::LaneId> fresh;
    std::vector<Item> copies;
    for (const auto& item : selected_)
    {
        const auto start = startOf(item);
        if (!start.has_value())
            continue;

        domain::LaneId line{};
        if (lines != 0)
        {
            const auto target = std::min(laneOf(item) + lines, freeLaneCount());
            if (target < freeLaneCount())
                line = state_.lanes()[static_cast<std::size_t>(target)].id;
            else
            {
                if (!fresh.has_value())
                    fresh = lineFor(freeLaneCount(), commands);
                line = fresh.value_or(domain::LaneId{});
            }
        }

        if (copy)
        {
            // Maj + drag: a new laying of the same content, as Ctrl+B lays it,
            // where the hand let go; its line, when it stays on it, is the original's.
            if (line.isNil())
                line = laneOf(item) >= 0 && laneOf(item) < freeLaneCount()
                           ? state_.lanes()[static_cast<std::size_t>(laneOf(item))].id
                           : domain::LaneId{};
            if (item.audio)
            {
                const auto* clip = state_.findAudioClip(domain::AudioClipId::parse(item.id).value());
                if (clip == nullptr)
                    continue;
                const auto clipId = domain::AudioClipId::generate();
                commands.push_back(std::make_unique<domain::PlaceAudio>(
                    clipId, clip->trackId, clip->sample, *start + offset, line));
                copies.push_back(Item{true, clipId.toString()});
            }
            else if (const auto* placement =
                         state_.findPlacement(domain::PlacementId::parse(item.id).value());
                     placement != nullptr)
            {
                const auto placementId = domain::PlacementId::generate();
                commands.push_back(std::make_unique<domain::PlacePattern>(placementId,
                                                                          placement->patternId,
                                                                          *start + offset,
                                                                          line,
                                                                          placement->offsetBeats,
                                                                          placement->lengthBeats,
                                                                          placement->repeats));
                copies.push_back(Item{false, placementId.toString()});
            }
        }
        else if (item.audio)
            commands.push_back(std::make_unique<domain::MoveAudio>(
                domain::AudioClipId::parse(item.id).value(), *start + offset, line));
        else
            commands.push_back(std::make_unique<domain::MovePlacement>(
                domain::PlacementId::parse(item.id).value(), *start + offset, line));
    }

    domain::GroupOptions group{};
    if (copy)
        group.label = selected_.size() == 1 ? tr("dupliquer un bloc") : tr("dupliquer la sélection");
    else
        group.label = selected_.size() == 1 ? tr("déplacer un bloc") : tr("déplacer la sélection");
    // The copies become the selection; a hand's pick stays one.
    const auto hand = !choosing();
    if (bus_.executeGroup(std::move(commands), group).ok() && copy)
    {
        selected_ = std::move(copies);
        if (hand)
            handBlocks_ = selected_;
    }
}

void CanvasPanel::removeSelection()
{
    if (selected_.empty())
        return;

    // The line of a track goes with its last clip, unless someone named it.
    std::vector<domain::AudioClipId> audio;
    std::vector<domain::PlacementId> placements;
    for (const auto& item : selected_)
    {
        if (item.audio)
            audio.push_back(domain::AudioClipId::parse(item.id).value());
        else
            placements.push_back(domain::PlacementId::parse(item.id).value());
    }

    if (laneEditing::removeBlocks(bus_, state_, audio, placements))
        selected_.clear();
}

void CanvasPanel::copySelection()
{
    clipboard_.clear();

    double earliest = 0.0;
    bool first = true;
    for (const auto& item : selected_)
    {
        if (const auto start = startOf(item); start.has_value())
        {
            earliest = first ? *start : std::min(earliest, *start);
            first = false;
        }
    }

    for (const auto& item : selected_)
    {
        Copied copied{};
        copied.audio = item.audio;

        if (item.audio)
        {
            const auto* clip = state_.findAudioClip(domain::AudioClipId::parse(item.id).value());
            if (clip == nullptr)
                continue;
            copied.trackId = clip->trackId;
            copied.laneId = clip->laneId;
            copied.sample = clip->sample;
            copied.offsetBeats = clip->startBeats - earliest;
        }
        else
        {
            const auto* placement = state_.findPlacement(domain::PlacementId::parse(item.id).value());
            if (placement == nullptr)
                continue;
            copied.patternId = placement->patternId;
            copied.laneId = placement->laneId;
            copied.offsetBeats = placement->startBeats - earliest;
            copied.partOffsetBeats = placement->offsetBeats;
            copied.partLengthBeats = placement->lengthBeats;
            copied.repeats = placement->repeats;
        }

        clipboard_.push_back(std::move(copied));
    }
}

void CanvasPanel::pasteAt(double beats)
{
    if (clipboard_.empty())
        return;

    // New layings of the same content: a pasted pattern is the same pattern,
    // so editing it later changes every copy, the way it does in FL. Each on
    // the line it was copied from; a line removed since gives the block back
    // to the line of its pattern or its track.
    std::vector<std::unique_ptr<domain::Command>> commands;
    std::vector<Item> pasted;

    for (const auto& copied : clipboard_)
    {
        const auto line = state_.findLane(copied.laneId) != nullptr ? copied.laneId : domain::LaneId{};

        if (copied.audio)
        {
            if (!copied.sample.has_value() || state_.findTrack(copied.trackId) == nullptr)
                continue;

            const auto clipId = domain::AudioClipId::generate();
            commands.push_back(std::make_unique<domain::PlaceAudio>(
                clipId, copied.trackId, *copied.sample, beats + copied.offsetBeats, line));
            pasted.push_back(Item{true, clipId.toString()});
        }
        else
        {
            if (state_.findPattern(copied.patternId) == nullptr)
                continue;

            const auto placementId = domain::PlacementId::generate();
            commands.push_back(std::make_unique<domain::PlacePattern>(placementId,
                                                                      copied.patternId,
                                                                      beats + copied.offsetBeats,
                                                                      line,
                                                                      copied.partOffsetBeats,
                                                                      copied.partLengthBeats,
                                                                      copied.repeats));
            pasted.push_back(Item{false, placementId.toString()});
        }
    }

    if (commands.empty())
        return;

    domain::GroupOptions group{};
    group.label = tr("coller");
    if (bus_.executeGroup(std::move(commands), group).ok())
        selected_ = std::move(pasted);
}

void CanvasPanel::duplicateSelection()
{
    if (selected_.empty())
        return;

    // Right after the selection, rounded up to the bar: what Ctrl+B does in FL.
    double earliest = 0.0;
    double latest = 0.0;
    bool first = true;
    for (const auto& item : selected_)
    {
        const auto start = startOf(item);
        if (!start.has_value())
            continue;

        earliest = first ? *start : std::min(earliest, *start);
        latest = first ? *start + lengthOf(item) : std::max(latest, *start + lengthOf(item));
        first = false;
    }
    if (first)
        return;

    copySelection();
    pasteAt(earliest + ceilToBar(latest - earliest, barBeats()));
}

void CanvasPanel::editLyrics()
{
    // The picked notes in the order they are sung: by their start, the lower first when struck together.
    struct Sung
    {
        domain::ClipId clip;
        domain::Note note;
    };
    std::vector<Sung> sung;
    for (const auto& picked : pickedNotes_)
    {
        const auto* clip = state_.findClip(picked.clip);
        if (clip == nullptr)
            continue;
        for (const auto& note : clip->notes)
            if (note.id == picked.note)
                sung.push_back({picked.clip, note});
    }
    if (sung.empty())
        return;
    std::stable_sort(sung.begin(),
                     sung.end(),
                     [](const Sung& a, const Sung& b)
                     {
                         return a.note.startBeats != b.note.startBeats ? a.note.startBeats < b.note.startBeats
                                                                       : a.note.pitch < b.note.pitch;
                     });

    std::vector<std::string> written;
    for (const auto& one : sung)
        written.push_back(one.note.lyric);

    const auto count = juce::String(static_cast<int>(sung.size()));
    auto* window = new juce::AlertWindow(
        tr("Paroles · {1}{2| note| notes}", count, sung.size()),
        tr("Une syllabe par note. « pa-pers » coupe un mot, « - » tient la syllabe d'avant."),
        juce::MessageBoxIconType::NoIcon,
        this);
    window->addTextEditor("lyrics", juce::String::fromUTF8(domain::lyrics::line(written).c_str()));
    window->addButton(tr("Écrire"), 1, juce::KeyPress(juce::KeyPress::returnKey));
    window->addButton(tr("Annuler"), 0, juce::KeyPress(juce::KeyPress::escapeKey));

    juce::Component::SafePointer<CanvasPanel> safe{this};
    dialogs::show(
        window,
        this,
        [safe, window, sung](int result)
        {
            if (safe == nullptr || result != 1)
                return;

            // A syllable per note; the notes past the last syllable sing nothing.
            const auto syllables =
                domain::lyrics::split(window->getTextEditorContents("lyrics").toStdString());
            std::vector<std::pair<domain::ClipId, std::vector<domain::SetNoteLyrics::Lyric>>> rows;
            for (std::size_t index = 0; index < sung.size(); ++index)
            {
                auto row = std::find_if(
                    rows.begin(), rows.end(), [&](const auto& r) { return r.first == sung[index].clip; });
                if (row == rows.end())
                {
                    rows.emplace_back(sung[index].clip, std::vector<domain::SetNoteLyrics::Lyric>{});
                    row = std::prev(rows.end());
                }
                row->second.emplace_back(sung[index].note.id,
                                         index < syllables.size() ? syllables[index] : std::string{});
            }
            std::vector<std::unique_ptr<domain::Command>> commands;
            for (auto& [clip, lyrics] : rows)
                commands.push_back(std::make_unique<domain::SetNoteLyrics>(clip, std::move(lyrics)));
            static_cast<void>(
                safe->executeNotes(std::move(commands), tr("paroles de {1}{1| note| notes}", sung.size())));
            safe->repaint();
        });
}

void CanvasPanel::renamePattern(domain::PatternId patternId)
{
    const auto* pattern = state_.findPattern(patternId);
    if (pattern == nullptr)
        return;

    auto* window =
        new juce::AlertWindow(tr("Renommer le pattern"), {}, juce::MessageBoxIconType::NoIcon, this);
    window->addTextEditor("name", juce::String::fromUTF8(pattern->name.c_str()));
    window->addButton(tr("Renommer"), 1, juce::KeyPress(juce::KeyPress::returnKey));
    window->addButton(tr("Annuler"), 0, juce::KeyPress(juce::KeyPress::escapeKey));

    juce::Component::SafePointer<CanvasPanel> safe{this};
    dialogs::show(window,
                  this,
                  [safe, window, patternId](int result)
                  {
                      if (safe == nullptr || result != 1)
                          return;

                      const auto name = window->getTextEditorContents("name").trim();
                      static_cast<void>(safe->bus_.execute(
                          std::make_unique<domain::RenamePattern>(patternId, name.toStdString())));
                  });
}

void CanvasPanel::renameLane(domain::LaneId laneId)
{
    const auto index = state_.laneIndex(laneId);
    if (!index)
        return;
    const auto& lane = state_.lanes()[index.value()];

    auto* window = new juce::AlertWindow(tr("Renommer la ligne"), {}, juce::MessageBoxIconType::NoIcon, this);
    window->addTextEditor("name", laneLabel(lane, static_cast<int>(index.value())));
    window->addButton(tr("Renommer"), 1, juce::KeyPress(juce::KeyPress::returnKey));
    window->addButton(tr("Annuler"), 0, juce::KeyPress(juce::KeyPress::escapeKey));

    juce::Component::SafePointer<CanvasPanel> safe{this};
    dialogs::show(window,
                  this,
                  [safe, window, laneId](int result)
                  {
                      if (safe == nullptr || result != 1)
                          return;

                      const auto name = window->getTextEditorContents("name").trim();
                      static_cast<void>(safe->bus_.execute(
                          std::make_unique<domain::RenameLane>(laneId, name.toStdString())));
                  });
}

void CanvasPanel::showLaneMenu(int lane)
{
    if (lane < 0 || lane >= freeLaneCount())
        return;

    const auto laneId = state_.lanes()[static_cast<std::size_t>(lane)].id;

    // The pattern this line was made for, if it was: its verbs stay here.
    std::optional<domain::PatternId> owner;
    for (const auto& pattern : state_.patterns())
    {
        if (domain::ProjectState::laneOfPattern(pattern.id) == laneId)
            owner = pattern.id;
    }

    juce::PopupMenu menu;
    menu.addItem(renameLineItem, tr("Renommer la ligne…"));
    menu.addItem(insertLineItem, tr("Insérer une ligne au-dessus"));
    menu.addItem(removeLineItem, tr("Supprimer la ligne et ses blocs"));
    if (owner.has_value())
    {
        menu.addSeparator();
        menu.addItem(renameItem, tr("Renommer le pattern…"));
        menu.addItem(removeItem, tr("Supprimer le pattern"));
    }

    menu.showMenuAsync(
        juce::PopupMenu::Options{}.withTargetComponent(this).withMousePosition(),
        [this, laneId, lane, owner](int chosen)
        {
            if (chosen == renameLineItem)
                renameLane(laneId);
            else if (chosen == insertLineItem)
                static_cast<void>(bus_.execute(std::make_unique<domain::CreateLane>(
                    domain::LaneId::generate(), std::string{}, static_cast<std::size_t>(lane))));
            else if (chosen == removeLineItem)
                static_cast<void>(bus_.execute(std::make_unique<domain::RemoveLane>(laneId)));
            else if (chosen == renameItem && owner.has_value())
                renamePattern(*owner);
            else if (chosen == removeItem && owner.has_value())
                static_cast<void>(bus_.execute(std::make_unique<domain::RemovePattern>(*owner)));
        });
}

void CanvasPanel::mouseDownHere(const juce::MouseEvent& event)
{
    pointer_ = event.getPosition();
    grabKeyboardFocus();
    if (event.getNumberOfClicks() == 1)
        laidByClick_ = {};
    if (toolHint_.isNotEmpty() && event.getNumberOfClicks() == 1)
    {
        toolHint_.clear();
        repaint();
    }
    pageTurn_.reset();
    zoomGlide_.reset();

    const auto point = event.getPosition();
    const auto& mods = event.mods;

    // The middle button drags the view, wherever it is pressed.
    if (mods.isMiddleButtonDown())
    {
        pan_ = Pan{point, firstBeat(), firstLanePixel()};
        setMouseCursor(iconCursor(tokens_, Icon::grabbing, {8.4f, 8.0f}));
        return;
    }

    // The grip of the rows' height, before the ruler it ends.
    if (rowGripArea().contains(point))
    {
        if (const auto area = rollArea(); area.has_value() && !mods.isPopupMenu())
        {
            rowGrip_ = RowGrip{point.getY(), rollRow_, pitchAt(*area, rollMiddle(*area))};
            repaint(rowGripArea());
        }
        return;
    }

    if (stemsCancelArea().contains(point))
    {
        stems_.cancel();
        return;
    }

    if (humanizeMouseDown(point) || takeMouseDown(point) || arrangeMouseDown(point))
        return;

    if (toolsMouseDown(point))
        return;

    // The zone's pill first: it sits above the zone, on the ruler when the
    // zone starts on the first line.
    if (zonePill().contains(point))
    {
        openZonePrompt();
        return;
    }

    if (rulerMouseDown(event))
        return;

    if (tempoMouseDown(event) || automationMouseDown(event))
        return;

    // « + Nouvelle ligne », clicked: an empty line at the bottom.
    // Its words may lie over
    // its line's row, under an unfolded roll.
    if (!mods.isRightButtonDown() && freshLineArea().contains(point))
    {
        static_cast<void>(bus_.execute(std::make_unique<domain::CreateLane>(
            domain::LaneId::generate(), std::string{}, state_.lanes().size())));
        return;
    }

    // The velocities' top edge, pulled: before the notes and the keys it borders.
    if (!mods.isRightButtonDown())
        if (const auto edge = velocityEdge(); edge.has_value() && edge->contains(point))
        {
            velocityPull_ = VelocityPull{point.getY(), rollVelocityHeight()};
            return;
        }

    // A block's edge, then the cut, before the notes: at the scale of notes
    // the edges are the name strip's only, and the cut is the tool's.
    if (edgeMouseDown(event) || sliceMouseDown(event))
        return;

    if (canvasMouseDown(event))
        return;

    const auto lane = laneAtY(point.getY());

    if (headerArea().contains(point))
    {
        if (lane < 0 || lane >= freeLaneCount())
            return;

        // The light of the line, as FL's: a click silences it or gives it back, a right click
        // leaves it alone to play, and on the line already alone gives every line back.
        if (laneLedBounds(lane).contains(point))
        {
            const auto laneId = state_.lanes()[static_cast<std::size_t>(lane)].id;
            if (mods.isRightButtonDown())
                static_cast<void>(laneEditing::solo(bus_, state_, laneId));
            else
                static_cast<void>(laneEditing::toggleMuted(bus_, state_, laneId));
            return;
        }

        if (mods.isRightButtonDown())
        {
            showLaneMenu(lane);
            return;
        }

        // A key of the unfolded roll plays the channel, as long as it is held.
        if (const auto area = rollKeysAt(point); area.has_value())
        {
            heldKey_ = pitchAt(*area, point.getY());
            heldKeyBand_ = area;
            live_.playKey(*heldKey_, true);
            hoverKey_.reset();
            repaint(keysRepaintArea());
            return;
        }

        const auto laneId = state_.lanes()[static_cast<std::size_t>(lane)].id;

        // A line made for a pattern chooses it, as its lane does. Choosing
        // is not an edit: it goes to the Selection, and the rack, the piano
        // roll and pattern mode follow it from there.
        for (const auto& pattern : state_.patterns())
        {
            if (domain::ProjectState::laneOfPattern(pattern.id) == laneId)
                selection_.selectPattern(pattern.id);
        }

        // And the name can be dragged: the line moves, its blocks with it.
        laneDrag_ = LaneDrag{laneId, bus_.beginGesture(tr("déplacer une ligne")), false};
        return;
    }

    if (!gridArea().contains(point))
        return;

    // Alt + drag from the void draws the zone of generation, and the void of a roll is the void; on a
    // block, Alt frees it from the magnet.
    if (mods.isAltDown() && !mods.isRightButtonDown() &&
        (!itemAt(point).has_value() || spotAt(point).has_value()))
    {
        zoneStart_ = point;
        zone_ = zoneBetween(point, point);
        repaint();
        return;
    }

    const auto hit = itemAt(point);

    // The second click of a double-click on an empty line: the first laid
    // this block, the second leaves it where it is.
    if (hit.has_value() && event.getNumberOfClicks() > 1 && justLaidByClick() &&
        hit->id == laidByClick_.toString())
        return;

    if (hit.has_value())
    {
        if (mods.isCtrlDown())
        {
            // Added to the selection, or taken out of it.
            forgetHand();
            if (isSelected(*hit))
                selected_.erase(std::remove(selected_.begin(), selected_.end(), *hit), selected_.end());
            else
                selected_.push_back(*hit);
            pickedNotes_.clear();
            repaint();
            return;
        }

        if (mods.isRightButtonDown() && mods.isAltDown())
        {
            if (!hit->audio)
            {
                if (const auto placement = domain::PlacementId::parse(hit->id); placement)
                    showPatternBlockMenu(placement.value());
            }
            else if (const auto clip = domain::AudioClipId::parse(hit->id); clip)
                showAudioClipMenu(clip.value());
            return;
        }

        if (!isSelected(*hit))
        {
            selected_ = {*hit};
            handBlocks_ = selected_;
        }
        pickedNotes_.clear();

        if (mods.isRightButtonDown())
        {
            removeSelection();
            return;
        }

        if (!hit->audio)
        {
            const auto* placement = state_.findPlacement(domain::PlacementId::parse(hit->id).value());
            if (placement != nullptr)
                selection_.selectPattern(placement->patternId);
            brushAudio_ = {};
        }
        else if (const auto clip = domain::AudioClipId::parse(hit->id); clip)
        {
            brushAudio_ = clip.value();
        }
        repaint();

        Move move{};
        move.grabBeats = beatAtX(point.getX());
        move.grabLane = lane;
        move.copy = mods.isShiftDown();
        move_ = move;
        repaint();
        return;
    }

    if (mods.isCtrlDown() || (tool_ == Tool::select && !mods.isRightButtonDown()))
    {
        // At the scale of notes the band catches notes; above, blocks. The
        // two selections never live together. The selection tool draws it
        // without Ctrl.
        bandPicksNotes_ = notesGrabbable();
        forgetHand();
        bandStart_ = point;
        band_ = juce::Rectangle<int>{point, point};
        if (bandPicksNotes_)
            selected_.clear();
        else
            pickedNotes_.clear();
        if (!mods.isShiftDown())
        {
            selected_.clear();
            pickedNotes_.clear();
        }
        repaint();
        return;
    }

    // A choice, blocks or notes: the click lets it go and lays nothing, the next one lays, as
    // FL. Nor does the second click of a double-click: the first laid or let go.
    const auto letGo = choosing();
    selected_.clear();
    pickedNotes_.clear();

    // The cut lays nothing: on the empty grid it only lets the selection go.
    if (mods.isRightButtonDown() || lane < 0 || tool_ == Tool::slice || letGo ||
        event.getNumberOfClicks() > 1)
    {
        repaint();
        return;
    }

    // In the big window the pencil and the brush lay no block: a double-click in the
    // empty brings the roll back, whatever the tool, and its first click laid one that
    // the second then unfolded. The canvas of the page is as it was.
    if (inWindow_)
        return;
    placeAt(lane, snap(beatAtX(point.getX()), mods.isShiftDown()));
}

int CanvasPanel::rollKeysX() const
{
    return headerArea().getRight() - tokens_.integer("metric.canvas.rollKeys") / 2;
}

void CanvasPanel::mouseDrag(const juce::MouseEvent& event)
{
    pointer_ = event.getPosition();
    // From the first move of a drag to the button up (mouseUp, CanvasProof.cpp).
    if (!heldTimeline_.has_value())
        heldTimeline_ = timelineBeats();

    // A glide over the keyboard: the key left stops, the one reached plays.
    if (heldKey_.has_value() && heldKeyBand_.has_value())
    {
        if (const auto pitch = pitchAt(*heldKeyBand_, event.getPosition().getY()); pitch != *heldKey_)
        {
            live_.playKey(*heldKey_, false);
            heldKey_ = pitch;
            live_.playKey(pitch, true);
            repaint(keysRepaintArea());
        }
        return;
    }

    if (velocityPull_.has_value())
    {
        pullVelocity(event.getPosition().getY());
        return;
    }

    if (rowGrip_.has_value())
    {
        gripRollRow(rowGrip_->startRow + (rowGrip_->startY - event.getPosition().getY()) /
                                             tokens_.integer("metric.canvas.rollGripDrag"));
        return;
    }

    if (pan_.has_value())
    {
        const auto delta = event.getPosition() - pan_->start;
        handHoldsView_ = true;
        setFirstLanePixel(pan_->firstLanePixel - delta.getY());
        setView(pan_->firstBeat - static_cast<double>(delta.getX()) / beatWidth(), zoom_);
        return;
    }

    if (rulerMouseDrag(event) || edgeMouseDrag(event))
        return;

    if (tempoMouseDrag(event) || automationMouseDrag(event) || canvasMouseDrag(event))
        return;

    if (blockStroke_.has_value())
    {
        // A hand that trembles while it clicks is not a drag, however long it
        // holds: the stroke only grows once the pointer has moved a few pixels
        // from where it was pressed. The pencil does not
        // paint: held, the one block it lays slides with the hand, as in FL.
        const auto held = event.getDistanceFromDragStart() < tokens_.integer("metric.canvas.dragStart");
        const auto first = blockStroke_->starts.front();
        const auto under = beatAtX(event.getPosition().getX());
        auto starts = tool_ == Tool::paint
                          ? stepBrush::blockStarts(first, blockStroke_->length, held ? first : under)
                          : std::vector<double>{held ? blockStroke_->pressedBeats
                                                     : snap(under, event.mods.isShiftDown())};
        if (starts != blockStroke_->starts)
        {
            blockStroke_->starts = std::move(starts);
            repaint();
        }
        return;
    }

    if (band_.has_value())
    {
        // The band as it was and as it is, with its outline: not the grid.
        const auto before = *band_;
        band_ = juce::Rectangle<int>{bandStart_, event.getPosition()}.getIntersection(gridArea());
        repaint(before.getUnion(*band_).expanded(tokens_.integer("stroke.hairline")));
        return;
    }

    if (zoneStart_.has_value())
    {
        if (auto drawn = zoneBetween(*zoneStart_, event.getPosition()); drawn.has_value())
            zone_ = drawn;
        repaint();
        return;
    }

    if (laneDrag_.has_value())
    {
        // Within the lines: the fresh one and the automation lanes are not
        // places a line can go.
        const auto grid = gridArea();
        const auto y = event.getPosition().getY();
        const auto raw = laneAtContentY(y - grid.getY() + firstLanePixel());
        const auto target = std::clamp(y < grid.getY() ? 0 : raw, 0, std::max(0, freeLaneCount() - 1));
        const auto current = state_.laneIndex(laneDrag_->id);
        if (current && static_cast<int>(current.value()) != target)
        {
            domain::ExecuteOptions options{};
            options.gesture = laneDrag_->gesture;
            if (bus_.execute(
                        std::make_unique<domain::MoveLane>(laneDrag_->id, static_cast<std::size_t>(target)),
                        options)
                    .ok())
                laneDrag_->moved = true;
        }
        return;
    }

    if (!move_.has_value())
        return;

    // From line to line as well: the lane under the pointer, relative to the
    // one grabbed. Past the lines, the fresh one.
    const auto overLane = laneAtY(event.getPosition().getY());
    const auto laneOffset =
        overLane >= 0 ? std::min(overLane, freeLaneCount()) - move_->grabLane : move_->laneOffset;

    // The move snaps as a whole, by the magnet (by the beat with Shift, not at all with Alt): the
    // blocks keep their places relative to each other.
    const auto raw = beatAtX(event.getPosition().getX()) - move_->grabBeats;
    const auto offset = magnet::nearestTo(raw, blockStep(event.mods));

    if (laneOffset == move_->laneOffset && offset == move_->offsetBeats)
        return;

    // Where the blocks were drawn and where they are drawn now; the lines and
    // the other blocks around are left as they are.
    const auto before = movingArea();
    move_->laneOffset = laneOffset;
    move_->offsetBeats = offset;
    repaint(before.getUnion(movingArea()));
}

juce::Rectangle<int> CanvasPanel::movingArea() const
{
    juce::Rectangle<int> area;
    if (!move_.has_value())
        return area;

    // The outline of a selected block is two hairlines wide, on its edge.
    const auto outline = tokens_.integer("stroke.hairline") * 2;
    for (const auto& block : content().blocks)
    {
        if (!isSelected(block.item))
            continue;
        const auto drawn = blockBounds(block, move_->offsetBeats, move_->laneOffset).expanded(outline);
        area = area.isEmpty() ? drawn : area.getUnion(drawn);
    }
    return area.getIntersection(gridArea());
}

void CanvasPanel::mouseUpHere(const juce::MouseEvent& event)
{
    if (heldKey_.has_value())
    {
        live_.playKey(*heldKey_, false);
        heldKey_.reset();
        heldKeyBand_.reset();
        // Let go over a key, it is the one named again.
        updateHoverKey(event.getPosition());
        repaint(keysRepaintArea());
        return;
    }

    if (velocityPull_.has_value())
    {
        velocityPull_.reset();
        scaleHost_.setVelocityHeight(velocityHeight_);
        return;
    }

    if (rowGrip_.has_value())
    {
        rowGrip_.reset();
        scaleHost_.setRowHeight(rollRow_);
        repaint(rowGripArea());
        return;
    }

    if (pan_.has_value())
    {
        pan_.reset();
        setMouseCursor(juce::MouseCursor::NormalCursor);
        return;
    }

    if (rulerMouseUp() || edgeMouseUp())
        return;

    if (tempoMouseUp() || automationMouseUp() || canvasMouseUp())
        return;

    if (blockStroke_.has_value())
    {
        commitBlockStroke();
        return;
    }

    if (zoneStart_.has_value())
    {
        zoneStart_.reset();
        return;
    }

    if (laneDrag_.has_value())
    {
        static_cast<void>(bus_.endGesture(laneDrag_->gesture));
        // A click on a line's name, not a drag: its block in sight opens, on
        // its one channel, else the first with notes.
        const auto clicked = !laneDrag_->moved ? blockToOpen(laneDrag_->id) : std::nullopt;
        const auto only = clicked.has_value() ? onlyChannelOf(laneDrag_->id) : std::nullopt;
        laneDrag_.reset();
        // Once the double-click's delay is over: a double-click renames the
        // line, and the view must not move under its second click.
        if (clicked.has_value() && event.getNumberOfClicks() == 1)
        {
            const auto asked = ++laneClicks_;
            juce::Component::SafePointer<CanvasPanel> safe{this};
            juce::Timer::callAfterDelay(juce::MouseEvent::getDoubleClickTimeout(),
                                        [safe, asked, block = *clicked, only]
                                        {
                                            if (safe != nullptr && safe->laneClicks_ == asked)
                                                static_cast<void>(safe->openBlock(block, only));
                                        });
        }
        return;
    }

    if (band_.has_value())
    {
        const auto area = *band_;
        band_.reset();

        if (bandPicksNotes_)
        {
            selected_.clear();
            pickNotesIn(area);
            repaint();
            return;
        }

        for (const auto& block : content().blocks)
        {
            if (blockBounds(block, 0.0, 0).intersects(area) && !isSelected(block.item))
                selected_.push_back(block.item);
        }
        repaint();
        return;
    }

    if (!move_.has_value())
        return;

    const auto offset = move_->offsetBeats;
    const auto lines = move_->laneOffset;
    const auto copy = move_->copy;
    move_.reset();
    moveSelection(offset, lines, copy);
    repaint();
}

void CanvasPanel::mouseDoubleClick(const juce::MouseEvent& event)
{
    if (tempoDoubleClick(event.getPosition()) || automationDoubleClick(event.getPosition()) ||
        canvasDoubleClick(event.getPosition()))
        return;

    if (!headerArea().contains(event.getPosition()))
        return;
    if (rollKeysAt(event.getPosition()).has_value())
        return; // two clicks on a key play it twice, they rename nothing

    const auto lane = laneAtY(event.getPosition().getY());
    if (laneLedBounds(lane).contains(event.getPosition()))
        return; // two clicks on the light flip it twice, they rename nothing

    ++laneClicks_; // the notes its first click asked for are not shown
    if (lane >= 0 && lane < freeLaneCount())
        renameLane(state_.lanes()[static_cast<std::size_t>(lane)].id);
}

bool CanvasPanel::keyPressedHere(const juce::KeyPress& key)
{
    const auto ctrl = juce::ModifierKeys::ctrlModifier;

    // A zone is a door, not a choice: Delete forgets it as Escape does and takes nothing away, neither
    // the block chosen nor the notes. Here and not in zoneKey,
    // which the prompt asks first: in the prompt, these keys are its letters.
    const auto erases = key == juce::KeyPress{juce::KeyPress::deleteKey} ||
                        key == juce::KeyPress{juce::KeyPress::backspaceKey};
    const auto forZone = erases && zone_.has_value() ? juce::KeyPress{juce::KeyPress::escapeKey} : key;

    if (bandGenKey(key) || zoneKey(forZone) || canvasKey(key) || frameKey(key) || toolKey(key))
        return true;

    if (key == juce::KeyPress{'c', ctrl, 0})
    {
        if (!selected_.empty())
            lastCopyWasNotes_ = false;
        copySelection();
        return true;
    }

    // Ctrl+X: the chosen blocks copied, then retired (as FL).
    if (key == juce::KeyPress{'x', ctrl, 0})
    {
        if (!selected_.empty())
        {
            lastCopyWasNotes_ = false;
            copySelection();
            removeSelection();
        }
        return true;
    }

    if (key == juce::KeyPress{'v', ctrl, 0})
    {
        // At the playhead, on its bar: where the song is being listened to.
        // While playing, the engine's clock says where that is; stopped, the
        // domain does — the ruler, Stop and the copilot all set it there, and
        // the engine only follows.
        const auto position = clock_.isPlaying() ? clock_.positionBeats() : state_.transport().positionBeats;
        // Not under the mouse: no half pixel (snap's), the bar the playhead is in.
        pasteAt(std::max(0.0, magnet::floorTo(position, canvasStep())));
        return true;
    }

    if (key == juce::KeyPress{'b', ctrl, 0})
    {
        duplicateSelection();
        return true;
    }

    if (key == juce::KeyPress{juce::KeyPress::deleteKey} ||
        key == juce::KeyPress{juce::KeyPress::backspaceKey})
    {
        removeSelection();
        return true;
    }

    return false;
}

// --- the stem separator ---------------------------------------------------------

void CanvasPanel::showAudioClipMenu(domain::AudioClipId clip)
{
    // One item, the best model (HTDemucs; Spleeter in the light mode).
    constexpr int separateItem = 1;
    const auto busy =
        stems_.stage() == StemHost::Stage::separating || stems_.stage() == StemHost::Stage::installing;

    juce::PopupMenu menu;
    menu.addItem(separateItem, tr("Séparer en stems"), !busy);

    // « En faire des notes »: a stem Proof laid says its role, any other clip is asked it.
    using domain::transcription::Role;
    constexpr int notesItem = 10; // + the role
    const auto* found = state_.findAudioClip(clip);
    const juce::String said = tr("En faire des notes");
    if (const auto stem =
            found != nullptr ? domain::transcription::roleOfStem(found->sample.name) : std::nullopt)
        menu.addItem(notesItem + static_cast<int>(*stem), said, !busy);
    else
    {
        juce::PopupMenu roles;
        roles.addItem(notesItem + static_cast<int>(Role::melody), tr("Une mélodie"), !busy);
        roles.addItem(notesItem + static_cast<int>(Role::bass), tr("Une basse"), !busy);
        roles.addItem(notesItem + static_cast<int>(Role::drums), tr("Une batterie"), !busy);
        menu.addSubMenu(said, roles, !busy);
    }

    juce::Component::SafePointer<CanvasPanel> safe{this};
    menu.showMenuAsync(juce::PopupMenu::Options{}.withMousePosition(),
                       [safe, clip](int chosen)
                       {
                           if (safe == nullptr)
                               return;
                           if (chosen == separateItem)
                               safe->stems_.separate(clip, StemHost::Quality::best);
                           else if (chosen >= notesItem &&
                                    chosen <= notesItem + static_cast<int>(Role::drums))
                               safe->stems_.transcribe(clip, static_cast<Role>(chosen - notesItem));
                       });
}

void CanvasPanel::showPatternBlockMenu(domain::PlacementId placement)
{
    constexpr int uniqueItem = 1;
    constexpr int repeatItem = 2;
    constexpr int humanizeItem = 3;
    const auto* block = state_.findPlacement(placement);
    juce::PopupMenu menu;
    menu.addItem(uniqueItem, tr("Rendre unique"));
    // « Humaniser avec Proof »: the notes picked, wherever they are.
    {
        juce::PopupMenu::Item humanize{tr("Humaniser les notes choisies")};
        humanize.itemID = humanizeItem;
        humanize.isEnabled = !pickedNotes_.empty();
        humanize.shortcutKeyDescription = "Ctrl+H"; // at the right of the line
        menu.addItem(std::move(humanize));
    }
    // The explicit gesture: a block stretched past its
    // pattern repeats it only when asked.
    menu.addItem(repeatItem,
                 tr("Répéter le pattern dans le bloc"),
                 block != nullptr,
                 block != nullptr && block->repeats);
    // Its notes out of Proof: the pattern from its start, a track per channel.
    constexpr int midiItem = 4;
    menu.addItem(midiItem, tr("Exporter ce pattern en MIDI…"), block != nullptr && midiExporter() != nullptr);

    juce::Component::SafePointer<CanvasPanel> safe{this};
    menu.showMenuAsync(
        juce::PopupMenu::Options{}.withMousePosition(),
        [safe, placement](int chosen)
        {
            if (safe == nullptr)
                return;
            if (chosen == midiItem)
            {
                if (const auto* now = safe->state_.findPlacement(placement); now != nullptr && midiExporter())
                    midiExporter()(now->patternId);
            }
            else if (chosen == uniqueItem)
                safe->makeBlockUnique(placement);
            else if (chosen == humanizeItem)
                safe->startHumanize();
            else if (chosen == repeatItem)
                if (const auto* now = safe->state_.findPlacement(placement); now != nullptr)
                    static_cast<void>(safe->bus_.execute(
                        std::make_unique<domain::SetPlacementRepeat>(placement, !now->repeats)));
        });
}

void CanvasPanel::makeBlockUnique(domain::PlacementId placement)
{
    const auto* block = state_.findPlacement(placement);
    const auto* pattern = block != nullptr ? state_.findPattern(block->patternId) : nullptr;
    if (pattern == nullptr)
        return;

    auto copy =
        patternCopy::makeUnique(state_, placement, domain::freePatternName(domain::shownNames(state_)));
    domain::GroupOptions group{};
    group.label = tr("rendre un bloc unique");
    if (!copy.commands.empty() && bus_.executeGroup(std::move(copy.commands), group).ok())
        selection_.selectPattern(copy.patternId);
}

juce::Rectangle<int> CanvasPanel::stemsArea() const
{
    if (stems_.stage() == StemHost::Stage::idle)
        return {};
    return headerZone();
}

juce::Rectangle<int> CanvasPanel::stemsCancelArea() const
{
    const auto stage = stems_.stage();
    // A trial of « Humaniser » has the decision area: « Garder » and « Refuser » there, not « Annuler ».
    if ((stage != StemHost::Stage::separating && stage != StemHost::Stage::installing) ||
        humanize_.has_value())
        return {};
    return decisionArea();
}

void CanvasPanel::paintStems(juce::Graphics& g) const
{
    // « Annuler » keeps its place; the progress, left of it, yields to the roll's bar.
    const auto cancel = stemsCancelArea();
    if (!cancel.isEmpty())
    {
        g.setColour(tokens_.colour("color.text.secondary"));
        g.setFont(lookAndFeel_.typography().sans("font.size.caption", "font.weight.regular"));
        g.drawText(tr("Annuler"), cancel, juce::Justification::centred, false);
    }

    auto area = stemsArea();
    if (area.isEmpty())
        return;

    const auto failed = stems_.stage() == StemHost::Stage::failed;
    g.setColour(tokens_.colour("color.surface.sunken"));
    g.fillRect(area);
    if (!failed)
    {
        g.setColour(tokens_.colour("color.state.selected"));
        g.fillRect(
            area.withWidth(static_cast<int>(area.getWidth() * std::clamp(stems_.progress(), 0.0, 1.0))));
    }
    g.setColour(tokens_.colour(failed ? "color.accent.danger" : "color.text.primary"));
    g.setFont(lookAndFeel_.typography().sans("font.size.caption", "font.weight.regular"));
    g.drawText(juce::String::fromUTF8(stems_.status().c_str()),
               area.reduced(tokens_.integer("space.xs"), 0),
               juce::Justification::centredLeft,
               true);
}

// --- a channel's notes -----------------------------------------------------------

std::optional<domain::TrackId> CanvasPanel::onlyChannelOf(domain::LaneId lane) const
{
    std::vector<domain::TrackId> tracks;
    const auto add = [&tracks](const domain::Pattern& pattern)
    {
        for (const auto& clip : pattern.clips)
            if (std::find(tracks.begin(), tracks.end(), clip.trackId) == tracks.end())
                tracks.push_back(clip.trackId);
    };
    for (const auto& placement : state_.arrangement())
    {
        const auto on = placement.laneId.isNil() ? domain::ProjectState::laneOfPattern(placement.patternId)
                                                 : placement.laneId;
        if (on == lane)
            if (const auto* pattern = state_.findPattern(placement.patternId); pattern != nullptr)
                add(*pattern);
    }
    for (const auto& pattern : state_.patterns())
        if (domain::ProjectState::laneOfPattern(pattern.id) == lane)
            add(pattern);
    return tracks.size() == 1 ? std::optional{tracks.front()} : std::nullopt;
}

std::optional<domain::PlacementId> CanvasPanel::blockToOpen(domain::LaneId lane) const
{
    // The line's block in sight with notes; else its first with notes; else its first.
    const auto viewFrom = firstBeat();
    const auto viewTo = viewFrom + gridArea().getWidth() / std::max(beatWidth(), 1e-9);
    const domain::Placement* inSight = nullptr;
    const domain::Placement* firstWithNotes = nullptr;
    const domain::Placement* first = nullptr;
    for (const auto& placement : state_.arrangement())
    {
        const auto on = placement.laneId.isNil() ? domain::ProjectState::laneOfPattern(placement.patternId)
                                                 : placement.laneId;
        const auto* pattern = on == lane ? state_.findPattern(placement.patternId) : nullptr;
        if (pattern == nullptr)
            continue;
        const auto earlier = [&placement](const domain::Placement* other)
        { return other == nullptr || placement.startBeats < other->startBeats; };
        if (earlier(first))
            first = &placement;
        const auto notes = std::any_of(pattern->clips.begin(),
                                       pattern->clips.end(),
                                       [](const domain::Clip& clip) { return !clip.notes.empty(); });
        if (!notes)
            continue;
        if (earlier(firstWithNotes))
            firstWithNotes = &placement;
        const auto end = placement.startBeats + state_.playedLength(placement);
        if (end > viewFrom && placement.startBeats < viewTo && earlier(inSight))
            inSight = &placement;
    }
    const auto* chosen = inSight != nullptr ? inSight : (firstWithNotes != nullptr ? firstWithNotes : first);
    return chosen != nullptr ? std::optional{chosen->id} : std::nullopt;
}

void CanvasPanel::showChannelNotes(domain::TrackId track)
{
    // The chosen pattern when it plays the channel and is laid; else the
    // first that does.
    const auto laid = [this, track](const domain::Pattern* pattern)
    {
        return pattern != nullptr && pattern->findClipForTrack(track) != nullptr &&
               !state_.placementsOf(pattern->id).empty();
    };
    const auto* pattern = state_.findPattern(selection_.pattern());
    if (!laid(pattern))
    {
        pattern = nullptr;
        for (const auto& candidate : state_.patterns())
        {
            if (laid(&candidate))
            {
                pattern = &candidate;
                break;
            }
        }
    }
    if (pattern == nullptr)
        return;
    const auto blocks = state_.placementsOf(pattern->id);
    const auto* first = *std::min_element(blocks.begin(),
                                          blocks.end(),
                                          [](const domain::Placement* a, const domain::Placement* b)
                                          { return a->startBeats < b->startBeats; });
    // A sampler's steps are written in its band: nothing to unfold.
    const auto* channel = state_.findTrack(track);
    if (channel == nullptr || channel->sample.has_value())
        frameBlock(first->id);
    else
        static_cast<void>(openBlock(first->id, track));
}

// --- arranging like the reference -------------------------------------------------

juce::Rectangle<int> CanvasPanel::arrangeArea() const
{
    if (stems_.stage() != StemHost::Stage::idle ||
        (!direction_.arrangementPending() && referenceSections_.empty() && arrangeSaid_.empty()))
        return {};
    return headerZone();
}

juce::Rectangle<int> CanvasPanel::arrangeButton() const
{
    return direction_.arrangementPending() || referenceSections_.empty() ? juce::Rectangle<int>{}
                                                                         : arrangeArea();
}

juce::Rectangle<int> CanvasPanel::arrangeRefuseButton() const
{
    if (!direction_.arrangementPending())
        return {};
    return decisionArea().removeFromRight(tokens_.integer("metric.playlist.headerWidth") / 2);
}

juce::Rectangle<int> CanvasPanel::arrangeKeepButton() const
{
    if (!direction_.arrangementPending())
        return {};
    return decisionArea().removeFromLeft(tokens_.integer("metric.playlist.headerWidth") / 2);
}

void CanvasPanel::paintArrange(juce::Graphics& g) const
{
    auto area = arrangeArea();
    const auto font = lookAndFeel_.typography().sans("font.size.caption", "font.weight.regular");
    g.setFont(font);
    // « Garder » and « Refuser » keep their place whatever the room: a decision
    // is not made to wait for the roll to fold; the sentence beside them yields.
    if (direction_.arrangementPending() && stems_.stage() == StemHost::Stage::idle)
    {
        for (const auto& [button, text] :
             {std::pair{arrangeKeepButton(), tr("Garder")}, std::pair{arrangeRefuseButton(), tr("Refuser")}})
        {
            g.setColour(tokens_.colour("color.text.primary"));
            g.drawText(text, button, juce::Justification::centred, false);
        }
        if (area.isEmpty())
            return;
        g.setColour(tokens_.colour("color.state.selected"));
        g.fillRect(area);
        g.setColour(tokens_.colour("color.text.primary"));
        const auto count = direction_.arrangementSaid().size();
        g.drawText(tr("Arrangement de la référence : {1}{1<2| section| sections}", static_cast<int>(count)),
                   area.reduced(tokens_.integer("space.xs"), 0),
                   juce::Justification::centredLeft,
                   true);
        return;
    }
    if (area.isEmpty())
        return;
    if (const auto button = arrangeButton(); !button.isEmpty())
    {
        // The last refusal said until the next ask, the button beside it.
        g.setColour(tokens_.colour("color.surface.sunken"));
        g.fillRect(button);
        g.setColour(tokens_.colour(arrangeSaid_.empty() ? "color.text.primary" : "color.text.secondary"));
        g.drawText(arrangeSaid_.empty() ? tr("Arranger comme la référence")
                                        : juce::String::fromUTF8(arrangeSaid_.c_str()),
                   button.reduced(tokens_.integer("space.xs"), 0),
                   juce::Justification::centredLeft,
                   true);
        return;
    }
    if (!direction_.arrangementPending())
    {
        g.setColour(tokens_.colour("color.text.secondary"));
        g.drawText(
            juce::String::fromUTF8(arrangeSaid_.c_str()), area, juce::Justification::centredLeft, true);
        return;
    }
}

bool CanvasPanel::arrangeMouseDown(juce::Point<int> point)
{
    if (humanize_.has_value())
        return false;
    if (arrangeButton().contains(point))
    {
        arrangeSaid_ = direction_.arrange();
        repaint(getLocalBounds().removeFromTop(toolRowHeight()));
        return true;
    }
    if (arrangeKeepButton().contains(point))
    {
        direction_.keepArrangement();
        return true;
    }
    if (arrangeRefuseButton().contains(point))
    {
        arrangeSaid_ = direction_.refuseArrangement();
        repaint(getLocalBounds().removeFromTop(toolRowHeight()));
        return true;
    }
    return false;
}

// --- dropping samples ---------------------------------------------------------

bool CanvasPanel::isInterestedInDragSource(const SourceDetails& details)
{
    return sampleFrom(details).has_value();
}

void CanvasPanel::itemDropped(const SourceDetails& details)
{
    endDepartures();
    if (const auto file = sampleFrom(details); file.has_value())
        dropSample(*file, details.localPosition);
}

bool CanvasPanel::isInterestedInFileDrag(const juce::StringArray& files)
{
    return std::any_of(files.begin(),
                       files.end(),
                       [](const juce::String& path)
                       {
                           const juce::File file{path};
                           return SampleHost::isSampleFile(file) || isMidiFile(file);
                       });
}

void CanvasPanel::setMidiReader(MidiReader reader)
{
    midiReader() = std::move(reader);
}

void CanvasPanel::setMidiExporter(MidiExporter exporter)
{
    midiExporter() = std::move(exporter);
}

void CanvasPanel::filesDropped(const juce::StringArray& files, int x, int y)
{
    for (const auto& path : files)
    {
        const juce::File file{path};
        if (isMidiFile(file))
        {
            if (departuresShown())
                endDepartures(); // a drop is a first gesture
            dropMidi(file, {x, y});
            return;
        }
        if (SampleHost::isSampleFile(file))
        {
            // On the empty canvas, what is dropped is a song to start from;
            // a one-shot is a sample, as anywhere.
            const auto shown = departuresShown();
            const auto seconds = shown ? samples_.secondsOf(file) : std::nullopt;
            if (shown && (!seconds || *seconds >= shortestSongSeconds))
                departFromSong(file);
            else
            {
                if (shown)
                    endDepartures(); // a drop is a first gesture
                dropSample(file, {x, y});
            }
            return;
        }
    }
}

// The three departures (CanvasDepartures.cpp), laid here: a panel lays its children.
void CanvasPanel::updateDepartures()
{
    const auto shown = departuresShown();
    auto area = departuresArea();
    const auto gap = departuresGap();
    const auto folded = departuresFolded();
    // The title and the drop line, one row each; folded, the title alone.
    const auto row = tokens_.integer("metric.history.rowHeight");
    area.removeFromTop((folded ? row : row + row) + gap);
    // « Ton premier beat » first: the last one a page laid over the canvas would hide.
    // « Fais-moi un beat » under it. Folded, two to a row.
    using Row = std::vector<int>;
    const std::vector<Row> rows =
        folded ? std::vector<Row>{{3, 0}, {4}, {1, 2}} : std::vector<Row>{{3}, {4}, {0}, {1}, {2}};
    for (const auto& each : rows)
    {
        auto line = area.removeFromTop(tokens_.integer("metric.plugin.slotHeight"));
        const auto width =
            (line.getWidth() - gap * (static_cast<int>(each.size()) - 1)) / static_cast<int>(each.size());
        for (const auto which : each)
        {
            auto& button = departures_[static_cast<std::size_t>(which)];
            button.setVisible(shown);
            auto cell = line.removeFromLeft(width);
            line.removeFromLeft(gap);
            if (which == 4) // its sentence beside it
            {
                beatField_.setVisible(shown);
                button.setBounds(cell.removeFromRight(button.getBestWidthForHeight(cell.getHeight())));
                cell.removeFromRight(tokens_.integer("space.sm"));
                beatField_.setBounds(cell);
            }
            else
                button.setBounds(cell);
        }
        area.removeFromTop(gap);
    }
    openProject_.setVisible(shown);
    openProject_.setBounds(area.removeFromTop(tokens_.integer("metric.history.rowHeight")));
}

} // namespace daw::ui
