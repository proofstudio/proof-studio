// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/domain/Numbers.h"
#include "daw/domain/Tr.h"
#include "daw/domain/commands/PatternCommands.h"
#include "daw/ui/Icons.h"
#include "daw/ui/model/Magnet.h"
#include "daw/ui/model/PatternEditing.h"
#include "daw/ui/panels/CanvasPanel.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <string>
#include <vector>

// The tools of the canvas, as in FL:
//
//   P  Crayon     a click lays the pattern of the selector, or the sample of
// the last audio clip clicked; held, it slides
//   B  Pinceau    a drag lays the pattern end to end, up to the pointer
//   C  Couper     a click on a block cuts it in two, on the beat
//   E  Sélection  a drag on the empty grid picks the blocks it crosses
//
// Whatever the tool, a block's edges shorten or lengthen it, the right edge
// of a selected one every selected block by as much; a
// block is dragged by its body, and a right click takes it off.
// A cut keeps a part of the pattern (placement.trim); the pattern itself, and
// its other layings, never change.

namespace daw::ui
{
namespace
{

// The shortest part a block can keep, and the step of the edges and the cut
// with Shift held: a step of the grid, a quarter of a beat.
constexpr double shortestBeats = 0.25;

struct ToolInfo
{
    CanvasPanel::Tool tool;
    int key;
    Icon icon;       // with its letter, the name in the bubble
    const char* tip; // what it does, under the pointer
};

constexpr std::array<ToolInfo, 4> tools{
    {{CanvasPanel::Tool::draw,
      'P',
      Icon::pencil,
      trKey("Crayon (P) : un clic pose le pattern du sélecteur ; tenu, le bloc suit la main")},
     {CanvasPanel::Tool::paint,
      'B',
      Icon::brush,
      trKey("Pinceau (B) : glisser pose le pattern bout à bout jusqu'au pointeur")},
     {CanvasPanel::Tool::slice,
      'C',
      Icon::scissors,
      trKey("Couper (C) : un clic coupe un bloc en deux, au temps (Maj : au pas)")},
     {CanvasPanel::Tool::select,
      'E',
      Icon::select,
      trKey("Sélection (E) : glisser dans le vide choisit les blocs")}}};

} // namespace

// --- the pattern of the selector, for the verification -------------------------------

domain::PlacementId CanvasPanel::patternBlock() const
{
    const auto* pattern = patternEditing::current(state_, selection_);
    if (pattern == nullptr)
        return {};
    const auto laid = state_.placementsOf(pattern->id);
    return laid.empty() ? domain::PlacementId{} : laid.front()->id;
}

// --- the bar of tools -----------------------------------------------------------

juce::Rectangle<int> CanvasPanel::toolArea(std::size_t index) const
{
    auto header = getLocalBounds().removeFromTop(toolRowHeight());
    header.removeFromBottom(tokens_.integer("stroke.hairline"));
    header.removeFromLeft(tokens_.integer("space.md"));

    // After the word TOILE when the window does not already say it.
    const auto width = tokens_.integer("metric.canvas.toolIconWidth");
    if (!titled_)
        header.removeFromLeft(tokens_.integer("metric.canvas.toolWidth"));

    header.removeFromLeft(static_cast<int>(index) * width);
    return header.removeFromLeft(width).reduced(tokens_.integer("space.xxs"));
}

void CanvasPanel::paintTools(juce::Graphics& g) const
{
    g.setFont(lookAndFeel_.typography().sans("font.size.caption", "font.weight.semibold"));
    for (std::size_t index = 0; index < tools.size(); ++index)
    {
        const auto area = toolArea(index);
        const auto chosen = tools[index].tool == tool_;
        if (chosen)
        {
            g.setColour(tokens_.colour("color.state.selected"));
            g.fillRoundedRectangle(area.toFloat(), static_cast<float>(tokens_.integer("radius.sm")));
        }
        // The icon, then the letter: the name in a bubble.
        const auto colour = tokens_.colour(chosen ? "color.text.primary" : "color.text.tertiary");
        const auto letter = juce::String::charToString(static_cast<juce::juce_wchar>(tools[index].key));
        const auto side = tokens_.integer("metric.canvas.toolIcon");
        const auto gap = tokens_.integer("space.xxs");
        auto content = area.withSizeKeepingCentre(
            side + gap + juce::GlyphArrangement::getStringWidthInt(g.getCurrentFont(), letter),
            area.getHeight());
        const auto icon = content.removeFromLeft(side).withSizeKeepingCentre(side, side);
        paintIcon(g, tools[index].icon, icon.toFloat(), colour);
        content.removeFromLeft(gap);
        g.setColour(colour);
        g.drawText(letter, content, juce::Justification::centredLeft, false);
    }

    const auto magnetButton = canvasMagnetArea();
    if (!magnetButton.isEmpty())
        paintMagnetButton(g, magnetButton, canvasMagnet_);
    const auto moreButton = canvasMoreArea();
    if (!moreButton.isEmpty())
    {
        // As the magnet: a small button whose hairline says it opens a menu.
        g.setColour(tokens_.colour("color.surface.raised"));
        g.fillRoundedRectangle(moreButton.toFloat(), tokens_.number("radius.sm"));
        g.setColour(tokens_.colour("color.border.hairline"));
        g.drawRoundedRectangle(
            moreButton.toFloat(), tokens_.number("radius.sm"), tokens_.number("stroke.hairline"));
        const auto side = tokens_.integer("metric.canvas.toolIcon");
        paintIcon(g,
                  Icon::more,
                  moreButton.withSizeKeepingCentre(side, side).toFloat(),
                  tokens_.colour("color.text.primary"));
    }

    // After the tools and the magnet: what a click of the pencil lays, or what a gesture
    // just said.
    const auto said = toolHint_.isNotEmpty()     ? toolHint_
                      : brushName().isNotEmpty() ? tr("Pose : {1}", brushName())
                                                 : juce::String{};
    if (said.isEmpty())
        return;
    auto hint = toolArea(tools.size());
    for (const auto& button : {magnetButton, moreButton})
        if (!button.isEmpty())
            hint.setLeft(std::max(hint.getX(), button.getRight() + tokens_.integer("space.sm")));
    hint.setRight(getWidth() - tokens_.integer("space.md"));
    // Over an unfolded roll the bar is at the right end: the hint stops short of it.
    if (const auto bar = rollBarLayout(rollBarSpace()); !bar.empty())
        hint.setRight(std::min(hint.getRight(), bar.left() - tokens_.integer("space.sm")));
    // And before what else the row shows at its right end: the text of the stems'
    // status or of the arrangement's question, the trial of « Humaniser » (it
    // was painted over « Pose : … »), and what asks for a decision.
    for (const auto& zone : {stemsArea(), arrangeArea(), humanizeArea(), decisionArea()})
    {
        if (!zone.isEmpty())
            hint.setRight(std::min(hint.getRight(), zone.getX() - tokens_.integer("space.sm")));
    }
    g.setColour(tokens_.colour(toolHint_.isNotEmpty() ? "color.text.secondary" : "color.text.tertiary"));
    g.drawText(said, hint, juce::Justification::centredLeft, true);
}

juce::Rectangle<int> CanvasPanel::canvasMagnetArea() const
{
    if (rollShown() || humanize_.has_value())
        return {};
    const auto first = toolArea(tools.size());
    const auto area = first.withWidth(tokens_.integer("metric.canvas.magnetWidth"));
    // What asks for a decision keeps its place at the right end: the button goes first. The text of the
    // row (headerZone) yields to the button, which it asks where it ends.
    const auto decision = decisionArea();
    const auto right = decision.isEmpty() ? getWidth() - tokens_.integer("space.md")
                                          : decision.getX() - tokens_.integer("space.sm");
    return area.getRight() <= right ? area : juce::Rectangle<int>{};
}

bool CanvasPanel::arrangeOffered() const
{
    return stems_.stage() == StemHost::Stage::idle && !direction_.arrangementPending() &&
           !referenceSections_.empty();
}

juce::Rectangle<int> CanvasPanel::canvasMoreArea() const
{
    if (rollShown() || humanize_.has_value())
        return {};
    // Wanted when the magnet has no room, or when « Arranger comme la référence » has not the room the row's
    // text needs beside it (metric.canvas.zoneMin).
    const auto magnet = canvasMagnetArea();
    const auto gap = tokens_.integer("space.xxs") * 2;
    const auto plan = toolRowOf();
    const auto after = magnet.isEmpty() ? toolRow::toolsRight(plan) + plan.gap : magnet.getRight() + plan.gap;
    const auto cramped =
        arrangeOffered() && zoneRightOf(after).getWidth() < tokens_.integer("metric.canvas.zoneMin");
    if (!magnet.isEmpty() && !cramped)
        return {};
    const auto tool = toolArea(tools.size());
    const auto area = magnet.isEmpty() ? tool : tool.withX(magnet.getRight() + gap);
    const auto decision = decisionArea();
    const auto right = decision.isEmpty() ? getWidth() - tokens_.integer("space.md")
                                          : decision.getX() - tokens_.integer("space.sm");
    return area.getRight() <= right ? area : juce::Rectangle<int>{};
}

void CanvasPanel::showCanvasMoreMenu(juce::Rectangle<int> button)
{
    constexpr int arrangeItem = 1000;
    juce::PopupMenu menu;
    if (canvasMagnetArea().isEmpty())
    {
        juce::PopupMenu magnets;
        for (std::size_t index = 0; index < magnet::choices.size(); ++index)
        {
            const auto& choice = magnet::choices[index];
            if (choice.separatorBefore)
                magnets.addSeparator();
            magnets.addItem(static_cast<int>(index) + 1, tr(choice.label), true, choice.key == canvasMagnet_);
        }
        menu.addSubMenu(tr("Aimant {1}", magnet::saidOf(canvasMagnet_)), magnets);
    }
    if (arrangeOffered())
        menu.addItem(arrangeItem, tr("Arranger comme la référence"));
    juce::Component::SafePointer<CanvasPanel> safe{this};
    menu.showMenuAsync(
        juce::PopupMenu::Options{}.withTargetComponent(this).withTargetScreenArea(localAreaToGlobal(button)),
        [safe](int item)
        {
            if (safe == nullptr)
                return;
            if (item == arrangeItem)
            {
                safe->arrangeSaid_ = safe->direction_.arrange();
                safe->repaint(safe->getLocalBounds().removeFromTop(safe->toolRowHeight()));
            }
            else if (item >= 1 && item <= static_cast<int>(magnet::choices.size()))
                safe->chooseMagnet(false, magnet::choices[static_cast<std::size_t>(item) - 1].key);
        });
}

std::optional<juce::Rectangle<int>> CanvasPanel::magnetButtonBounds() const
{
    if (rollShown())
    {
        const auto bar = rollBarLayout(rollBarSpace());
        return bar.snap.isEmpty() ? std::nullopt : std::optional<juce::Rectangle<int>>{bar.snap};
    }
    const auto area = canvasMagnetArea();
    return area.isEmpty() ? std::nullopt : std::optional<juce::Rectangle<int>>{area};
}

void CanvasPanel::paintMagnetButton(juce::Graphics& g, juce::Rectangle<int> area, std::string_view key) const
{
    // As « Gamme »: a small button, its hairline says it opens a menu.
    g.setColour(tokens_.colour("color.surface.raised"));
    g.fillRoundedRectangle(area.toFloat(), tokens_.number("radius.sm"));
    g.setColour(tokens_.colour("color.border.hairline"));
    g.drawRoundedRectangle(area.toFloat(), tokens_.number("radius.sm"), tokens_.number("stroke.hairline"));
    g.setColour(tokens_.colour("color.text.primary"));
    g.setFont(lookAndFeel_.typography().sans("font.size.caption", "font.weight.semibold"));
    const juce::String words = tr("Aimant {1}", magnet::saidOf(key));
    g.drawText(words, area, juce::Justification::centred, false);
}

void CanvasPanel::showMagnetMenu(bool roll, juce::Rectangle<int> button)
{
    const auto chosen = roll ? rollMagnet_ : canvasMagnet_;
    juce::PopupMenu menu;
    for (auto index = roll ? magnet::firstOfRoll : std::size_t{0}; index < magnet::choices.size(); ++index)
    {
        const auto& choice = magnet::choices[index];
        if (choice.separatorBefore)
            menu.addSeparator();
        menu.addItem(static_cast<int>(index) + 1, tr(choice.label), true, choice.key == chosen);
    }
    juce::Component::SafePointer<CanvasPanel> safe{this};
    menu.showMenuAsync(
        juce::PopupMenu::Options{}.withTargetComponent(this).withTargetScreenArea(localAreaToGlobal(button)),
        [safe, roll](int item)
        {
            if (safe != nullptr && item >= 1 && item <= static_cast<int>(magnet::choices.size()))
                safe->chooseMagnet(roll, magnet::choices[static_cast<std::size_t>(item) - 1].key);
        });
}

void CanvasPanel::chooseMagnet(bool roll, std::string_view key)
{
    (roll ? rollMagnet_ : canvasMagnet_) = key;
    scaleHost_.setMagnet(roll, std::string{key});
    // The lines of the roll are drawn into the block's picture: it is made again.
    ++version_;
    repaint();
}

juce::String CanvasPanel::getTooltip()
{
    const auto at = getMouseXYRelative();
    if (const auto detach = detachButtonBounds(); detach.has_value() && detach->contains(at))
        return DawLookAndFeel::keysSaid(tr("Détacher · F7"));
    if (rowGripArea().contains(at))
        return tr("Hauteur des notes");
    if (canvasMoreArea().contains(at))
        return tr("Ce qui ne tient plus : l'aimant, « Arranger comme la référence »");
    // The magnet said like the tools (the only button of the row without a bubble).
    if (canvasMagnetArea().contains(at))
        return tr("Aimant : le pas de la main sur la toile ; Alt le libère");
    if (const auto lane = laneAtY(at.getY()); laneLedBounds(lane).contains(at))
        return tr(state_.lanes()[static_cast<std::size_t>(lane)].muted
                      ? "Ligne coupée · clic : la rendre · clic droit : elle seule"
                      : "Clic : couper la ligne · clic droit : elle seule, encore : toutes");
    if (headerArea().getUnion(gridArea()).contains(at))
        if (const auto lane = laneAtY(at.getY()); thinStrip(lane))
            return juce::String::fromUTF8(state_.lanes()[static_cast<std::size_t>(lane)].name.c_str());
    // A block: its whole name and its length, its name being cut or said once for a run.
    if (gridArea().contains(at) && !roll_.has_value())
        if (const auto hit = itemAt(at); hit.has_value())
            for (const auto& block : content().blocks)
                if (block.item == *hit)
                {
                    const auto bars = block.length / barBeats();
                    const auto whole = std::abs(bars - std::round(bars)) < 1e-9;
                    return tr(bars > 1.0 ? "{1} · {2} mesures" : "{1} · {2} mesure",
                              block.label,
                              domain::written(bars, whole ? 0 : 1));
                }
    // A tool says its name and what it does when the pointer rests on it.
    for (std::size_t index = 0; index < tools.size(); ++index)
    {
        if (toolArea(index).contains(at))
            return tr(tools[index].tip);
    }
    return {};
}

bool CanvasPanel::toolsMouseDown(juce::Point<int> point)
{
    // The roll's bar: its channel's menu, its scale's menu, « Détacher » (« Suite » is
    // the suite's own click, CanvasSuite.cpp).
    if (rollShown())
    {
        const auto bar = rollBarLayout(rollBarSpace());
        if (bar.detach.contains(point))
        {
            // The roll into its big window.
            if (auto roll = giveRoll(); roll.has_value())
                rollWindow_.detach(*roll);
            return true;
        }
        if (bar.channel.contains(point))
        {
            showChannelMenu();
            return true;
        }
        if (bar.scale.contains(point))
        {
            showScaleMenu();
            return true;
        }
        if (bar.snap.contains(point))
        {
            showMagnetMenu(true, bar.snap);
            return true;
        }
    }
    else if (const auto button = canvasMagnetArea(); button.contains(point))
    {
        showMagnetMenu(false, button);
        return true;
    }
    else if (const auto more = canvasMoreArea(); more.contains(point))
    {
        showCanvasMoreMenu(more);
        return true;
    }
    for (std::size_t index = 0; index < tools.size(); ++index)
    {
        if (toolArea(index).contains(point))
        {
            chooseTool(tools[index].tool);
            return true;
        }
    }
    return false;
}

bool CanvasPanel::toolKey(const juce::KeyPress& key)
{
    // While the computer's keyboard plays a track, its letters are notes.
    if (key.getModifiers().isAnyModifierKeyDown() || live_.keyboardPlaying())
        return false;
    // Letters only: F1 is VK_F1 (0x70, « p ») with JUCE's extended bit, which a 16-bit towupper drops, so
    // F1 chose the pencil and never reached the page's gestures.
    if (key.getKeyCode() > 0x7f)
        return false;

    const auto code = juce::CharacterFunctions::toUpperCase(static_cast<juce::juce_wchar>(key.getKeyCode()));
    for (const auto& info : tools)
    {
        if (code == static_cast<juce::juce_wchar>(info.key))
        {
            chooseTool(info.tool);
            return true;
        }
    }
    return false;
}

void CanvasPanel::chooseTool(Tool tool)
{
    if (tool_ == tool)
        return;
    tool_ = tool;
    repaint(getLocalBounds().removeFromTop(toolRowHeight()));
}

// --- the edges of a block --------------------------------------------------------

std::optional<CanvasPanel::EdgeHit> CanvasPanel::edgeAt(juce::Point<int> point) const
{
    if (!gridArea().contains(point))
        return std::nullopt;

    const auto hit = itemAt(point);
    if (!hit.has_value() || hit->audio)
        return std::nullopt;

    const auto block = bounds(*hit);
    const auto grip = tokens_.integer("metric.canvas.resizeGrip");

    // At the scale of notes, the body of a block writes notes: its edges are
    // taken by the name strip only.
    if (notesGrabbable() && point.getY() >= block.getY() + tokens_.integer("metric.playlist.labelHeight") +
                                                tokens_.integer("stroke.hairline"))
        return std::nullopt;

    const auto id = domain::PlacementId::parse(hit->id);
    if (!id)
        return std::nullopt;

    // The narrow block keeps its middle for a drag.
    const auto reach = std::min(grip, block.getWidth() / 3);
    if (point.getX() >= block.getRight() - reach)
        return EdgeHit{id.value(), false};
    if (point.getX() < block.getX() + reach)
        return EdgeHit{id.value(), true};
    return std::nullopt;
}

bool CanvasPanel::edgeMouseDown(const juce::MouseEvent& event)
{
    const auto& mods = event.mods;
    if (mods.isRightButtonDown() || mods.isCtrlDown() || mods.isMiddleButtonDown())
        return false;

    const auto edge = edgeAt(event.getPosition());
    if (!edge.has_value())
        return false;

    const auto* placement = state_.findPlacement(edge->placement);
    if (placement == nullptr)
        return false;

    BlockEdge drag{};
    drag.placement = edge->placement;
    drag.left = edge->left;
    drag.startBeats = placement->startBeats;
    drag.offsetBeats = placement->offsetBeats;
    drag.endBeats = placement->startBeats + state_.playedLength(*placement);
    drag.gesture =
        bus_.beginGesture(edge->left ? tr("raccourcir un bloc par le début") : tr("raccourcir un bloc"));

    // The right edge of a selected block, with other blocks selected: they
    // all follow it, and the selection stays.
    const Item grabbed{false, edge->placement.toString()};
    if (!edge->left && isSelected(grabbed))
    {
        for (const auto& item : selected_)
        {
            const auto id = domain::PlacementId::parse(item.id);
            if (const auto* one = !item.audio && id ? state_.findPlacement(id.value()) : nullptr;
                one != nullptr)
                drag.held.push_back({one->id, state_.playedLength(*one)});
        }
        if (drag.held.size() < 2)
            drag.held.clear();
    }
    blockEdge_ = drag;

    // A block taken by its edge is the hand's, as a block clicked is: the next click in the empty lays.
    if (drag.held.empty())
    {
        if (!isSelected(grabbed))
            handBlocks_ = {grabbed};
        selected_ = {grabbed};
    }
    selection_.selectPattern(placement->patternId);
    brushAudio_ = {};
    repaint();
    return true;
}

double CanvasPanel::snapNear(double beats, juce::ModifierKeys mods) const
{
    if (mods.isAltDown())
        return beats;
    const auto canvas = canvasStep();
    return magnet::nearestTo(beats,
                             mods.isShiftDown() ? shortestBeats
                             : canvas > 0.0     ? std::min(1.0, canvas)
                                                : canvas);
}

bool CanvasPanel::edgeMouseDrag(const juce::MouseEvent& event)
{
    if (!blockEdge_.has_value())
        return false;

    const auto* placement = state_.findPlacement(blockEdge_->placement);
    const auto* pattern = placement != nullptr ? state_.findPattern(placement->patternId) : nullptr;
    if (pattern == nullptr)
        return true;

    const auto& drag = *blockEdge_;
    const auto at = snapNear(beatAtX(event.getPosition().getX()), event.mods);
    constexpr double epsilon = 1e-9;

    // With others: the grabbed edge leads, the others follow by as much; a
    // block shrinks to a bar and no further, nor do the others then, and one
    // already shorter shrinks no more. Growing has no end.
    if (!drag.held.empty())
    {
        auto beats = at - drag.endBeats;
        for (const auto& one : drag.held)
            beats = std::max(beats, std::min(0.0, state_.beatsPerBar() - one.played));
        if (std::abs(beats - drag.shiftBeats) < epsilon)
            return true;
        blockEdge_->shiftBeats = beats;
        repaint();
        return true;
    }

    double start = drag.startBeats;
    double offset = drag.offsetBeats;
    double end = drag.endBeats;
    if (drag.left)
    {
        // The front moves, and the notes stay where they sound: never before
        // the pattern's start, nor before the timeline's.
        const auto origin = drag.startBeats - drag.offsetBeats;
        // A block longer than its pattern still starts inside it.
        start = std::clamp(at,
                           std::max(0.0, origin),
                           std::max(origin, std::min(end, origin + pattern->lengthBeats) - shortestBeats));
        offset = start - origin;
    }
    else
    {
        // Past the pattern's end the block draws on, the pattern repeating in
        // it, as FL.
        end = std::max(at, start + shortestBeats);
    }

    // To the pattern's end exactly is no length at all: the block follows its
    // pattern again, as one never cut does.
    const auto rest = pattern->lengthBeats - offset;
    const auto length = end - start;
    const auto kept =
        std::abs(length - rest) < epsilon ? std::optional<double>{} : std::optional<double>{length};

    if (placement->startBeats == start && placement->offsetBeats == offset && placement->lengthBeats == kept)
        return true;

    domain::ExecuteOptions options{};
    options.gesture = drag.gesture;
    static_cast<void>(
        bus_.execute(std::make_unique<domain::TrimPlacement>(drag.placement, start, offset, kept), options));
    return true;
}

bool CanvasPanel::edgeMouseUp()
{
    if (!blockEdge_.has_value())
        return false;
    static_cast<void>(bus_.endGesture(blockEdge_->gesture));
    const auto drag = std::move(*blockEdge_);
    blockEdge_.reset();
    if (drag.held.empty())
        return true;
    repaint();
    if (std::abs(drag.shiftBeats) < 1e-9)
        return true;

    // Each block keeps its start and its part of the pattern; to its
    // pattern's end exactly is no length at all, as for one block.
    std::vector<std::unique_ptr<domain::Command>> commands;
    for (const auto& one : drag.held)
    {
        const auto* placement = state_.findPlacement(one.placement);
        const auto* pattern = placement != nullptr ? state_.findPattern(placement->patternId) : nullptr;
        if (pattern == nullptr)
            continue;
        const auto length = one.played + drag.shiftBeats;
        const auto kept = std::abs(length - (pattern->lengthBeats - placement->offsetBeats)) < 1e-9
                              ? std::optional<double>{}
                              : std::optional<double>{length};
        commands.push_back(std::make_unique<domain::TrimPlacement>(
            placement->id, placement->startBeats, placement->offsetBeats, kept));
    }
    domain::GroupOptions group{};
    group.label = tr(drag.shiftBeats > 0.0 ? "allonger {1} blocs" : "raccourcir {1} blocs", commands.size());
    static_cast<void>(bus_.executeGroup(std::move(commands), group));
    return true;
}

double CanvasPanel::heldStretch(const Item& item) const
{
    if (!blockEdge_.has_value() || item.audio)
        return 0.0;
    const auto& held = blockEdge_->held;
    return std::any_of(held.begin(),
                       held.end(),
                       [&item](const BlockEdge::Held& one) { return one.placement.toString() == item.id; })
               ? blockEdge_->shiftBeats
               : 0.0;
}

// --- the cut ------------------------------------------------------------------------

bool CanvasPanel::sliceMouseDown(const juce::MouseEvent& event)
{
    if (tool_ != Tool::slice || event.mods.isRightButtonDown() || event.mods.isCtrlDown() ||
        !gridArea().contains(event.getPosition()))
        return false;

    const auto hit = itemAt(event.getPosition());
    if (!hit.has_value() || hit->audio)
        return false;
    const auto id = domain::PlacementId::parse(hit->id);
    if (!id)
        return false;

    cutAt(id.value(), snapNear(beatAtX(event.getPosition().getX()), event.mods));
    return true;
}

void CanvasPanel::cutAt(domain::PlacementId placementId, double beats)
{
    const auto* placement = state_.findPlacement(placementId);
    if (placement == nullptr)
        return;

    // A cut that would leave nothing on one side is no cut.
    const auto start = placement->startBeats;
    const auto end = start + state_.playedLength(*placement);
    if (beats < start + shortestBeats || beats > end - shortestBeats)
        return;

    // The left half keeps its place and loses its end; the right half is a
    // new laying of the same pattern, from where the cut fell into it.
    const auto right = domain::PlacementId::generate();
    std::vector<std::unique_ptr<domain::Command>> commands;
    commands.push_back(
        std::make_unique<domain::TrimPlacement>(placementId, start, placement->offsetBeats, beats - start));
    commands.push_back(std::make_unique<domain::PlacePattern>(
        right,
        placement->patternId,
        beats,
        placement->laneId,
        placement->offsetBeats + (beats - start),
        placement->lengthBeats.has_value() ? std::optional<double>{end - beats} : std::nullopt,
        placement->repeats));

    domain::GroupOptions group{};
    group.label = tr("couper un bloc");
    if (bus_.executeGroup(std::move(commands), group).ok())
    {
        selected_ = {Item{false, right.toString()}};
        handBlocks_ = selected_;
    }
    repaint();
}

} // namespace daw::ui
