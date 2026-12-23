// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "TestSupport.h"
#include "daw/domain/commands/AddNote.h"
#include "daw/domain/commands/PatternCommands.h"
#include "daw/domain/commands/TrackCommands.h"
#include "daw/ui/model/PatternCopy.h"

#include <memory>
#include <tuple>
#include <vector>

#include <doctest/doctest.h>

using namespace daw::domain;
namespace patternCopy = daw::ui::patternCopy;

namespace
{

// A pattern of two rows, a kick of four notes and a hat of two, laid twice.
struct Beat
{
    ProjectState state;
    CommandRegistry registry{CommandRegistry::withBuiltinCommands()};
    CommandBus bus{state, registry};
    PatternId pattern{PatternId::generate()};
    TrackId kick{TrackId::generate()};
    TrackId hat{TrackId::generate()};
    std::vector<PlacementId> placements{PlacementId::generate(), PlacementId::generate()};

    Beat()
    {
        std::vector<std::unique_ptr<Command>> commands;
        commands.push_back(std::make_unique<AddTrack>(kick, "Kick", 0.0));
        commands.push_back(std::make_unique<AddTrack>(hat, "Hat", 0.0));
        commands.push_back(std::make_unique<CreatePattern>(pattern, "Couplet", 16.0));
        const auto kickRow = ClipId::generate();
        const auto hatRow = ClipId::generate();
        commands.push_back(std::make_unique<AddPatternTrack>(pattern, kickRow, kick));
        commands.push_back(std::make_unique<AddPatternTrack>(pattern, hatRow, hat));
        for (int beat = 0; beat < 4; ++beat)
            commands.push_back(std::make_unique<AddNote>(kickRow, note(36, beat, 90)));
        commands.push_back(std::make_unique<AddNote>(hatRow, note(42, 0.5, 60)));
        commands.push_back(std::make_unique<AddNote>(hatRow, note(42, 1.5, 70)));
        commands.push_back(std::make_unique<PlacePattern>(placements[0], pattern, 0.0));
        commands.push_back(std::make_unique<PlacePattern>(placements[1], pattern, 16.0));
        GroupOptions group{};
        group.label = "beat";
        REQUIRE(bus.executeGroup(std::move(commands), group).ok());
    }

    static Note note(int pitch, double start, int velocity)
    {
        Note made{};
        made.id = NoteId::generate();
        made.pitch = pitch;
        made.startBeats = start;
        made.lengthBeats = 0.25;
        made.velocity = velocity;
        return made;
    }

    void run(patternCopy::Copy copy)
    {
        GroupOptions group{};
        group.label = "copie";
        REQUIRE(bus.executeGroup(std::move(copy.commands), group).ok());
    }
};

// The rows of a pattern by track: pitch, start and velocity of each note.
std::vector<std::vector<std::tuple<int, double, int>>> rowsOf(const Pattern& pattern)
{
    std::vector<std::vector<std::tuple<int, double, int>>> rows;
    for (const auto& clip : pattern.clips)
    {
        rows.emplace_back();
        for (const auto& note : clip.notes)
            rows.back().emplace_back(note.pitch, note.startBeats, note.velocity);
    }
    return rows;
}

} // namespace

TEST_CASE("a cloned pattern plays the same notes, under new identifiers, and one Ctrl+Z takes it back")
{
    Beat beat;
    const auto before = beat.state.patterns().size();
    auto copy = patternCopy::duplicate(beat.state, beat.pattern, "Couplet (copie)", true);
    const auto id = copy.patternId;
    beat.run(std::move(copy));

    const auto* source = beat.state.findPattern(beat.pattern);
    const auto* clone = beat.state.findPattern(id);
    REQUIRE(source != nullptr);
    REQUIRE(clone != nullptr);
    CHECK(clone->name == "Couplet (copie)");
    CHECK(clone->lengthBeats == source->lengthBeats);
    CHECK(rowsOf(*clone) == rowsOf(*source));
    CHECK(clone->clips.front().id != source->clips.front().id);
    CHECK(clone->clips.front().notes.front().id != source->clips.front().notes.front().id);

    REQUIRE(beat.bus.undo().ok());
    CHECK(beat.state.patterns().size() == before);
}

TEST_CASE("making a block unique lays a copy where it was and leaves the other block on the pattern")
{
    Beat beat;
    const auto* first = beat.state.findPlacement(beat.placements[0]);
    REQUIRE(first != nullptr);
    const auto lane = first->laneId;
    const auto lanes = beat.state.lanes().size();
    auto copy = patternCopy::makeUnique(beat.state, beat.placements[0], "Couplet (copie)");
    const auto id = copy.patternId;
    beat.run(std::move(copy));

    CHECK(beat.state.findPlacement(beat.placements[0]) == nullptr);
    REQUIRE(beat.state.findPlacement(beat.placements[1]) != nullptr);
    CHECK(beat.state.findPlacement(beat.placements[1])->patternId == beat.pattern);
    const auto laid = beat.state.placementsOf(id);
    REQUIRE(laid.size() == 1);
    CHECK(laid.front()->startBeats == 0.0);
    CHECK(laid.front()->laneId == lane);
    CHECK(beat.state.lanes().size() == lanes);
}
