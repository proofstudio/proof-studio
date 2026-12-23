// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/ui/panels/FluxPanel.h"

#include "daw/domain/Numbers.h"
#include "daw/domain/Tr.h"
#include "daw/domain/commands/MixCommands.h"
#include "daw/domain/commands/PluginCommands.h"
#include "daw/domain/commands/SetTrackVolume.h"
#include "daw/domain/commands/TrackCommands.h"
#include "daw/domain/flux/Picture.h"
#include "daw/domain/project/InternalEffects.h"
#include "daw/ui/EffectPickerView.h"
#include "daw/ui/model/KnobTurn.h"
#include "daw/ui/model/VolumeScale.h"

#include <algorithm>
#include <cmath>

namespace daw::ui
{
namespace
{

using domain::flux::LinkKind;
using domain::flux::Node;
using domain::flux::NodeKind;
using domain::flux::StateKind;

juce::String text(const std::string& value)
{
    return juce::String::fromUTF8(value.c_str());
}

// A send drawn in the graph starts where the mixer's does.
constexpr double firstSendDb = -12.0;

constexpr int noneItem = 1;
constexpr int newBusItem = 2;
constexpr int firstInternalItem = 100;
constexpr int firstInstalledItem = 1000;

} // namespace

FluxPanel::FluxPanel(const PanelContext& context)
    : tokens_(context.tokens)
    , lookAndFeel_(context.lookAndFeel)
    , bus_(context.bus)
    , state_(context.state)
    , project_(context.project)
    , mix_(context.mix)
    , buses_(context.buses)
    , plugins_(context.plugins)
    , flux_(context.flux)
    , selection_(context.selection)
    , titled_(context.titled)
{
    setOpaque(true);
    setWantsKeyboardFocus(true);
    fluxRequests_ = selection_.fluxRequests();
    selection_.addChangeListener(this);
    newBus_.setButtonText(tr("＋ Nouvel insert"));
    newBus_.setWantsKeyboardFocus(false);
    newBus_.onClick = [this] { static_cast<void>(addBus()); };
    // In the Mixer, its header has the button, for both views.
    newBus_.setVisible(!titled_);
    addChildComponent(newBus_);
    project_.addChangeListener(this);
    mix_.addChangeListener(this);
    buses_.addChangeListener(this);
    projectRead_ = project_.revision();
    rebuild();
}

FluxPanel::~FluxPanel()
{
    selection_.removeChangeListener(this);
    project_.removeChangeListener(this);
    mix_.removeChangeListener(this);
    buses_.removeChangeListener(this);
    listenAt({});
    disarm();
}

void FluxPanel::changeListenerCallback(juce::ChangeBroadcaster* source)
{
    if (source == &selection_)
    {
        if (selection_.fluxRequests() != fluxRequests_)
        {
            fluxRequests_ = selection_.fluxRequests();
            focusStrip(selection_.fluxStrip());
        }
        return;
    }
    if (source == &project_ || source == &mix_ || source == &buses_)
    {
        // Notes change nothing in the graph (369 ms of a hidden flux
        // under 2 000 notes, on a project of 129 strips). Hidden, it is still
        // made again: a proposal is read from it while its card covers it.
        if (source == &project_)
        {
            // A message with no command behind it (a plugin's host that stopped) is read.
            const auto notesOnly =
                project_.revision() != projectRead_ && project_.onlyNotesSince(projectRead_);
            projectRead_ = project_.revision();
            if (notesOnly)
                return;
        }
        rebuild();
        repaint();
    }
}

void FluxPanel::rebuild()
{
    const auto isInstrument = [this](const domain::PluginRef& ref) { return plugins_.isInstrument(ref); };
    const auto* proposed = proposedState();
    const bool wasProposal = std::exchange(proposal_, proposed != nullptr);
    full_ = domain::flux::graphOf(proposed != nullptr ? *proposed : state_, isInstrument);
    graph_ = compact_ ? domain::flux::compactOf(full_) : full_;
    if (proposal_ != wasProposal)
    {
        shown_.clear();
        if (proposal_)
            listenAt({});
    }
    markProposal();
    if (!selected_.empty() && graph_.find(selected_) == nullptr)
        selected_.clear();

    // The place listened to may have been made again by the projection, or
    // be gone: told again, or the song given back.
    if (!listened_.empty())
        listenAt(graph_.find(listened_) != nullptr ? listened_ : std::string{});
    shown_.erase(std::remove_if(shown_.begin(),
                                shown_.end(),
                                [this](const Shown& shown) { return full_.find(shown.node) == nullptr; }),
                 shown_.end());
}

// What the proposal adds and changes, against the graph of the project now,
// and the sentences of its changes, on the node each one moves: a level or a
// pan on the fader, a setting on the DAW's equaliser or compressor.
const domain::ProjectState* FluxPanel::proposedState() const
{
    if (mix_.stage() == MixHost::Stage::ready && mix_.proposedState() != nullptr)
        return mix_.proposedState();
    if (buses_.stage() == BusHost::Stage::tried)
        return buses_.proposedState();
    return nullptr;
}

void FluxPanel::markProposal()
{
    added_.clear();
    changed_.clear();
    sentences_.clear();
    const auto* proposed = proposedState();
    if (!proposal_ || proposed == nullptr)
        return;
    const bool fromMix = proposed == mix_.proposedState();
    const auto* proposal = fromMix ? mix_.proposal() : nullptr;

    const auto live = domain::flux::graphOf(
        state_, [this](const domain::PluginRef& ref) { return plugins_.isInstrument(ref); });
    for (const auto& node : graph_.nodes)
    {
        const auto* before = live.find(node.id);
        if (before == nullptr)
            added_.push_back(node.id);
        else if (node.kind == NodeKind::fader && node.label != before->label)
            changed_.push_back(node.id);
        else if (node.kind == NodeKind::effect)
        {
            const auto* was = state_.findPlugin(node.plugin);
            const auto* will = proposed->findPlugin(node.plugin);
            if (was != nullptr && will != nullptr && !(*was == *will))
                changed_.push_back(node.id);
        }
    }

    // A bus: what the dry run said, on the sum of the bus it adds.
    if (!fromMix)
        if (const auto* result = buses_.result(); result != nullptr)
            for (const auto& node : added_)
                if (const auto* added = graph_.find(node);
                    added != nullptr && added->kind == NodeKind::state && added->state == StateKind::sum)
                {
                    for (const auto& said : result->said)
                        sentences_.emplace_back(node, said);
                    break;
                }

    for (const auto& change : proposal != nullptr ? proposal->changes : std::vector<domain::mix::Change>{})
    {
        std::string node = domain::flux::faderNode(change.track);
        if (change.kind == domain::mix::Change::Kind::equaliser ||
            change.kind == domain::mix::Change::Kind::compressor)
        {
            const auto identifier = change.kind == domain::mix::Change::Kind::equaliser
                                        ? domain::internal::equaliser
                                        : domain::internal::compressor;
            // On the strip, or on the insert a
            // channel goes to, where the mix puts its effects.
            if (const auto* strip = proposed->findStrip(change.track); strip != nullptr)
                for (const auto* where :
                     {strip, proposed->isBus(strip->output) ? proposed->findStrip(strip->output) : nullptr})
                    if (where != nullptr)
                        for (const auto& plugin : where->plugins)
                            if (plugin.ref.format == domain::PluginRef::internalFormat &&
                                plugin.ref.identifier == identifier)
                                node = domain::flux::effectNode(plugin.id);
        }
        sentences_.emplace_back(node, change.sentence);
    }

    // The sound of each state, as the copy heard it: drawn as it is.
    shown_.clear();
    for (const auto& node : graph_.nodes)
        if (const auto place = placeOf(node); place)
        {
            // A still picture: its level is the whole window's, not its end's,
            // which may fall past the song.
            auto samples = fromMix ? mix_.proposedSound(*place) : buses_.proposedSound(*place);
            const auto level = domain::flux::peakDbOf(samples.data(), samples.size());
            shown_.push_back(Shown{node.id, std::move(samples), level});
        }
}

std::vector<std::string> FluxPanel::sentencesAt(const std::string& node) const
{
    std::vector<std::string> said;
    for (const auto& [at, sentence] : sentences_)
        if (at == node)
            said.push_back(sentence);
    return said;
}

// --- geometry -----------------------------------------------------------------

juce::Rectangle<int> FluxPanel::graphArea() const
{
    auto area = getLocalBounds();
    if (!titled_)
        area.removeFromTop(tokens_.integer("metric.panel.headerHeight"));
    if (!selected_.empty())
        area.removeFromBottom(tokens_.integer("metric.flux.detailHeight"));
    return area;
}

juce::Rectangle<int> FluxPanel::detailArea() const
{
    if (selected_.empty())
        return {};
    return getLocalBounds().removeFromBottom(tokens_.integer("metric.flux.detailHeight"));
}

juce::Point<float> FluxPanel::toScreen(juce::Point<float> graphPoint) const
{
    const auto area = graphArea().toFloat();
    return area.getTopLeft() + (graphPoint - origin_) * zoom_;
}

juce::Rectangle<float> FluxPanel::rawBoundsOf(const Node& node) const
{
    const auto column = static_cast<float>(tokens_.integer("metric.flux.columnWidth"));
    const auto row = static_cast<float>(tokens_.integer("metric.flux.rowHeight"));
    const juce::Point<float> centre{(static_cast<float>(node.column) + 0.5f) * column,
                                    (static_cast<float>(node.row) + 0.5f) * row};

    float width = 0.0f;
    float height = 0.0f;
    switch (node.kind)
    {
    case NodeKind::state:
        width = static_cast<float>(tokens_.integer("metric.flux.stateWidth"));
        height = static_cast<float>(tokens_.integer("metric.flux.stateHeight"));
        break;
    case NodeKind::effect:
        width = static_cast<float>(tokens_.integer("metric.flux.effectWidth"));
        height = static_cast<float>(tokens_.integer("metric.flux.effectHeight"));
        break;
    case NodeKind::fader:
        width = static_cast<float>(tokens_.integer("metric.flux.faderWidth"));
        height = static_cast<float>(tokens_.integer("metric.flux.faderHeight"));
        break;
    }
    return juce::Rectangle<float>{width, height}.withCentre(centre);
}

juce::Rectangle<float> FluxPanel::boundsOf(const std::string& node) const
{
    const auto* found = graph_.find(node);
    if (found == nullptr)
        return {};
    const auto raw = rawBoundsOf(*found);
    return {toScreen(raw.getTopLeft()), toScreen(raw.getBottomRight())};
}

juce::Rectangle<float> FluxPanel::contentBounds() const
{
    juce::Rectangle<float> all;
    for (const auto& node : graph_.nodes)
        all = all.isEmpty() ? rawBoundsOf(node) : all.getUnion(rawBoundsOf(node));
    return all;
}

const Node* FluxPanel::nodeAt(juce::Point<float> at) const
{
    for (const auto& node : graph_.nodes)
        if (boundsOf(node.id).contains(at))
            return &node;
    return nullptr;
}

std::optional<FluxHost::Place> FluxPanel::placeOf(const Node& node) const
{
    if (node.kind != NodeKind::state)
        return std::nullopt;
    const auto strip = node.strip.toString();
    // A channel with two ways reads the one the node is on.
    const auto way = node.path == domain::flux::Path::instrument   ? FluxHost::Way::instrument
                     : node.path == domain::flux::Path::recordings ? FluxHost::Way::recordings
                                                                   : FluxHost::Way::both;
    switch (node.state)
    {
    case StateKind::source:
    case StateKind::sum:
        return FluxHost::Place{strip, FluxHost::sourceSlot, way};
    case StateKind::afterEffect:
        return FluxHost::Place{strip, node.plugin.toString(), way};
    case StateKind::afterFader:
        return FluxHost::Place{strip, FluxHost::faderSlot, way};
    }
    return std::nullopt;
}

// The state an effect reads from, or the one it gives.
std::string FluxPanel::neighbour(const std::string& effect, bool before) const
{
    for (const auto& link : full_.links)
    {
        if (link.kind != LinkKind::chain)
            continue;
        if (before && link.to == effect)
            return link.from;
        if (!before && link.from == effect)
            return link.to;
    }
    return {};
}

// A link as it is drawn: out of the right of a node, into the left of the
// other. A long way stays on its row, kept free for it, up to the gap before
// the node it reaches; there it bends down or up into it.
juce::Path FluxPanel::pathOf(const domain::flux::Link& link) const
{
    juce::Path path;
    const auto from = boundsOf(link.from);
    const auto to = boundsOf(link.to);
    if (from.isEmpty() || to.isEmpty())
        return path;

    const juce::Point<float> start{from.getRight(), from.getCentreY()};
    const juce::Point<float> end{to.getX(), to.getCentreY()};
    path.startNewSubPath(start);
    const auto gap = static_cast<float>(tokens_.integer("metric.flux.columnWidth") -
                                        tokens_.integer("metric.flux.stateWidth")) *
                     zoom_;
    const auto straight = std::max(start.x, end.x - gap);
    if (straight > start.x)
        path.lineTo(straight, start.y);
    const auto bend = (end.x - straight) / 2.0f;
    path.cubicTo({straight + bend, start.y}, end.translated(-bend, 0.0f), end);
    return path;
}

const domain::flux::Link* FluxPanel::linkAt(juce::Point<float> at) const
{
    const auto reach = static_cast<float>(tokens_.integer("space.sm"));
    const domain::flux::Link* nearest = nullptr;
    auto best = reach;
    for (const auto& link : graph_.links)
    {
        const auto path = pathOf(link);
        if (path.isEmpty())
            continue;
        juce::Point<float> on;
        path.getNearestPoint(at, on);
        if (const auto distance = on.getDistanceFrom(at); distance <= best)
        {
            best = distance;
            nearest = &link;
        }
    }
    return nearest;
}

// Where an effect's dot is, in its node.
juce::Rectangle<float> FluxPanel::dotOf(const juce::Rectangle<float>& bounds) const
{
    auto inner = bounds.reduced(static_cast<float>(tokens_.integer("space.xs")) * zoom_, 0.0f);
    const auto dot = static_cast<float>(tokens_.integer("metric.flux.dotSize")) * zoom_;
    return inner.removeFromLeft(dot).withSizeKeepingCentre(dot, dot);
}

// A fader node: its volume on the left, its pan on the right third.
juce::Rectangle<float> FluxPanel::volumeOf(const std::string& fader) const
{
    const auto bounds = boundsOf(fader);
    return bounds.withTrimmedRight(bounds.getWidth() / 3.0f);
}

juce::Rectangle<float> FluxPanel::panOf(const std::string& fader) const
{
    const auto bounds = boundsOf(fader);
    return bounds.withTrimmedLeft(bounds.getWidth() * 2.0f / 3.0f);
}

// A send's knob, along its cable: half way, or the nearest place along it
// where it and its dB cover no knob placed before it: two
// sends to buses side by side put both half ways on each other at the
// framing of the whole graph.
juce::Rectangle<float> FluxPanel::knobOf(const domain::flux::Link& link) const
{
    if (link.kind != LinkKind::send)
        return {};
    const auto size = static_cast<float>(tokens_.integer("metric.flux.plusSize")) * zoom_;
    const auto width = static_cast<float>(tokens_.integer("metric.flux.faderWidth")) * zoom_;
    // The knob and its dB, what must not cover another.
    const auto footprint = [size, width](juce::Rectangle<float> knob)
    {
        return knob.getUnion(
            juce::Rectangle<float>{width, size}.withCentre(knob.getCentre()).translated(0.0f, size));
    };

    std::vector<juce::Rectangle<float>> placed;
    for (const auto& other : graph_.links)
    {
        if (other.kind != LinkKind::send)
            continue;
        const auto path = pathOf(other);
        if (path.isEmpty())
            continue;

        juce::Rectangle<float> knob;
        for (const auto fraction : {0.5f, 0.38f, 0.62f, 0.26f, 0.74f, 0.14f, 0.86f})
        {
            knob = juce::Rectangle<float>{size, size}.withCentre(
                path.getPointAlongPath(path.getLength() * fraction));
            if (std::none_of(placed.begin(),
                             placed.end(),
                             [&](const auto& taken) { return taken.intersects(footprint(knob)); }))
                break;
        }
        if (other.from == link.from && other.to == link.to)
            return knob;
        placed.push_back(footprint(knob));
    }
    return {};
}

const domain::flux::Link* FluxPanel::knobAt(juce::Point<float> at) const
{
    for (const auto& link : graph_.links)
        if (knobOf(link).expanded(static_cast<float>(tokens_.integer("space.xxs"))).contains(at))
            return &link;
    return nullptr;
}

void FluxPanel::setCompact(bool compact)
{
    if (compact_ == compact)
        return;
    compact_ = compact;
    rebuild();
    frameAll();
    repaint();
}

// --- navigation ---------------------------------------------------------------

void FluxPanel::frameAll()
{
    const auto content = contentBounds();
    const auto area = graphArea().toFloat().reduced(static_cast<float>(tokens_.integer("space.lg")));
    if (content.isEmpty() || area.isEmpty())
        return;

    const auto lowest = static_cast<float>(tokens_.integer("metric.flux.zoomMinPercent")) / 100.0f;
    const auto highest = static_cast<float>(tokens_.integer("metric.flux.zoomMaxPercent")) / 100.0f;
    // Never larger than life: a small graph is shown at its size.
    zoom_ = std::clamp(
        std::min({area.getWidth() / content.getWidth(), area.getHeight() / content.getHeight(), 1.0f}),
        lowest,
        highest);

    // Centred in the area, everything in view.
    const auto shownSize = juce::Point<float>{area.getWidth(), area.getHeight()} / zoom_;
    origin_ = content.getCentre() - shownSize / 2.0f -
              (area.getTopLeft() - graphArea().toFloat().getTopLeft()) / zoom_;
    framed_ = true;
    repaint();
}

void FluxPanel::zoomAround(juce::Point<float> at, float factor)
{
    const auto lowest = static_cast<float>(tokens_.integer("metric.flux.zoomMinPercent")) / 100.0f;
    const auto highest = static_cast<float>(tokens_.integer("metric.flux.zoomMaxPercent")) / 100.0f;
    const auto next = std::clamp(zoom_ * factor, lowest, highest);
    const auto topLeft = graphArea().toFloat().getTopLeft();

    // The graph point under the mouse stays under it.
    const auto under = origin_ + (at - topLeft) / zoom_;
    zoom_ = next;
    origin_ = under - (at - topLeft) / zoom_;
    repaint();
}

void FluxPanel::mouseWheelMove(const juce::MouseEvent& event, const juce::MouseWheelDetails& wheel)
{
    const auto step = static_cast<float>(tokens_.integer("metric.flux.zoomStepPercent")) / 100.0f;
    if (event.mods.isCtrlDown())
    {
        if (wheel.deltaY != 0.0f)
            zoomAround(event.position, wheel.deltaY > 0.0f ? 1.0f + step : 1.0f / (1.0f + step));
        return;
    }

    // The wheel scrolls down the rows, Shift across the columns.
    const auto row = static_cast<float>(tokens_.integer("metric.flux.rowHeight"));
    const auto column = static_cast<float>(tokens_.integer("metric.flux.columnWidth"));
    const auto amount =
        (wheel.deltaY != 0.0f ? wheel.deltaY : wheel.deltaX) * (wheel.isReversed ? -1.0f : 1.0f);
    if (event.mods.isShiftDown() || (wheel.deltaY == 0.0f && wheel.deltaX != 0.0f))
        origin_.x -= amount * column * 2.0f;
    else
        origin_.y -= amount * row * 2.0f;
    repaint();
}

void FluxPanel::mouseDown(const juce::MouseEvent& event)
{
    grabKeyboardFocus();
    pulling_ = Pulling::nothing;
    pullMoved_ = false;
    pressedState_.clear();
    if (event.mods.isMiddleButtonDown())
    {
        dragging_ = true;
        dragStart_ = event.position;
        originAtDrag_ = origin_;
        return;
    }

    if (!graphArea().toFloat().contains(event.position))
        return;
    const auto* node = nodeAt(event.position);

    if (!event.mods.isPopupMenu())
        if (const auto* plus = plusAt(event.position); plus != nullptr)
        {
            pickFor(*plus);
            return;
        }

    if (!event.mods.isPopupMenu() && !proposal_)
    {
        if (const auto* knob = knobAt(event.position); knob != nullptr)
        {
            const auto* to = graph_.find(knob->to);
            const auto* strip = state_.findStrip(knob->strip);
            const auto* send = strip != nullptr && to != nullptr ? strip->findSend(to->strip) : nullptr;
            if (send != nullptr)
            {
                // A knob: as far to the right as upward.
                turn_ = Turn{Turn::What::send,
                             knob->strip,
                             to->strip,
                             volumeScale::proportion(send->levelDb),
                             bus_.beginGesture(tr("envoi")),
                             event.position,
                             static_cast<double>(4 * tokens_.integer("metric.flux.rowHeight"))};
                return;
            }
        }
        if (node != nullptr && node->kind == NodeKind::fader)
            if (const auto* strip = state_.findStrip(node->strip); strip != nullptr)
            {
                // A bar: to the right, it follows the hand along it.
                const auto pan = panOf(node->id).contains(event.position);
                const auto inset = static_cast<float>(tokens_.integer("space.xxs")) * zoom_;
                constexpr auto panRange = domain::ProjectState::maxPan - domain::ProjectState::minPan;
                turn_ = Turn{pan ? Turn::What::pan : Turn::What::volume,
                             node->strip,
                             {},
                             pan ? (strip->pan - domain::ProjectState::minPan) / panRange
                                 : volumeScale::proportion(strip->volumeDb),
                             bus_.beginGesture(pan ? tr("panoramique") : tr("fader")),
                             event.position,
                             static_cast<double>(
                                 (pan ? panOf(node->id) : volumeOf(node->id)).reduced(inset).getWidth())};
                return;
            }
    }

    // The « ✕ » of a wire.
    if (const auto* crossed = crossAt(event.position); crossed != nullptr && !event.mods.isPopupMenu())
    {
        static_cast<void>(removeWire(*crossed));
        return;
    }

    if (event.mods.isPopupMenu())
    {
        if (node != nullptr)
            return;
        if (const auto* link = linkAt(event.position); link != nullptr)
            showLinkMenu(*link);
        else
            showEmptyMenu();
        return;
    }

    if (node != nullptr && node->kind == NodeKind::effect)
    {
        if (dotOf(boundsOf(node->id))
                .expanded(static_cast<float>(tokens_.integer("space.xxs")))
                .contains(event.position))
        {
            static_cast<void>(toggleBypass(node->id));
            return;
        }
        select(node->id);
        pulling_ = Pulling::effect;
        pulled_ = node->id;
        return;
    }
    if (node != nullptr && node->kind == NodeKind::state)
        pressedState_ = node->id;
    if (node != nullptr && node->kind == NodeKind::state && node->state == StateKind::afterFader &&
        node->strip != domain::ProjectState::masterTrackId())
    {
        pulling_ = Pulling::send;
        pulled_ = node->id;
        return;
    }
    if (node == nullptr)
    {
        // The end of an output, near where it arrives: taken to rewire it.
        if (const auto* link = linkAt(event.position); link != nullptr && link->kind == LinkKind::output)
        {
            const auto end = boundsOf(link->to);
            const auto reach = static_cast<float>(tokens_.integer("metric.flux.columnWidth")) * zoom_;
            if (event.position.x > end.getX() - reach)
            {
                pulling_ = Pulling::output;
                pulled_ = link->from;
                return;
            }
        }
        select({});
        // A click on a send or an output chooses it: thicker, Delete takes it.
        const auto* wire = linkAt(event.position);
        const auto chosen = wire != nullptr && wire->kind != LinkKind::chain
                                ? std::optional{std::make_pair(wire->from, wire->to)}
                                : std::nullopt;
        if (chosen != wire_)
        {
            wire_ = chosen;
            repaint();
        }
    }
}

void FluxPanel::mouseDrag(const juce::MouseEvent& event)
{
    if (dragging_)
    {
        origin_ = originAtDrag_ - (event.position - dragStart_) / zoom_;
        repaint();
        return;
    }
    // As on the rack: up turns it up, the whole range over four rows of
    // travel; to the right too; Ctrl, finely.
    if (turn_.has_value())
    {
        const auto moved = event.position - turn_->last;
        turn_->last = event.position;
        turn_->level = knobTurn::turned(turn_->level,
                                        static_cast<double>(moved.x),
                                        static_cast<double>(moved.y),
                                        turn_->across,
                                        static_cast<double>(4 * tokens_.integer("metric.flux.rowHeight")),
                                        event.mods.isCtrlDown());
        domain::ExecuteOptions options{};
        options.gesture = turn_->gesture;
        std::unique_ptr<domain::Command> command;
        switch (turn_->what)
        {
        case Turn::What::pan:
            command = std::make_unique<domain::SetTrackPan>(
                turn_->strip,
                domain::ProjectState::minPan +
                    turn_->level * (domain::ProjectState::maxPan - domain::ProjectState::minPan));
            break;
        case Turn::What::volume:
            command = std::make_unique<domain::SetTrackVolume>(turn_->strip, volumeScale::dbAt(turn_->level));
            break;
        case Turn::What::send:
            command = std::make_unique<domain::SetTrackSend>(
                turn_->strip, turn_->bus, volumeScale::dbAt(turn_->level));
            break;
        }
        static_cast<void>(bus_.execute(std::move(command), options));
        // Drawn at the next frame, without waiting for the project's news.
        repaint();
        return;
    }
    if (pulling_ == Pulling::nothing)
        return;
    pullAt_ = event.position;
    pullMoved_ = pullMoved_ || event.getDistanceFromDragStart() > tokens_.integer("space.xs");
    repaint();
}

void FluxPanel::mouseUp(const juce::MouseEvent& event)
{
    dragging_ = false;
    if (const auto turn = std::exchange(turn_, std::nullopt); turn.has_value())
    {
        // Turned to the bottom, the send goes, as on the mixer's knob.
        const auto* strip = state_.findStrip(turn->strip);
        const auto* send = strip != nullptr ? strip->findSend(turn->bus) : nullptr;
        if (turn->what == Turn::What::send && send != nullptr &&
            send->levelDb <= domain::ProjectState::minVolumeDb)
        {
            domain::ExecuteOptions options{};
            options.gesture = turn->gesture;
            static_cast<void>(
                bus_.execute(std::make_unique<domain::RemoveTrackSend>(turn->strip, turn->bus), options));
        }
        static_cast<void>(bus_.endGesture(turn->gesture));
        return;
    }
    const auto pulling = std::exchange(pulling_, Pulling::nothing);
    const auto pressed = std::exchange(pressedState_, std::string{});

    // A state clicked, not pulled: listened to alone, or no longer.
    if (!proposal_ && !pressed.empty() && !pullMoved_ && nodeAt(event.position) == graph_.find(pressed))
    {
        listenAt(listened_ == pressed ? std::string{} : pressed);
        return;
    }
    if (pulling == Pulling::nothing || !pullMoved_)
        return;
    repaint();

    const auto* node = nodeAt(event.position);
    switch (pulling)
    {
    case Pulling::effect:
        if (const auto* link = linkAt(event.position); link != nullptr && node == nullptr)
            static_cast<void>(dropEffect(pulled_, link->from, link->to));
        break;
    case Pulling::send:
        if (node != nullptr)
            static_cast<void>(sendTo(pulled_, node->id));
        break;
    case Pulling::output:
        if (node != nullptr)
            static_cast<void>(outputTo(pulled_, node->id));
        break;
    case Pulling::nothing:
        break;
    }
}

// --- the gestures -------------------------------------------------------------

const Node* FluxPanel::stripNode(const std::string& id) const
{
    return graph_.find(id);
}

bool FluxPanel::insertOn(const std::string& from, const std::string& to, const domain::PluginRef& ref)
{
    const auto* link = graph_.link(from, to);
    if (link == nullptr || !takesEffects(*link))
        return false;
    // The identifier is made here and travels in the payload.
    domain::PluginInstance instance{};
    instance.id = domain::PluginId::generate();
    instance.ref = ref;
    return bus_.execute(std::make_unique<domain::InsertPlugin>(link->strip, instance, link->insertIndex))
        .ok();
}

bool FluxPanel::dropEffect(const std::string& effect, const std::string& from, const std::string& to)
{
    const auto* node = graph_.find(effect);
    const auto* link = graph_.link(from, to);
    if (node == nullptr || node->kind != NodeKind::effect || link == nullptr || !takesEffects(*link) ||
        from == effect || to == effect)
        return false;
    const auto* instance = state_.findPlugin(node->plugin);
    const auto location = state_.pluginLocation(node->plugin);
    if (instance == nullptr || !location.ok())
        return false;

    if (location.value().trackId == link->strip)
    {
        // The link's index counts the effect where it is: past it, one less.
        auto index = link->insertIndex;
        if (location.value().index < index)
            --index;
        if (index == location.value().index)
            return false;
        return bus_.execute(std::make_unique<domain::MovePlugin>(node->plugin, index)).ok();
    }

    // Into another chain: the same instance, its settings and its automation
    // with it, one command (a removal dropped the lines).
    return bus_.execute(std::make_unique<domain::MovePlugin>(node->plugin, link->insertIndex, link->strip))
        .ok();
}

bool FluxPanel::sendTo(const std::string& wayOut, const std::string& sum)
{
    const auto* from = graph_.find(wayOut);
    const auto* to = graph_.find(sum);
    if (from == nullptr || to == nullptr || from->kind != NodeKind::state ||
        from->state != StateKind::afterFader || to->kind != NodeKind::state || to->state != StateKind::sum ||
        to->strip == domain::ProjectState::masterTrackId() || to->strip == from->strip)
        return false;
    return bus_.execute(std::make_unique<domain::SetTrackSend>(from->strip, to->strip, firstSendDb)).ok();
}

bool FluxPanel::outputTo(const std::string& wayOut, const std::string& sum)
{
    const auto* from = graph_.find(wayOut);
    const auto* to = graph_.find(sum);
    if (from == nullptr || to == nullptr || from->kind != NodeKind::state ||
        from->state != StateKind::afterFader || to->kind != NodeKind::state || to->state != StateKind::sum ||
        to->strip == from->strip)
        return false;
    // The master is written as no bus at all.
    const auto output = to->strip == domain::ProjectState::masterTrackId() ? domain::TrackId{} : to->strip;
    return bus_.execute(std::make_unique<domain::SetTrackOutput>(from->strip, output)).ok();
}

bool FluxPanel::toggleBypass(const std::string& effect)
{
    const auto* node = graph_.find(effect);
    if (node == nullptr || node->kind != NodeKind::effect)
        return false;
    return bus_.execute(std::make_unique<domain::SetPluginBypassed>(node->plugin, !node->bypassed)).ok();
}

bool FluxPanel::removeSelected()
{
    // A proposal's effects are not the project's.
    if (proposal_)
        return false;
    const auto* node = graph_.find(selected_);
    if (node == nullptr || node->kind != NodeKind::effect)
        return false;
    const auto plugin = node->plugin;
    select({});
    return bus_.execute(std::make_unique<domain::RemovePlugin>(plugin)).ok();
}

bool FluxPanel::addBus()
{
    // The caller names what it creates, as the mixer's « ＋ Nouvel insert ».
    const std::string name = tr("Insert {1}", state_.buses().size() + 1);
    return bus_.execute(std::make_unique<domain::AddBus>(domain::TrackId::generate(), name)).ok();
}

// --- the « ＋ » of the links ---------------------------------

std::vector<const domain::flux::Link*> FluxPanel::chainEnds() const
{
    // Per strip, the link of its chain with the highest insert index: where
    // an effect lands after all the others, before the fader.
    std::vector<const domain::flux::Link*> ends;
    for (const auto& link : graph_.links)
    {
        if (!takesEffects(link))
            continue;
        auto found =
            std::find_if(ends.begin(),
                         ends.end(),
                         [&link](const domain::flux::Link* end) { return end->strip == link.strip; });
        if (found == ends.end())
            ends.push_back(&link);
        else if (link.insertIndex > (*found)->insertIndex)
            *found = &link;
    }
    return ends;
}

bool FluxPanel::takesEffects(const domain::flux::Link& link) const
{
    return link.kind == LinkKind::chain && link.beforeFader && state_.findTrack(link.strip) == nullptr;
}

bool FluxPanel::showsPlus(const domain::flux::Link& link) const
{
    if (proposal_ || !takesEffects(link))
        return false;
    if (hovered_.has_value() && hovered_->first == link.from && hovered_->second == link.to)
        return true;
    const auto ends = chainEnds();
    return std::find(ends.begin(), ends.end(), &link) != ends.end();
}

juce::Rectangle<float> FluxPanel::plusOf(const domain::flux::Link& link) const
{
    if (!showsPlus(link))
        return {};
    const auto path = pathOf(link);
    if (path.isEmpty())
        return {};
    const auto size = static_cast<float>(tokens_.integer("metric.flux.plusSize")) * std::max(1.0f, zoom_);
    const auto middle = path.getPointAlongPath(path.getLength() / 2.0f);
    const auto plus = juce::Rectangle<float>{size, size}.withCentre(middle);
    return graphArea().toFloat().contains(plus.getCentre()) ? plus : juce::Rectangle<float>{};
}

const domain::flux::Link* FluxPanel::plusAt(juce::Point<float> at) const
{
    for (const auto& link : graph_.links)
        if (const auto plus = plusOf(link); !plus.isEmpty() && plus.contains(at))
            return &link;
    return nullptr;
}

void FluxPanel::paintPluses(juce::Graphics& g) const
{
    for (const auto& link : graph_.links)
    {
        const auto plus = plusOf(link);
        if (plus.isEmpty())
            continue;
        g.setColour(tokens_.colour("color.surface.raised"));
        g.fillEllipse(plus);
        g.setColour(tokens_.colour("color.accent.primary"));
        g.drawEllipse(plus, static_cast<float>(tokens_.integer("stroke.hairline")));
        g.setFont(lookAndFeel_.typography().sans("font.size.body", "font.weight.semibold"));
        g.drawText(juce::String::fromUTF8("＋"), plus, juce::Justification::centred, false);
    }
}

void FluxPanel::pickFor(const domain::flux::Link& link)
{
    juce::Component::SafePointer<FluxPanel> safe{this};
    EffectPickerView::open(*this,
                           plusOf(link).toNearestInt(),
                           tokens_,
                           lookAndFeel_,
                           plugins_,
                           [safe, from = link.from, to = link.to](const domain::PluginRef& ref)
                           {
                               if (safe != nullptr)
                                   static_cast<void>(safe->insertOn(from, to, ref));
                           });
}

void FluxPanel::mouseMove(const juce::MouseEvent& event)
{
    const auto* under = nodeAt(event.position);
    const auto* link = under == nullptr ? linkAt(event.position) : nullptr;
    {
        // A send or an output under the pointer shows its « ✕ »; kept while
        // the pointer is on the « ✕ » itself.
        std::optional<std::pair<std::string, std::string>> wire;
        if (link != nullptr && link->kind != LinkKind::chain)
            wire = std::make_pair(link->from, link->to);
        if (!wire.has_value() && crossAt(event.position) != nullptr)
            wire = wireHovered_;
        // On a fader, or the state after it: the point a send is pulled from.
        std::string exit;
        if (under != nullptr && under->strip != domain::ProjectState::masterTrackId() &&
            (under->kind == NodeKind::fader ||
             (under->kind == NodeKind::state && under->state == StateKind::afterFader)))
            exit = domain::flux::afterFader(under->strip);
        if (wire != wireHovered_ || exit != exitHovered_)
        {
            wireHovered_ = wire;
            exitHovered_ = exit;
            repaint();
        }
    }
    std::optional<std::pair<std::string, std::string>> now;
    if (link != nullptr && takesEffects(*link))
        now = std::make_pair(link->from, link->to);
    setMouseCursor(plusAt(event.position) != nullptr ? juce::MouseCursor::PointingHandCursor
                                                     : juce::MouseCursor::NormalCursor);
    // On a « ＋ » already shown, keep it: the pointer is on its way to click.
    if (!now.has_value() && plusAt(event.position) != nullptr)
        return;
    if (now != hovered_)
    {
        hovered_ = now;
        repaint();
    }
}

void FluxPanel::mouseExit(const juce::MouseEvent& event)
{
    juce::ignoreUnused(event);
    if (hovered_.has_value() || wireHovered_.has_value() || !exitHovered_.empty())
    {
        hovered_.reset();
        wireHovered_.reset();
        exitHovered_.clear();
        repaint();
    }
}

// --- the wires ----------------------------------------

const domain::flux::Link* FluxPanel::wireOf(const std::pair<std::string, std::string>& ends) const
{
    for (const auto& link : graph_.links)
        if (link.from == ends.first && link.to == ends.second)
            return &link;
    return nullptr;
}

juce::Rectangle<float> FluxPanel::crossOf(const domain::flux::Link& link) const
{
    if (proposal_ || link.kind == LinkKind::chain)
        return {};
    const auto ends = std::make_pair(link.from, link.to);
    if (wireHovered_ != ends && wire_ != ends)
        return {};
    // An output already on the master has nowhere to come back to.
    if (const auto* to = graph_.find(link.to);
        link.kind == LinkKind::output &&
        (to == nullptr || to->strip == domain::ProjectState::masterTrackId()))
        return {};
    const auto path = pathOf(link);
    if (path.isEmpty())
        return {};
    const auto size = static_cast<float>(tokens_.integer("metric.flux.plusSize")) * std::max(1.0f, zoom_);
    const auto near = path.getPointAlongPath(path.getLength() * 0.85f);
    const auto cross = juce::Rectangle<float>{size, size}.withCentre(near);
    return graphArea().toFloat().contains(cross.getCentre()) ? cross : juce::Rectangle<float>{};
}

juce::Point<int> FluxPanel::middleOf(const domain::flux::Link& link, float along) const
{
    const auto path = pathOf(link);
    return path.isEmpty() ? juce::Point<int>{} : path.getPointAlongPath(path.getLength() * along).toInt();
}

const domain::flux::Link* FluxPanel::crossAt(juce::Point<float> at) const
{
    for (const auto& link : graph_.links)
        if (const auto cross = crossOf(link); !cross.isEmpty() && cross.contains(at))
            return &link;
    return nullptr;
}

juce::Rectangle<float> FluxPanel::exitOf(const std::string& afterFader) const
{
    if (proposal_ || afterFader != exitHovered_)
        return {};
    const auto bounds = boundsOf(afterFader);
    if (bounds.isEmpty())
        return {};
    const auto size =
        static_cast<float>(tokens_.integer("metric.flux.plusSize")) * std::max(1.0f, zoom_) / 2.0f;
    return juce::Rectangle<float>{size, size}.withCentre({bounds.getRight(), bounds.getCentreY()});
}

bool FluxPanel::removeWire(const domain::flux::Link& link)
{
    // A proposal's wires are not the project's.
    if (proposal_)
        return false;
    const auto* from = graph_.find(link.from);
    const auto* to = graph_.find(link.to);
    if (from == nullptr || to == nullptr)
        return false;
    const auto strip = from->strip;
    const auto target = to->strip;
    wire_.reset();
    wireHovered_.reset();
    if (link.kind == LinkKind::send)
        return bus_.execute(std::make_unique<domain::RemoveTrackSend>(strip, target)).ok();
    if (link.kind == LinkKind::output && target != domain::ProjectState::masterTrackId())
        return bus_
            .execute(std::make_unique<domain::SetTrackOutput>(strip, domain::ProjectState::masterTrackId()))
            .ok();
    return false;
}

void FluxPanel::paintCrosses(juce::Graphics& g) const
{
    const auto stroke = static_cast<float>(tokens_.integer("stroke.hairline"));
    for (const auto& link : graph_.links)
    {
        const auto cross = crossOf(link);
        if (cross.isEmpty())
            continue;
        g.setColour(tokens_.colour("color.surface.raised"));
        g.fillEllipse(cross);
        g.setColour(tokens_.colour("color.accent.danger"));
        g.drawEllipse(cross, stroke);
        g.setFont(lookAndFeel_.typography().sans("font.size.body", "font.weight.semibold"));
        g.drawText(juce::String::fromUTF8("✕"), cross, juce::Justification::centred, false);
    }
    if (!exitHovered_.empty())
        if (const auto exit = exitOf(exitHovered_); !exit.isEmpty())
        {
            g.setColour(tokens_.colour("color.accent.primary"));
            g.fillEllipse(exit);
        }
}

bool FluxPanel::isInterestedInDragSource(const SourceDetails& details)
{
    return EffectPickerView::fromDrag(details.description).has_value();
}

void FluxPanel::itemDropped(const SourceDetails& details)
{
    const auto ref = EffectPickerView::fromDrag(details.description);
    const auto* link = ref.has_value() ? linkAt(details.localPosition.toFloat()) : nullptr;
    if (link != nullptr && takesEffects(*link))
        static_cast<void>(insertOn(link->from, link->to, *ref));
}

void FluxPanel::focusStrip(domain::TrackId strip)
{
    juce::Rectangle<float> chain;
    std::string first;
    for (const auto& node : graph_.nodes)
    {
        if (node.strip != strip)
            continue;
        const auto bounds = rawBoundsOf(node);
        chain = chain.isEmpty() ? bounds : chain.getUnion(bounds);
        if (first.empty() && node.kind == NodeKind::state)
            first = node.id;
    }
    const auto area = graphArea().toFloat().reduced(static_cast<float>(tokens_.integer("space.lg")));
    if (chain.isEmpty() || area.isEmpty())
        return;
    // Readable: never larger than life, smaller only to fit the chain.
    const auto lowest = static_cast<float>(tokens_.integer("metric.flux.zoomMinPercent")) / 100.0f;
    const auto highest = static_cast<float>(tokens_.integer("metric.flux.zoomMaxPercent")) / 100.0f;
    zoom_ =
        std::clamp(std::min({area.getWidth() / chain.getWidth(), area.getHeight() / chain.getHeight(), 1.0f}),
                   lowest,
                   highest);
    const auto shownSize = juce::Point<float>{area.getWidth(), area.getHeight()} / zoom_;
    origin_ = chain.getCentre() - shownSize / 2.0f -
              (area.getTopLeft() - graphArea().toFloat().getTopLeft()) / zoom_;
    framed_ = true;
    select(first);
    repaint();
}

void FluxPanel::showEmptyMenu()
{
    juce::PopupMenu menu;
    menu.addItem(newBusItem, tr("Nouvel insert"));
    menu.showMenuAsync(juce::PopupMenu::Options{}.withTargetComponent(this).withMousePosition(),
                       [safe = juce::Component::SafePointer<FluxPanel>{this}](int choice)
                       {
                           if (safe != nullptr && choice == newBusItem)
                               static_cast<void>(safe->addBus());
                       });
}

void FluxPanel::showLinkMenu(const domain::flux::Link& link)
{
    // A send or an output: taken away, or back to the master, first. Never
    // while a proposal is drawn: its wires are not the project's.
    if (link.kind != LinkKind::chain)
    {
        if (proposal_)
            return;
        const auto* to = graph_.find(link.to);
        if (link.kind == LinkKind::output &&
            (to == nullptr || to->strip == domain::ProjectState::masterTrackId()))
            return;
        juce::PopupMenu menu;
        menu.addItem(1, tr(link.kind == LinkKind::send ? "Retirer l'envoi" : "Ramener la sortie au master"));
        juce::Component::SafePointer<FluxPanel> safe{this};
        menu.showMenuAsync(juce::PopupMenu::Options{}.withMousePosition(),
                           [safe, ends = std::make_pair(link.from, link.to)](int chosen)
                           {
                               if (safe == nullptr || chosen != 1)
                                   return;
                               if (const auto* wire = safe->wireOf(ends); wire != nullptr)
                                   static_cast<void>(safe->removeWire(*wire));
                           });
        return;
    }
    if (!takesEffects(link))
        return;

    // The menu of the mixer's « ＋ effet »: the DAW's effects, then the
    // person's installed ones.
    juce::PopupMenu menu;
    std::vector<domain::PluginRef> refs;
    menu.addSectionHeader(tr("Insérer ici"));
    for (const auto& effect : domain::internalEffects())
    {
        refs.push_back(domain::PluginRef{std::string{domain::PluginRef::internalFormat},
                                         std::string{effect.identifier},
                                         std::string{effect.name}});
        menu.addItem(firstInternalItem + static_cast<int>(refs.size()) - 1, tr(effect.name));
    }
    std::vector<domain::PluginRef> installed;
    for (const auto& ref : plugins_.available())
        if (plugins_.isInstalled(ref) && !plugins_.isInstrument(ref))
            installed.push_back(ref);
    std::sort(
        installed.begin(), installed.end(), [](const auto& a, const auto& b) { return a.name < b.name; });
    menu.addSectionHeader(tr("Tes effets"));
    if (installed.empty())
        menu.addItem(noneItem, tr("Aucun effet installé trouvé"), false);
    for (std::size_t index = 0; index < installed.size(); ++index)
        menu.addItem(firstInstalledItem + static_cast<int>(index), text(installed[index].name));

    menu.showMenuAsync(
        juce::PopupMenu::Options{}.withTargetComponent(this).withMousePosition(),
        [safe = juce::Component::SafePointer<FluxPanel>{this},
         from = link.from,
         to = link.to,
         refs,
         installed](int choice)
        {
            if (safe == nullptr)
                return;
            if (choice >= firstInstalledItem &&
                choice < firstInstalledItem + static_cast<int>(installed.size()))
                static_cast<void>(safe->insertOn(
                    from, to, installed[static_cast<std::size_t>(choice - firstInstalledItem)]));
            else if (choice >= firstInternalItem &&
                     choice < firstInternalItem + static_cast<int>(refs.size()))
                static_cast<void>(
                    safe->insertOn(from, to, refs[static_cast<std::size_t>(choice - firstInternalItem)]));
        });
}

void FluxPanel::mouseDoubleClick(const juce::MouseEvent& event)
{
    // An effect's editor, as from the mixer's slot.
    const auto* node = nodeAt(event.position);
    // A double-click puts the volume or the pan back, as on the mixer.
    if (node != nullptr && node->kind == NodeKind::fader && !proposal_)
    {
        if (panOf(node->id).contains(event.position))
            static_cast<void>(bus_.execute(std::make_unique<domain::SetTrackPan>(node->strip, 0.0)));
        else
            static_cast<void>(bus_.execute(std::make_unique<domain::SetTrackVolume>(node->strip, 0.0)));
        return;
    }
    if (node != nullptr && node->kind == NodeKind::effect && plugins_.hasEditor(node->plugin))
    {
        // Beside its node.
        const auto area = localAreaToGlobal(boundsOf(node->id).toNearestInt());
        plugins_.openEditorNear(node->plugin, {area.getX(), area.getY(), area.getWidth(), area.getHeight()});
    }
}

void FluxPanel::listenAt(const std::string& node)
{
    const auto* found = graph_.find(node);
    const auto place = found != nullptr ? placeOf(*found) : std::nullopt;
    listened_ = place ? node : std::string{};
    if (place || flux_.listening())
        flux_.listen(place);
    repaint();
}

bool FluxPanel::keyPressed(const juce::KeyPress& key)
{
    if (key.getKeyCode() == juce::KeyPress::escapeKey && !listened_.empty())
    {
        listenAt({});
        return true;
    }
    if ((key.getKeyCode() == 'F' || key.getKeyCode() == 'f') && !key.getModifiers().isAnyModifierKeyDown())
    {
        frameAll();
        return true;
    }
    if (key.getKeyCode() == juce::KeyPress::escapeKey && !selected_.empty())
    {
        select({});
        return true;
    }
    if ((key.getKeyCode() == juce::KeyPress::deleteKey || key.getKeyCode() == juce::KeyPress::backspaceKey) &&
        !selected_.empty())
        return removeSelected();
    if ((key.getKeyCode() == juce::KeyPress::deleteKey || key.getKeyCode() == juce::KeyPress::backspaceKey) &&
        wire_.has_value())
        if (const auto* wire = wireOf(*wire_); wire != nullptr)
            return removeWire(*wire);
    return false;
}

void FluxPanel::select(const std::string& node)
{
    selected_ = node;
    spectrumBefore_.clear();
    spectrumAfter_.clear();
    repaint();
}

// --- the sound ----------------------------------------------------------------

void FluxPanel::resized()
{
    // « ＋ Nouvel insert », at the top right of the graph, always there.
    const auto graph = graphArea().reduced(tokens_.integer("space.sm"));
    newBus_.setBounds(graph.getRight() - tokens_.integer("metric.mixer.headerButtonWidth"),
                      graph.getY(),
                      tokens_.integer("metric.mixer.headerButtonWidth"),
                      tokens_.integer("metric.flux.newBusHeight"));
    if (!framed_ && isShowing())
        frameAll();
}

void FluxPanel::visibilityChanged()
{
    if (!isShowing())
    {
        listenAt({});
        disarm();
    }
}

void FluxPanel::parentHierarchyChanged()
{
    if (!isShowing())
    {
        listenAt({});
        disarm();
    }
    else if (!framed_)
        frameAll();
}

void FluxPanel::disarm()
{
    if (armed_.empty())
        return;
    armed_.clear();
    flux_.arm({});
}

void FluxPanel::armVisible()
{
    // The states on the screen, and the before and the after of the effect
    // looked at, wherever they are.
    std::vector<FluxHost::Place> wanted;
    const auto area = graphArea().toFloat();
    const auto before = neighbour(selected_, true);
    const auto after = neighbour(selected_, false);
    for (const auto& node : full_.nodes)
    {
        const auto place = placeOf(node);
        if (!place)
            continue;
        if (area.intersects(boundsOf(node.id)) || node.id == before || node.id == after)
            wanted.push_back(*place);
    }
    if (wanted != armed_)
    {
        armed_ = wanted;
        flux_.arm(armed_);
    }
}

const FluxPanel::Shown* FluxPanel::shownFor(const std::string& node) const
{
    const auto found = std::find_if(
        shown_.begin(), shown_.end(), [&node](const Shown& shown) { return shown.node == node; });
    return found != shown_.end() ? &*found : nullptr;
}

std::vector<float> FluxPanel::shownAt(const std::string& node) const
{
    const auto* shown = shownFor(node);
    return shown != nullptr ? shown->samples : std::vector<float>{};
}

double FluxPanel::levelAt(const std::string& node) const
{
    const auto* shown = shownFor(node);
    return shown != nullptr ? shown->levelDb : -100.0;
}

void FluxPanel::frame()
{
    if (!isShowing())
    {
        listenAt({});
        disarm();
        return;
    }
    if (proposal_)
    {
        // The proposal's sound is the copy's, read once: nothing is armed.
        disarm();
        if (!selected_.empty() && spectrumBefore_.empty())
        {
            const auto bands = static_cast<std::size_t>(tokens_.integer("metric.flux.spectrumBands"));
            const auto rate = flux_.sampleRate();
            const auto spectrumOf = [&](const std::string& node)
            {
                const auto* shown = shownFor(node);
                return shown != nullptr ? domain::flux::spectrumOf(
                                              shown->samples.data(), shown->samples.size(), rate, bands)
                                        : std::vector<double>(bands, -100.0);
            };
            spectrumBefore_ = spectrumOf(neighbour(selected_, true));
            spectrumAfter_ = spectrumOf(neighbour(selected_, false));
            repaint();
        }
        return;
    }
    armVisible();

    const auto latest = flux_.latest();
    if (latest < 0)
        return;
    const auto rate = flux_.sampleRate();
    const auto count = static_cast<int>(rate * tokens_.integer("metric.flux.waveMs") / 1000.0);
    const auto levelCount = static_cast<std::size_t>(rate * tokens_.integer("metric.flux.levelMs") / 1000.0);
    const auto from = latest - count + 1;

    const auto before = neighbour(selected_, true);
    const auto after = neighbour(selected_, false);
    const auto area = graphArea().toFloat();
    for (const auto& node : full_.nodes)
    {
        const auto place = placeOf(node);
        if (!place || (!area.intersects(boundsOf(node.id)) && node.id != before && node.id != after))
            continue;

        auto found = std::find_if(
            shown_.begin(), shown_.end(), [&node](const Shown& shown) { return shown.node == node.id; });
        if (found == shown_.end())
        {
            shown_.push_back(Shown{node.id, {}, -100.0});
            found = shown_.end() - 1;
        }
        found->samples.resize(static_cast<std::size_t>(std::max(0, count)));
        flux_.read(*place, from, count, found->samples.data());
        const auto tail = std::min(levelCount, found->samples.size());
        found->levelDb = domain::flux::peakDbOf(found->samples.data() + (found->samples.size() - tail), tail);
    }

    if (!selected_.empty())
    {
        const auto bands = static_cast<std::size_t>(tokens_.integer("metric.flux.spectrumBands"));
        const auto spectrumOf = [&](const std::string& node)
        {
            const auto* shown = shownFor(node);
            return shown != nullptr
                       ? domain::flux::spectrumOf(shown->samples.data(), shown->samples.size(), rate, bands)
                       : std::vector<double>(bands, -100.0);
        };
        spectrumBefore_ = spectrumOf(before);
        spectrumAfter_ = spectrumOf(after);
    }
    repaint();
}

// --- painting -----------------------------------------------------------------

void FluxPanel::paint(juce::Graphics& g)
{
    g.fillAll(tokens_.colour("color.surface.sunken"));

    if (!titled_)
    {
        auto header = getLocalBounds().removeFromTop(tokens_.integer("metric.panel.headerHeight"));
        g.setColour(tokens_.colour("color.surface.panel"));
        g.fillRect(header);
        g.setColour(tokens_.colour("color.border.hairline"));
        g.fillRect(header.removeFromBottom(tokens_.integer("stroke.hairline")));
        header.removeFromLeft(tokens_.integer("space.md"));
        g.setColour(tokens_.colour("color.text.tertiary"));
        g.setFont(lookAndFeel_.typography().caps("font.size.micro"));
        g.drawText(tr("FLUX AUDIO"), header, juce::Justification::centredLeft);
    }

    {
        juce::Graphics::ScopedSaveState saved{g};
        g.reduceClipRegion(graphArea());
        paintLinks(g);
        for (const auto& node : graph_.nodes)
            paintNode(g, node);
        paintPluses(g);
        paintCrosses(g);

        // The proposal: what it adds dashed, what it changes outlined, and
        // what the window shows said.
        if (proposal_)
        {
            const auto stroke = static_cast<float>(tokens_.integer("stroke.focus"));
            const auto dash = static_cast<float>(tokens_.integer("metric.flux.dash"));
            g.setColour(tokens_.colour("color.actor.copilot"));
            for (const auto& node : added_)
            {
                juce::Path outline;
                outline.addRoundedRectangle(boundsOf(node).expanded(stroke),
                                            tokens_.number("radius.lg") * zoom_);
                const float pattern[] = {dash, dash};
                juce::Path dashed;
                juce::PathStrokeType{stroke}.createDashedStroke(dashed, outline, pattern, 2);
                g.fillPath(dashed);
            }
            for (const auto& node : changed_)
                g.drawRoundedRectangle(
                    boundsOf(node).expanded(stroke), tokens_.number("radius.lg") * zoom_, stroke);

            auto banner = graphArea()
                              .reduced(tokens_.integer("space.sm"))
                              .removeFromTop(tokens_.integer("metric.flux.faderHeight"));
            g.setFont(lookAndFeel_.typography().sans("font.size.caption", "font.weight.semibold"));
            const auto count = sentences_.size();
            const bool fromMix = proposedState() == mix_.proposedState();
            const auto said = fromMix ? tr("proposition du mixage : {1}{1<2| réglage| réglages} · le son de "
                                           "l'essai à blanc · garder ou refuser dans le mixer",
                                           static_cast<int>(count))
                                      : tr("insert proposé · le son de l'essai à blanc · garder "
                                           "ou refuser dans la fenêtre « Bus »");
            g.drawText(said, banner, juce::Justification::centredLeft);
        }

        // The state listened to alone, and what the person hears said.
        if (const auto bounds = boundsOf(listened_); !bounds.isEmpty())
        {
            g.setColour(tokens_.colour("color.accent.live"));
            g.drawRoundedRectangle(bounds.expanded(static_cast<float>(tokens_.integer("stroke.focus"))),
                                   tokens_.number("radius.lg") * zoom_,
                                   static_cast<float>(tokens_.integer("stroke.focus")));
            auto banner = graphArea()
                              .reduced(tokens_.integer("space.sm"))
                              .removeFromTop(tokens_.integer("metric.flux.faderHeight"));
            g.setFont(lookAndFeel_.typography().sans("font.size.caption", "font.weight.semibold"));
            g.drawText(tr("écoute seule : {1} · Échap : le morceau", text(graph_.find(listened_)->label)),
                       banner,
                       juce::Justification::centredLeft);
        }

        // What is being pulled: a line from where it started to the mouse.
        if (pulling_ != Pulling::nothing && pullMoved_)
        {
            const auto from = boundsOf(pulled_);
            const auto start = pulling_ == Pulling::effect
                                   ? from.getCentre()
                                   : juce::Point<float>{from.getRight(), from.getCentreY()};
            g.setColour(tokens_.colour("color.state.focus"));
            g.drawLine({start, pullAt_}, static_cast<float>(tokens_.integer("stroke.focus")));
        }
    }

    if (!selected_.empty())
        paintDetail(g);
}

void FluxPanel::paintLinks(juce::Graphics& g) const
{
    const auto stroke = static_cast<float>(tokens_.integer("stroke.hairline")) * std::max(1.0f, zoom_);
    const auto dash = static_cast<float>(tokens_.integer("metric.flux.dash"));
    g.setFont(scaled(lookAndFeel_.typography().sans("font.size.caption", "font.weight.regular")));

    for (const auto& link : graph_.links)
    {
        const auto path = pathOf(link);
        if (path.isEmpty())
            continue;
        // A chosen wire, thicker.
        const auto chosen = wire_.has_value() && wire_->first == link.from && wire_->second == link.to;
        const auto width = chosen ? stroke * static_cast<float>(tokens_.integer("stroke.focus")) : stroke;

        if (link.kind == LinkKind::send)
        {
            g.setColour(tokens_.colour(chosen ? "color.accent.primary" : "color.text.tertiary"));
            const float pattern[] = {dash, dash};
            juce::Path dashed;
            juce::PathStrokeType{width}.createDashedStroke(dashed, path, pattern, 2);
            g.fillPath(dashed);
            paintKnob(g, link);
        }
        else
        {
            g.setColour(tokens_.colour(chosen ? "color.accent.primary" : "color.border.strong"));
            g.strokePath(path, juce::PathStrokeType{width});
        }
    }
}

// The text of the graph grows and shrinks with it, the detail's does not.
juce::Font FluxPanel::scaled(juce::Font font) const
{
    return font.withHeight(font.getHeight() * zoom_);
}

void FluxPanel::paintWave(juce::Graphics& g,
                          juce::Rectangle<float> area,
                          const std::vector<float>& samples,
                          juce::Colour colour) const
{
    if (samples.empty() || area.getWidth() < 1.0f)
        return;
    const auto columns = static_cast<std::size_t>(area.getWidth());
    const auto spans = domain::flux::envelopeOf(samples.data(), samples.size(), columns);
    const auto middle = area.getCentreY();
    const auto half = area.getHeight() / 2.0f;
    // One fill for the wave, not a call per column: a screen of nodes was thousands of calls to
    // Direct2D per frame.
    juce::RectangleList<float> wave;
    wave.ensureStorageAllocated(static_cast<int>(spans.size()));
    for (std::size_t column = 0; column < spans.size(); ++column)
    {
        const auto x = std::floor(area.getX() + static_cast<float>(column));
        const auto top = middle - std::clamp(spans[column].high, -1.0f, 1.0f) * half;
        const auto bottom = middle - std::clamp(spans[column].low, -1.0f, 1.0f) * half;
        wave.addWithoutMerging({x, top, 1.0f, std::max(bottom, top + 1.0f) - top});
    }
    g.setColour(colour);
    g.fillRectList(wave);
}

void FluxPanel::paintNode(juce::Graphics& g, const Node& node) const
{
    const auto bounds = boundsOf(node.id);
    if (!graphArea().toFloat().intersects(bounds))
        return;

    const auto radius = tokens_.number("radius.lg") * zoom_;
    const bool selected = node.id == selected_;
    g.setFont(scaled(lookAndFeel_.typography().sans("font.size.caption", "font.weight.semibold")));

    switch (node.kind)
    {
    case NodeKind::state:
    {
        g.setColour(tokens_.colour("color.surface.panel"));
        g.fillRoundedRectangle(bounds, radius);
        g.setColour(tokens_.colour("color.border.hairline"));
        g.drawRoundedRectangle(bounds, radius, static_cast<float>(tokens_.integer("stroke.hairline")));

        auto inner = bounds.reduced(static_cast<float>(tokens_.integer("space.xxs")));
        const auto levelHeight = static_cast<float>(tokens_.integer("metric.flux.levelHeight"));
        auto level = inner.removeFromBottom(levelHeight);
        const auto* shown = shownFor(node.id);
        const auto db = shown != nullptr ? shown->levelDb : -100.0;
        if (inner.getWidth() >= static_cast<float>(tokens_.integer("metric.flux.smallestWavePx")))
        {
            if (db > -60.0)
                paintWave(g, inner, shown->samples, tokens_.colour("color.meter.level"));
            else
            {
                // Under the meter's floor: said, not an empty box.
                g.setColour(tokens_.colour("color.text.tertiary"));
                g.drawText(tr("silence"), inner, juce::Justification::centred, true);
            }
        }

        // The level, -60 dBFS to 0, a bar under the wave.
        const auto fill = static_cast<float>(std::clamp((db + 60.0) / 60.0, 0.0, 1.0));
        g.setColour(tokens_.colour("color.meter.track"));
        g.fillRect(level);
        g.setColour(db >= 0.0 ? tokens_.colour("color.meter.peak")
                              : tokens_.colour("color.meter.levelActive"));
        g.fillRect(level.withWidth(level.getWidth() * fill));

        // A source and a sum say whose: the others are read by their place.
        if (node.state == StateKind::source || node.state == StateKind::sum ||
            (node.state == StateKind::afterFader && node.strip == domain::ProjectState::masterTrackId()))
        {
            g.setColour(tokens_.colour("color.text.secondary"));
            g.drawText(
                text(node.label),
                bounds.translated(0.0f, -bounds.getHeight() / 2.0f).withHeight(bounds.getHeight() / 2.0f),
                juce::Justification::centredBottom,
                true);
        }
        break;
    }
    case NodeKind::effect:
    {
        g.setColour(selected ? tokens_.colour("color.state.selected")
                             : tokens_.colour("color.surface.raised"));
        g.fillRoundedRectangle(bounds, radius);
        g.setColour(selected ? tokens_.colour("color.state.focus") : tokens_.colour("color.border.strong"));
        g.drawRoundedRectangle(bounds, radius, static_cast<float>(tokens_.integer("stroke.hairline")));

        // The dot says whether it works, as on the mixer's slot; a click on
        // it turns the effect on or off.
        const auto dotArea = dotOf(bounds);
        auto inner = bounds.reduced(static_cast<float>(tokens_.integer("space.xs")) * zoom_, 0.0f);
        inner.removeFromLeft(dotArea.getWidth());
        g.setColour(node.bypassed ? tokens_.colour("color.text.disabled")
                                  : tokens_.colour("color.accent.primary"));
        if (node.bypassed)
            g.drawEllipse(dotArea, static_cast<float>(tokens_.integer("stroke.hairline")));
        else
            g.fillEllipse(dotArea);
        inner.removeFromLeft(static_cast<float>(tokens_.integer("space.xs")) * zoom_);
        g.setColour(node.bypassed ? tokens_.colour("color.text.disabled")
                                  : tokens_.colour("color.text.primary"));
        g.drawText(text(node.label), inner, juce::Justification::centredLeft, true);
        break;
    }
    case NodeKind::fader:
    {
        g.setColour(tokens_.colour("color.surface.raised"));
        g.fillRoundedRectangle(bounds, radius);
        // The volume and the pan as bars along the bottom, as on the rack.
        const auto* strip = state_.findStrip(node.strip);
        const auto levelHeight = static_cast<float>(tokens_.integer("metric.flux.levelHeight")) * zoom_;
        const auto inset = static_cast<float>(tokens_.integer("space.xxs")) * zoom_;
        const auto volume = volumeOf(node.id).reduced(inset).removeFromBottom(levelHeight);
        const auto pan = panOf(node.id).reduced(inset).removeFromBottom(levelHeight);
        g.setColour(tokens_.colour("color.meter.track"));
        g.fillRect(volume);
        g.fillRect(pan);
        if (strip != nullptr)
        {
            g.setColour(node.silent ? tokens_.colour("color.text.disabled")
                                    : tokens_.colour("color.accent.primary"));
            g.fillRect(volume.withWidth(volume.getWidth() *
                                        static_cast<float>(volumeScale::proportion(strip->volumeDb))));
            const auto middle = pan.getCentreX();
            const auto at =
                pan.getX() + pan.getWidth() * static_cast<float>((strip->pan - domain::ProjectState::minPan) /
                                                                 (domain::ProjectState::maxPan -
                                                                  domain::ProjectState::minPan));
            g.fillRect(juce::Rectangle<float>{
                std::min(middle, at), pan.getY(), std::max(1.0f, std::abs(at - middle)), pan.getHeight()});
        }
        g.setColour(node.silent ? tokens_.colour("color.text.disabled")
                                : tokens_.colour("color.text.secondary"));
        // Seen from afar, « fader 0,0 dB » does not fit: the value alone rather than « fader 0,0 … ».
        const auto room = volumeOf(node.id);
        auto label = text(node.label);
        if (strip != nullptr && static_cast<float>(juce::GlyphArrangement::getStringWidthInt(
                                    g.getCurrentFont(), label)) > room.getWidth())
            label = text(domain::written(strip->volumeDb, 1) + " dB");
        g.drawText(label, room, juce::Justification::centred, true);
        // The side and its share, short (« G 25 »); centred, the bar's middle line says it alone:
        // « centre » does not fit a third of a fader.
        if (strip != nullptr && domain::written(std::abs(strip->pan) * 100.0, 0) != "0")
            g.drawText(
                tr(strip->pan < 0.0 ? "G {1}" : "D {1}", domain::written(std::abs(strip->pan) * 100.0, 0)),
                panOf(node.id),
                juce::Justification::centred,
                true);
        break;
    }
    }
}

// A send's knob: its level as an arc, as the mixer's skews it; the dB under it.
void FluxPanel::paintKnob(juce::Graphics& g, const domain::flux::Link& link) const
{
    const auto knob = knobOf(link);
    if (knob.isEmpty())
        return;
    const auto stroke = static_cast<float>(tokens_.integer("stroke.hairline")) * std::max(1.0f, zoom_);
    g.setColour(tokens_.colour("color.surface.raised"));
    g.fillEllipse(knob);
    g.setColour(tokens_.colour("color.border.strong"));
    g.drawEllipse(knob, stroke);
    const auto from = -0.75f * juce::MathConstants<float>::pi;
    const auto to = from + 1.5f * juce::MathConstants<float>::pi *
                               static_cast<float>(volumeScale::proportion(link.levelDb));
    juce::Path arc;
    const auto radius = knob.getWidth() / 2.0f - stroke;
    arc.addCentredArc(knob.getCentreX(), knob.getCentreY(), radius, radius, 0.0f, from, to, true);
    g.setColour(tokens_.colour("color.accent.primary"));
    g.strokePath(arc, juce::PathStrokeType{2.0f * stroke});
    g.setColour(tokens_.colour("color.text.tertiary"));
    const auto width = static_cast<float>(tokens_.integer("metric.flux.faderWidth")) * zoom_;
    g.drawText(juce::String::fromUTF8(domain::written(link.levelDb, 1).c_str()) + " dB",
               juce::Rectangle<float>{width, knob.getHeight()}
                   .withCentre(knob.getCentre())
                   .translated(0.0f, knob.getHeight()),
               juce::Justification::centred);
}

void FluxPanel::paintSpectrum(juce::Graphics& g,
                              juce::Rectangle<float> area,
                              const std::vector<double>& levels,
                              juce::Colour colour) const
{
    if (levels.size() < 2)
        return;
    // -90 dB at the bottom, 0 at the top; the bands evenly across.
    juce::Path path;
    for (std::size_t band = 0; band < levels.size(); ++band)
    {
        const auto x =
            area.getX() + area.getWidth() * static_cast<float>(band) / static_cast<float>(levels.size() - 1);
        const auto y =
            area.getBottom() -
            area.getHeight() * static_cast<float>(std::clamp((levels[band] + 90.0) / 90.0, 0.0, 1.0));
        if (band == 0)
            path.startNewSubPath(x, y);
        else
            path.lineTo(x, y);
    }
    g.setColour(colour);
    g.strokePath(path, juce::PathStrokeType{static_cast<float>(tokens_.integer("stroke.focus"))});
}

void FluxPanel::paintDetail(juce::Graphics& g) const
{
    auto area = detailArea();
    g.setColour(tokens_.colour("color.surface.panel"));
    g.fillRect(area);
    g.setColour(tokens_.colour("color.border.hairline"));
    g.fillRect(area.removeFromTop(tokens_.integer("stroke.hairline")));
    area = area.reduced(tokens_.integer("space.sm"));

    const auto* effect = graph_.find(selected_);
    const auto before = shownFor(neighbour(selected_, true));
    const auto after = shownFor(neighbour(selected_, false));

    auto caption = area.removeFromTop(tokens_.integer("metric.flux.faderHeight"));
    g.setFont(lookAndFeel_.typography().sans("font.size.caption", "font.weight.semibold"));
    g.setColour(tokens_.colour("color.text.tertiary"));
    g.drawText(tr("avant"), caption.removeFromLeft(caption.getWidth() / 2), juce::Justification::centredLeft);
    g.setColour(tokens_.colour("color.accent.primary"));
    // The sentences are read in the Mixer, behind « Le détail »: the flux no longer says them
    // again.
    const juce::String said = tr("après {1}", (effect != nullptr ? text(effect->label) : juce::String{}));
    g.drawText(said, caption, juce::Justification::centredLeft, true);

    // Left, the two waveforms one over the other; right, the two spectra.
    auto waves = area.removeFromLeft(area.getWidth() / 2).toFloat();
    waves.removeFromRight(static_cast<float>(tokens_.integer("space.sm")));
    const auto spectra = area.toFloat();
    g.setColour(tokens_.colour("color.surface.sunken"));
    g.fillRect(waves);
    g.fillRect(spectra);

    // Nothing heard on either side: how to hear it, where it will be drawn.
    const auto heard = [](const Shown* tap) { return tap != nullptr && tap->levelDb > -60.0; };
    if (!heard(before) && !heard(after))
    {
        g.setColour(tokens_.colour("color.text.tertiary"));
        g.setFont(lookAndFeel_.typography().sans("font.size.caption", "font.weight.regular"));
        const auto inset = tokens_.integer("space.sm");
        // Playing, a silent insert is silence, as on its node: Space would stop the song.
        const auto playing = state_.transport().playing;
        g.drawFittedText(tr(playing ? "silence" : "Lance la lecture (Espace) : l'onde avant et après"),
                         waves.toNearestInt().reduced(inset),
                         juce::Justification::centred,
                         2);
        g.drawFittedText(tr(playing ? "silence" : "Lance la lecture (Espace) : le spectre avant et après"),
                         spectra.toNearestInt().reduced(inset),
                         juce::Justification::centred,
                         2);
        return;
    }
    if (before != nullptr)
        paintWave(g, waves, before->samples, tokens_.colour("color.flux.before"));
    if (after != nullptr)
        paintWave(g, waves, after->samples, tokens_.colour("color.flux.afterWave"));
    paintSpectrum(g, spectra, spectrumBefore_, tokens_.colour("color.flux.before"));
    paintSpectrum(g, spectra, spectrumAfter_, tokens_.colour("color.flux.after"));
}

} // namespace daw::ui
