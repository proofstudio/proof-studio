// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "daw/domain/Ids.h"
#include "daw/domain/project/ProjectState.h"

#include <map>

namespace daw::ui
{

// The colour of a track, and of a pattern, on every screen: the canvas, the
// channel rack, the mixer.
//
// Computed from the project, never kept in it: no field in ProjectState, no
// command, nothing in the history. A colour is a matter of the screen, like the
// theme; the same project shows the same colours on every machine because they
// are drawn from the identifiers, never from a position.
//
// A track takes the slot its identifier hashes to. When an earlier track of the
// list already has it, it takes the next free one, so that eight tracks show
// eight colours. The list goes down the lines of the canvas first:
// a line wears the colour of its first block, and never takes the colour of
// the line above nor its neighbour on the wheel (pink and coral), past eight
// tracks too; then the rack. Removing a track or moving a line can therefore
// move the colour of a later one: the price of telling neighbours apart
// without storing anything.
//
// A pattern wears the colour of the track of its first clip — "808" is the
// colour of the 808 track — and, empty, the slot of its own identifier;
// first on a line whose colour would be alike to the line above's (two drum
// patterns starting with the same kick), it takes a slot of its own.
class TrackColours
{
public:
    // The slots of tokens.json: color.track.fill.1 to .8, and soft.1 to .8.
    static constexpr int slots = 8;

    // Rebuilt from the project; cheap, called when the tracks changed.
    void refresh(const domain::ProjectState& state);

    // 1 to slots; a track the project does not have gets its own hash slot.
    [[nodiscard]] int ofTrack(domain::TrackId track) const;
    [[nodiscard]] int ofPattern(const domain::Pattern& pattern) const;

    // The slot an identifier hashes to, before any neighbour is considered.
    [[nodiscard]] static int preferred(const domain::Ulid& id);

    // Whether two slots are the same or neighbours on the wheel of hues.
    [[nodiscard]] static bool alike(int a, int b);

private:
    std::map<domain::TrackId, int> tracks_;
    // A pattern first on its line whose channel's colour is alike to the line above's: a slot of its own.
    std::map<domain::PatternId, int> patterns_;
};

} // namespace daw::ui
