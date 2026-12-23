// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/ui/model/NoteArrows.h"

#include <optional>
#include <vector>

#include <doctest/doctest.h>

namespace noteArrows = daw::ui::noteArrows;
using noteArrows::Arrow;

// The arrows on the picked notes of the unfolded piano roll:
// what each key asks, and when a step aside is refused.

namespace
{

constexpr double step = 0.25; // the grid of the piano roll, a sixteenth

} // namespace

TEST_CASE("the arrows up and down: a semitone, alone or with Shift as in FL, an octave with Ctrl")
{
    const auto up = noteArrows::ask(Arrow::up, false, false, false, step);
    REQUIRE(up.has_value());
    CHECK(up->semitones == 1);
    CHECK(up->beats == 0.0);

    const auto shiftUp = noteArrows::ask(Arrow::up, true, false, false, step);
    REQUIRE(shiftUp.has_value());
    CHECK(shiftUp->semitones == 1);
    CHECK(shiftUp->beats == 0.0);

    const auto shiftDown = noteArrows::ask(Arrow::down, true, false, false, step);
    REQUIRE(shiftDown.has_value());
    CHECK(shiftDown->semitones == -1);

    const auto ctrlDown = noteArrows::ask(Arrow::down, false, true, false, step);
    REQUIRE(ctrlDown.has_value());
    CHECK(ctrlDown->semitones == -12);

    // Nothing else: Ctrl with Shift, Alt.
    CHECK_FALSE(noteArrows::ask(Arrow::up, true, true, false, step).has_value());
    CHECK_FALSE(noteArrows::ask(Arrow::down, false, false, true, step).has_value());
}

TEST_CASE("the arrows left and right: a step aside, with Shift only")
{
    const auto right = noteArrows::ask(Arrow::right, true, false, false, step);
    REQUIRE(right.has_value());
    CHECK(right->semitones == 0);
    CHECK(right->beats == step);

    const auto left = noteArrows::ask(Arrow::left, true, false, false, step);
    REQUIRE(left.has_value());
    CHECK(left->semitones == 0);
    CHECK(left->beats == -step);

    // Alone; with Ctrl (FL's time selection); with Ctrl and Shift (FL's rotate);
    // with Alt (FL's nudge by a pixel): nothing, none of them asked for.
    CHECK_FALSE(noteArrows::ask(Arrow::left, false, false, false, step).has_value());
    CHECK_FALSE(noteArrows::ask(Arrow::right, false, true, false, step).has_value());
    CHECK_FALSE(noteArrows::ask(Arrow::right, true, true, false, step).has_value());
    CHECK_FALSE(noteArrows::ask(Arrow::left, true, false, true, step).has_value());
}

TEST_CASE("a step aside keeps every note in its pattern and its block's room, or moves none")
{
    // A room of four beats: a start goes from 0 to 3.75.
    CHECK(noteArrows::fits({{0.25, 4.0}}, -step, step));
    CHECK_FALSE(noteArrows::fits({{0.0, 4.0}}, -step, step));
    CHECK(noteArrows::fits({{3.5, 4.0}}, step, step));
    CHECK_FALSE(noteArrows::fits({{3.75, 4.0}}, step, step));

    // All or none: one note at the start holds the others back, not the other way.
    CHECK_FALSE(noteArrows::fits({{1.0, 4.0}, {0.0, 4.0}}, -step, step));
    CHECK(noteArrows::fits({{1.0, 4.0}, {0.0, 4.0}}, step, step));

    // Each note in its own block's room.
    CHECK_FALSE(noteArrows::fits({{1.0, 8.0}, {1.75, 2.0}}, step, step));

    // A note off the grid does not go before the start of its pattern.
    CHECK_FALSE(noteArrows::fits({{0.1, 4.0}}, -step, step));

    // A note already past its room may still come back toward it.
    CHECK(noteArrows::fits({{5.0, 4.0}}, -step, step));
    CHECK_FALSE(noteArrows::fits({{5.0, 4.0}}, step, step));
}

TEST_CASE("the room of a block: its own length's end, else the next block's start, in its pattern")
{
    // A whole block, the next one 8 beats on: the pattern's own end is not its room.
    CHECK(noteArrows::roomOf({0.0, std::nullopt, 8.0}) == 8.0);
    // The left half of a cut: it ends at its length, whatever follows it.
    CHECK(noteArrows::roomOf({0.0, 2.0, 12.0}) == 2.0);
    // The right half of a cut, from the beat 2 of its pattern: the next block, counted from there.
    CHECK(noteArrows::roomOf({2.0, std::nullopt, 10.0}) == 12.0);
    // A block with a length that starts inside its pattern.
    CHECK(noteArrows::roomOf({1.0, 3.0, 20.0}) == 4.0);
}

