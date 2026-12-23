// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/ui/model/NoteArrows.h"

#include <algorithm>

namespace daw::ui::noteArrows
{
namespace
{

// A start computed by additions of a step lands on the bound give or take this.
constexpr double tolerance = 1e-9;

} // namespace

std::optional<Ask> ask(Arrow arrow, bool shift, bool ctrl, bool alt, double step) noexcept
{
    // Ctrl with Shift (FL's rotate) and Alt (FL's nudge by a pixel) are not taken.
    if (alt || (shift && ctrl))
        return std::nullopt;
    switch (arrow)
    {
    case Arrow::up:
    case Arrow::down:
        return Ask{(arrow == Arrow::up ? 1 : -1) * (ctrl ? 12 : 1), 0.0};
    case Arrow::left:
    case Arrow::right:
        if (!shift)
            return std::nullopt;
        return Ask{0, arrow == Arrow::right ? step : -step};
    }
    return std::nullopt;
}

double roomOf(const Block& block) noexcept
{
    return block.offset + (block.length.has_value() ? *block.length : block.gapAfter);
}

bool shows(const Block& block, double start) noexcept
{
    if (start < block.offset - tolerance)
        return false;
    return !block.length.has_value() || start < block.offset + *block.length - tolerance;
}

double shortestRoom(const std::vector<Block>& blocks, double start) noexcept
{
    auto shortest = 0.0;
    auto any = false;
    for (const auto& block : blocks)
    {
        if (!shows(block, start))
            continue;
        shortest = any ? std::min(shortest, roomOf(block)) : roomOf(block);
        any = true;
    }
    return shortest;
}

double furthest(double start, double room, double step) noexcept
{
    return std::max(start, room - step);
}

double groupReach(const std::vector<Held>& notes, double step) noexcept
{
    auto reach = 0.0;
    auto any = false;
    for (const auto& note : notes)
    {
        const auto left = note.room - step - note.start;
        if (left < -tolerance)
            continue; // already past its room: it follows
        reach = any ? std::min(reach, left) : left;
        any = true;
    }
    return std::max(0.0, reach);
}

bool fits(const std::vector<Held>& notes, double beats, double step) noexcept
{
    if (beats > 0.0)
        return beats <= groupReach(notes, step) + tolerance;
    for (const auto& note : notes)
        if (beats < 0.0 && note.start + beats < -tolerance)
            return false;
    return true;
}

} // namespace daw::ui::noteArrows
