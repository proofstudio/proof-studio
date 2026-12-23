// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include <optional>
#include <vector>

namespace daw::ui::noteArrows
{

// The arrows on the picked notes of the unfolded piano roll, as FL's.
// Pure, so that each key is tested without a screen.
//
// Up and down: a semitone, with Shift as in FL, or alone (kept: a gesture learnt
// is not taken back, a difference from FL said in docs/gestes.md); an octave with
// Ctrl. Left and right: a step of the grid aside, with Shift only. Any other mix
// asks nothing, and the key goes on to whoever wants it.
enum class Arrow
{
    up,
    down,
    left,
    right,
};

struct Ask
{
    int semitones{0};
    double beats{0.0};
};

[[nodiscard]] std::optional<Ask> ask(Arrow arrow, bool shift, bool ctrl, bool alt, double step) noexcept;

// A block as the room of its notes sees it: where it starts in its pattern, the length
// it has of its own (the left half of a cut, a right edge pulled) if it has one, and
// the room before the next block on its line.
struct Block
{
    double offset{0.0};
    std::optional<double> length;
    double gapAfter{0.0};
};

// The room a block leaves a note, counted in its pattern: to the block's end when it has
// a length of its own, else up to the next block on its line. Never the pattern's own
// end: it follows its last note, and a room that grew with it would let a long note creep
// on, step by step, past the next block.
[[nodiscard]] double roomOf(const Block& block) noexcept;

// Whether a block shows a note that starts there in its pattern: from where the block
// starts in the pattern to the end of its own length if it has one, else without end (the
// room of such a block is what limits it). The left half of a cut does not show a note after
// the cut: it does not limit it.
[[nodiscard]] bool shows(const Block& block, double start) noexcept;

// The room of a note whose pattern is laid several times: the shortest among the blocks
// that show it, so that a note leaves none of them, whichever block it was picked through. None when no block
// shows it.
[[nodiscard]] double shortestRoom(const std::vector<Block>& blocks, double start) noexcept;

// The furthest start a drag may bring a note to: a step before its room, and never
// less than where it is: a note already past its room is not taken back by the hand
// that drags it, it only refuses to go further (as Shift + right refuses to move it).
[[nodiscard]] double furthest(double start, double room, double step) noexcept;

// A picked note as a step aside, or a drag, moves it: where it starts in its pattern,
// and its room (shortestRoom at that start).
struct Held
{
    double start{0.0};
    double room{0.0};
};

// How far a group of notes may go to the right, the gap between them kept: the notes still inside their
// room decide, the least of the
// ways they have left to a step before it; a note already past its room does not count, it
// follows the group. With no note inside, none goes: 0.
[[nodiscard]] double groupReach(const std::vector<Held>& notes, double step) noexcept;

// Whether a step aside of `beats` keeps the group in its place: to the right, up to the reach
// of the notes inside (a note already past its room follows them; every note past, none
// moves); to the left, no note before the start of its pattern, and a note already past its
// room may come back toward it. All the notes move, or none.
[[nodiscard]] bool fits(const std::vector<Held>& notes, double beats, double step) noexcept;

} // namespace daw::ui::noteArrows