TEST_CASE("a block shows a note from where it starts in its pattern to the end of its own length")
{
    // A whole block shows every note from its start; one with a length, up to the end of it.
    CHECK(noteArrows::shows({0.0, std::nullopt, 8.0}, 5.0));
    CHECK(noteArrows::shows({0.0, 2.0, 12.0}, 1.75));
    // The left half of a cut does not show a note after the cut.
    CHECK_FALSE(noteArrows::shows({0.0, 2.0, 12.0}, 3.0));
    CHECK_FALSE(noteArrows::shows({0.0, 2.0, 12.0}, 2.0));
    // The right half, from the beat 2 of its pattern, does not show a note before.
    CHECK_FALSE(noteArrows::shows({2.0, std::nullopt, 10.0}, 1.0));
    CHECK(noteArrows::shows({2.0, std::nullopt, 10.0}, 2.0));
    CHECK(noteArrows::shows({2.0, std::nullopt, 10.0}, 6.0));
}

TEST_CASE("a note's room is the shortest among the blocks that show it, whichever picked it")
{
    // A pattern of one bar, laid twice side by side: the first block's room is 4 beats (the second
    // starts there), the second's 64. Both show the note: the shortest, 4, refuses it at the end.
    const std::vector<noteArrows::Block> twice{{0.0, std::nullopt, 4.0}, {0.0, std::nullopt, 64.0}};
    CHECK(noteArrows::shortestRoom(twice, 3.0) == 4.0);
    CHECK_FALSE(noteArrows::fits({{3.75, noteArrows::shortestRoom(twice, 3.75)}}, step, step));
    CHECK(noteArrows::fits({{3.5, noteArrows::shortestRoom(twice, 3.5)}}, step, step));

    // A cut: the left half (to the beat 2) and the right half (from it, the next block 12 beats on).
    // A note in the left half is limited by the left half (2); a note in the right half, which the
    // left half does not show, by the right half alone, to the end of its own half (14).
    const std::vector<noteArrows::Block> cut{{0.0, 2.0, 12.0}, {2.0, std::nullopt, 12.0}};
    CHECK(noteArrows::shortestRoom(cut, 1.0) == 2.0);
    CHECK(noteArrows::shortestRoom(cut, 6.25) == 14.0);
    // A whole block of the same pattern shows the note too, and limits it.
    const std::vector<noteArrows::Block> withWhole{
        {0.0, 2.0, 12.0}, {2.0, std::nullopt, 12.0}, {0.0, std::nullopt, 8.0}};
    CHECK(noteArrows::shortestRoom(withWhole, 6.25) == 8.0);

    // One block: its own room. None showing the note: no room.
    CHECK(noteArrows::shortestRoom({{0.0, std::nullopt, 8.0}}, 1.0) == 8.0);
    CHECK(noteArrows::shortestRoom({{0.0, 2.0, 12.0}}, 3.0) == 0.0);
    CHECK(noteArrows::shortestRoom({}, 1.0) == 0.0);
}

TEST_CASE("a drag takes a note a step before its room, and never takes back a note already past it")
{
    // Inside its room: up to a step before it.
    CHECK(noteArrows::furthest(1.0, 4.0, step) == 3.75);
    // Already past its room (a note written in the second block of a pattern laid twice): it stays
    // where it is at most, it is not pulled back to the room by a pixel of drag.
    CHECK(noteArrows::furthest(5.0, 4.0, step) == 5.0);
    // At the last step: where it is.
    CHECK(noteArrows::furthest(3.75, 4.0, step) == 3.75);
}

TEST_CASE("notes already past their room follow the group, which stops when the notes inside reach it")
{
    // A note past its room (the second block of a
    // pattern laid twice, a note written there past the end of the first) does not count; the group
    // moves, the gap between its notes kept, until a note inside reaches its room.
    CHECK(noteArrows::fits({{5.0, 4.0}, {1.0, 4.0}}, step, step));
    CHECK_FALSE(noteArrows::fits({{5.0, 4.0}, {3.75, 4.0}}, step, step));
    CHECK(noteArrows::fits({{5.0, 4.0}, {3.5, 4.0}}, step, step));

    // Every note past its room: none moves to the right.
    CHECK_FALSE(noteArrows::fits({{5.0, 4.0}, {6.0, 4.0}}, step, step));
    CHECK_FALSE(noteArrows::fits({{5.0, 4.0}}, step, step));

    // To the left they all come back toward it, as before.
    CHECK(noteArrows::fits({{5.0, 4.0}, {1.0, 4.0}}, -step, step));
    CHECK_FALSE(noteArrows::fits({{5.0, 4.0}, {0.0, 4.0}}, -step, step));
}

TEST_CASE("how far a group may go to the right: the notes inside decide, none inside means none")
{
    // The notes inside: the least of their rooms (a step before it, minus where they are).
    CHECK(noteArrows::groupReach({{1.0, 4.0}, {2.5, 4.0}}, step) == 1.25);
    // A note past its room does not count: the group goes on by the inside one's reach.
    CHECK(noteArrows::groupReach({{5.0, 4.0}, {1.0, 4.0}}, step) == 2.75);
    // At the last step: none.
    CHECK(noteArrows::groupReach({{3.75, 4.0}}, step) == 0.0);
    // Every note past its room, or none: it goes nowhere.
    CHECK(noteArrows::groupReach({{5.0, 4.0}, {6.0, 4.0}}, step) == 0.0);
    CHECK(noteArrows::groupReach({}, step) == 0.0);
}
