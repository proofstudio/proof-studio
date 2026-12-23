// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/ui/panels/CanvasPanel.h"

#include <array>
#include <cmath>

// « Montre-moi »: what the guide asks the
// canvas, where a target is drawn and whether a step is done. It reads the
// screen as it is, and changes nothing: not even the view.

namespace daw::ui
{

namespace
{

bool same(const juce::String& a, const juce::String& b)
{
    return a.trim().equalsIgnoreCase(b.trim());
}

} // namespace

std::optional<int> CanvasPanel::guideLane(const juce::String& subject) const
{
    // A line by its label; else the line of a block of that pattern, the line renamed or shared.
    const auto& shown = content();
    for (std::size_t lane = 0; lane < shown.laneLabels.size(); ++lane)
    {
        if (same(shown.laneLabels[lane], subject))
            return static_cast<int>(lane);
    }
    for (const auto& block : shown.blocks)
    {
        if (!block.item.audio && block.lane >= 0 && same(block.label, subject))
            return block.lane;
    }
    return std::nullopt;
}

std::optional<juce::Rectangle<int>> CanvasPanel::guideSpot(std::string_view spot,
                                                           const juce::String& subject) const
{
    const auto grid = gridArea();
    const auto visible = [&grid](juce::Rectangle<int> area) -> std::optional<juce::Rectangle<int>>
    {
        // A part out of the grid's rows is out of sight: the person scrolls to it.
        if (area.isEmpty() || area.getBottom() <= grid.getY() || area.getY() >= grid.getBottom())
            return std::nullopt;
        return area;
    };

    if (spot == "tool")
    {
        static const std::array<juce::String, 4> letters{"P", "B", "C", "E"};
        for (std::size_t index = 0; index < letters.size(); ++index)
        {
            if (subject.isEmpty() || same(subject, letters[index]))
                return toolArea(index);
        }
        return std::nullopt;
    }
    if (spot == "line_name" || spot == "line")
    {
        const auto lane = subject.isEmpty() ? std::optional{0} : guideLane(subject);
        if (!lane.has_value() || *lane >= laneCount())
            return std::nullopt;
        const auto top = grid.getY() + laneTop(*lane) - firstLanePixel();
        const auto row = juce::Rectangle<int>{0, top, getWidth(), laneHeightOf(*lane)};
        const auto header = headerArea();
        return visible(spot == "line_name" ? row.withX(header.getX()).withWidth(header.getWidth())
                                           : row.withX(grid.getX()).withRight(grid.getRight()));
    }
    if (spot == "block" || spot == "clip")
    {
        for (const auto& block : content().blocks)
        {
            if (block.item.audio != (spot == "clip"))
                continue;
            if (subject.isEmpty() || same(block.label, subject) ||
                same(block.label.upToLastOccurrenceOf(".", false, false), subject))
                return visible(blockBounds(block, 0.0, 0).getIntersection(grid));
        }
        return std::nullopt;
    }
    if (spot == "ruler")
        return rulerArea();
    if (spot == "new_line")
        return freshLineArea();
    if (spot == "grid")
        return grid;
    if (spot == "roll")
    {
        if (const auto parts = rollParts(); parts.has_value())
            return parts->rows;
        return std::nullopt;
    }
    if (spot == "roll_notes") // the rows over the roll's first block in sight: where a note is written
    {
        const auto rolled = rolledBlock();
        return rolled.has_value() ? std::optional{rolled->second} : std::nullopt;
    }
    if (spot == "detach")
        return detachButtonBounds();
    return std::nullopt;
}

bool CanvasPanel::guideState(std::string_view state, const juce::String& subject) const
{
    if (state == "roll")
    {
        if (!roll_.has_value())
            return false;
        if (subject.isEmpty())
            return true;
        const auto* track = state_.findTrack(roll_->track);
        if (track != nullptr && same(juce::String::fromUTF8(track->name.c_str()), subject))
            return true;
        // A line named otherwise than its channel: its label, or a block of that pattern on it.
        const auto lane = guideLane(subject);
        const auto& shown = content();
        return lane.has_value() && *lane < static_cast<int>(shown.lanes.size()) &&
               shown.lanes[static_cast<std::size_t>(*lane)].id == roll_->lane;
    }
    if (state == "tool")
    {
        static const std::array<std::pair<const char*, Tool>, 4> tools{
            {{"P", Tool::draw}, {"B", Tool::paint}, {"C", Tool::slice}, {"E", Tool::select}}};
        for (const auto& [letter, tool] : tools)
        {
            if (same(subject, letter))
                return tool_ == tool;
        }
        return false;
    }
    if (state == "chosen")
        return !selected_.empty() || !pickedNotes_.empty();
    if (state == "humanizing")
        return humanizing();
    if (state == "zoomed")
        return guideZoom_ > 0.0 && std::abs(beatWidth() - guideZoom_) > 0.5;
    if (state == "separating")
        return stems_.stage() == StemHost::Stage::separating || stems_.stage() == StemHost::Stage::installing;
    if (state == "detached")
        return rollWindow_.detached();
    return false;
}

std::optional<std::pair<const CanvasPanel::Block*, juce::Rectangle<int>>> CanvasPanel::rolledBlock() const
{
    const auto parts = rollParts();
    if (!parts.has_value())
        return std::nullopt;
    for (const auto& block : content().blocks)
    {
        if (block.item.audio || block.lane < 0 || lineId(block.lane) != roll_->lane)
            continue;
        const auto drawn = blockBounds(block, 0.0, 0);
        const auto over =
            parts->rows.getIntersection(parts->rows.withX(drawn.getX()).withWidth(drawn.getWidth()));
        if (!over.isEmpty())
            return std::pair{&block, over};
    }
    return std::nullopt;
}

void CanvasPanel::guideStay(bool stay)
{
    guideStays_ = stay;
    if (stay)
        pageTurn_.reset();
}

void CanvasPanel::guideRoom()
{
    const auto rolled = rolledBlock();
    if (!rolled.has_value())
        return;
    const auto& block = *rolled->first;
    const auto wanted = static_cast<double>(gridArea().getWidth()) / (2.0 * block.length);
    setView(block.start, std::min(beatWidth(), wanted));
}

} // namespace daw::ui
