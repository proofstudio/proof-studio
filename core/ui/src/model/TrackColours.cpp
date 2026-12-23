// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/ui/model/TrackColours.h"

#include <array>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <optional>

namespace daw::ui
{

int TrackColours::preferred(const domain::Ulid& id)
{
    // FNV-1a over the random part of the ULID: the first six bytes are a
    // time, and tracks made in the same second would share them.
    std::uint32_t hash = 2166136261U;
    const auto& bytes = id.bytes();
    for (std::size_t index = 6; index < bytes.size(); ++index)
    {
        hash ^= bytes[index];
        hash *= 16777619U;
    }
    return static_cast<int>(hash % static_cast<std::uint32_t>(slots)) + 1;
}

bool TrackColours::alike(int a, int b)
{
    // The hues of the slots around the wheel: yellow, orange, coral, pink,
    // violet, blue, teal. Slate (8), a grey, is alike only to itself.
    constexpr std::array<int, slots + 1> place{-1, 0, 1, 5, 4, 3, 6, 2, -1};
    if (a == b)
        return true;
    if (a < 1 || b < 1 || a > slots || b > slots || place.at(static_cast<std::size_t>(a)) < 0 ||
        place.at(static_cast<std::size_t>(b)) < 0)
        return false;
    const auto apart =
        std::abs(place.at(static_cast<std::size_t>(a)) - place.at(static_cast<std::size_t>(b)));
    return apart == 1 || apart == slots - 2;
}

void TrackColours::refresh(const domain::ProjectState& state)
{
    tracks_.clear();
    std::array<bool, slots> taken{};
    int used = 0;

    // From its own slot on, the first free one that is not alike to the
    // colour to avoid; else any one that is not alike (five always are): a line
    // told apart from the one above comes before eight distinct colours.
    const auto give = [&](domain::TrackId track, int avoid)
    {
        if (const auto found = tracks_.find(track); found != tracks_.end())
            return found->second;
        const auto own = preferred(track.value());
        auto slot = own;
        for (int pass = 0; pass < 2; ++pass)
        {
            const auto unused = pass == 0 && used < slots;
            const auto apart = avoid != 0;
            auto found = false;
            for (int step = 0; step < slots && !found; ++step)
            {
                const auto candidate = (own - 1 + step) % slots + 1;
                found = (!unused || !taken.at(static_cast<std::size_t>(candidate - 1))) &&
                        (!apart || !alike(candidate, avoid));
                if (found)
                    slot = candidate;
            }
            if (found)
                break;
        }
        if (used < slots && !taken.at(static_cast<std::size_t>(slot - 1)))
        {
            taken.at(static_cast<std::size_t>(slot - 1)) = true;
            ++used;
        }
        tracks_.insert_or_assign(track, slot);
        return slot;
    };

    // The lines from the top: each wears the colour of its first
    // block, never the one of the line above nor its neighbour on the wheel.
    // Each line's first block, in one pass (the rack refreshes at every row it paints): its track, or
    // the colour of an empty pattern.
    struct First
    {
        double start{std::numeric_limits<double>::max()};
        std::optional<domain::TrackId> track;
        std::optional<domain::PatternId> pattern;
    };
    std::map<domain::LaneId, First> firsts;
    for (const auto& placement : state.arrangement())
    {
        const auto on = placement.laneId.isNil() ? domain::ProjectState::laneOfPattern(placement.patternId)
                                                 : placement.laneId;
        const auto* pattern = state.findPattern(placement.patternId);
        if (auto& first = firsts[on]; pattern != nullptr && placement.startBeats < first.start)
            first =
                First{placement.startBeats,
                      pattern->clips.empty() ? std::nullopt : std::optional{pattern->clips.front().trackId},
                      pattern->id};
    }
    for (const auto& clip : state.audioClips())
        if (auto& first = firsts[clip.laneId]; clip.startBeats < first.start)
            first = First{clip.startBeats, clip.trackId, std::nullopt};

    patterns_.clear();
    auto above = 0;
    for (const auto& lane : state.lanes())
    {
        const auto found = firsts.find(lane.id);
        if (found == firsts.end())
        {
            above = 0;
            continue;
        }
        const auto& first = found->second;
        auto slot = first.track.has_value() ? give(*first.track, above) : preferred(first.pattern->value());
        // Its channel's colour alike to the line above (the same drums starting both): the pattern
        // takes one of its own, from its own slot on.
        if (first.pattern.has_value() && above != 0 && alike(slot, above))
        {
            const auto own = preferred(first.pattern->value());
            for (int step = 0; step < slots && alike(slot, above); ++step)
                slot = (own - 1 + step) % slots + 1;
            patterns_.insert_or_assign(*first.pattern, slot);
        }
        above = slot;
    }

    for (const auto& track : state.tracks())
        give(track.id, 0);
}

int TrackColours::ofTrack(domain::TrackId track) const
{
    const auto found = tracks_.find(track);
    return found != tracks_.end() ? found->second : preferred(track.value());
}

int TrackColours::ofPattern(const domain::Pattern& pattern) const
{
    if (const auto found = patterns_.find(pattern.id); found != patterns_.end())
        return found->second;
    return pattern.clips.empty() ? preferred(pattern.id.value()) : ofTrack(pattern.clips.front().trackId);
}

} // namespace daw::ui
