// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "TestSupport.h"
#include "daw/domain/commands/NoteCommands.h"
#include "daw/domain/commands/PatternCommands.h"
#include "daw/ui/model/PatternFit.h"

#include <memory>
#include <vector>

#include <doctest/doctest.h>

using namespace daw::domain;
using namespace daw::ui;

namespace
{

// A pattern of four bars, one row, one note on the first beat.
struct Sketch
{
    ProjectState state;
    CommandRegistry registry{CommandRegistry::withBuiltinCommands()};
    CommandBus bus{state, registry};
    TrackId synth{TrackId::generate()};
    PatternId pattern{PatternId::generate()};
    ClipId row{ClipId::generate()};
    NoteId first{NoteId::generate()};

    Sketch()
    {
        REQUIRE(bus.execute(std::make_unique<AddTrack>(synth, "Synth", 0.0)).ok());
        REQUIRE(bus.execute(std::make_unique<CreatePattern>(pattern, "", 16.0)).ok());
        REQUIRE(bus.execute(std::make_unique<AddPatternTrack>(pattern, row, synth)).ok());
        REQUIRE(bus.execute(std::make_unique<AddNote>(row, noteAt(0.0, 1.0, first))).ok());
    }

    static Note noteAt(double start, double length, NoteId id = NoteId::generate())
    {
        Note note{};
        note.id = id;
        note.pitch = 60;
        note.startBeats = start;
        note.lengthBeats = length;
        return note;
    }

    // Runs a hand edit the way the canvas does: fitted, in one group.
    void edit(std::vector<std::unique_ptr<Command>> commands)
    {
        patternFit::fitLengths(state, commands);
        GroupOptions group{};
        group.label = "geste";
        REQUIRE(bus.executeGroup(std::move(commands), group).ok());
    }

    [[nodiscard]] double length() const { return state.findPattern(pattern)->lengthBeats; }
};

std::vector<std::unique_ptr<Command>> one(std::unique_ptr<Command> command)
{
    std::vector<std::unique_ptr<Command>> commands;
    commands.push_back(std::move(command));
    return commands;
}

} // namespace

TEST_CASE("a pattern lasts one bar at least, past it to the raw end of its last note, never rounded")
{
    // Six beats stay six.
    Pattern pattern{};
    pattern.lengthBeats = 16.0;
    CHECK(patternFit::fittedLength(pattern, 4.0) == 16.0);

    Clip clip{};
    clip.notes.push_back(Sketch::noteAt(0.0, 0.25));
    pattern.clips.push_back(clip);
    CHECK(patternFit::fittedLength(pattern, 4.0) == 4.0);
    CHECK(patternFit::fittedLength(pattern, 3.0) == 3.0);

    pattern.clips.front().notes.push_back(Sketch::noteAt(4.0, 2.0));
    CHECK(patternFit::fittedLength(pattern, 4.0) == 6.0);
    CHECK(patternFit::fittedLength(pattern, 3.0) == 6.0);

    pattern.clips.front().notes.push_back(Sketch::noteAt(6.0, 0.25));
    CHECK(patternFit::fittedLength(pattern, 4.0) == 6.25);
}

TEST_CASE("a note written past the end lengthens its pattern, and one Ctrl+Z gives both back")
{
    Sketch sketch;
    sketch.edit(one(std::make_unique<AddNote>(sketch.row, Sketch::noteAt(17.0, 0.5))));
    CHECK(sketch.length() == 17.5);

    REQUIRE(sketch.bus.undo().ok());
    CHECK(sketch.length() == 16.0);
    CHECK(sketch.state.findPattern(sketch.pattern)->clips.front().notes.size() == 1);
}

TEST_CASE("a note taken away shortens the pattern to the end of the last one left, a bar at least")
{
    Sketch sketch;
    const auto late = NoteId::generate();
    sketch.edit(one(std::make_unique<AddNote>(sketch.row, Sketch::noteAt(6.0, 1.0, late))));
    CHECK(sketch.length() == 7.0);
    sketch.edit(one(std::make_unique<RemoveNote>(sketch.row, late)));
    CHECK(sketch.length() == 4.0);
    sketch.edit(one(std::make_unique<RemoveNote>(sketch.row, sketch.first)));
    CHECK(sketch.length() == 4.0);
}

TEST_CASE("a length set by hand is no longer moved by the notes")
{
    Sketch sketch;
    REQUIRE(sketch.bus.execute(std::make_unique<SetPatternLength>(sketch.pattern, 8.0, true)).ok());
    auto past = one(std::make_unique<AddNote>(sketch.row, Sketch::noteAt(9.0, 1.0)));
    patternFit::fitLengths(sketch.state, past);
    CHECK(past.size() == 1);
}

TEST_CASE("an edit that leaves the length fitting adds nothing, and one the copy refuses is left alone")
{
    Sketch sketch;
    auto inside = one(std::make_unique<AddNote>(sketch.row, Sketch::noteAt(15.0, 1.0)));
    patternFit::fitLengths(sketch.state, inside);
    CHECK(inside.size() == 1);

    auto refused = one(std::make_unique<RemoveNote>(sketch.row, NoteId::generate()));
    patternFit::fitLengths(sketch.state, refused);
    CHECK(refused.size() == 1);
}
