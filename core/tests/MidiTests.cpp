// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "TestSupport.h"
#include "daw/domain/commands/AddNote.h"
#include "daw/domain/commands/LaneCommands.h"
#include "daw/domain/commands/PatternCommands.h"
#include "daw/domain/commands/TempoCommands.h"
#include "daw/domain/midi/Midi.h"
#include "daw/domain/serialization/Json.h"

#include <memory>
#include <string>
#include <vector>

#include <doctest/doctest.h>

using namespace daw::domain;

namespace
{

Note note(double start, double length, int pitch, int velocity)
{
    Note out{};
    out.id = NoteId::generate();
    out.startBeats = start;
    out.lengthBeats = length;
    out.pitch = pitch;
    out.velocity = velocity;
    return out;
}

// A four-beat pattern on the harness's track: a note at 0 and one at 3.
struct Written
{
    daw::testing::Harness harness;
    PatternId pattern{PatternId::generate()};
    ClipId row{ClipId::generate()};

    Written()
    {
        REQUIRE(harness.bus.execute(std::make_unique<CreatePattern>(pattern, "Groove", 4.0)).ok());
        REQUIRE(harness.bus.execute(std::make_unique<AddPatternTrack>(pattern, row, harness.trackId)).ok());
        REQUIRE(harness.bus.execute(std::make_unique<AddNote>(row, note(0.0, 1.0, 60, 100))).ok());
        REQUIRE(harness.bus.execute(std::make_unique<AddNote>(row, note(3.0, 1.0, 67, 40))).ok());
    }

    void place(double start, double offset, std::optional<double> length, bool repeats)
    {
        REQUIRE(harness.bus
                    .execute(std::make_unique<PlacePattern>(
                        PlacementId::generate(), pattern, start, LaneId{}, offset, length, repeats))
                    .ok());
    }
};

std::vector<double> starts(const midi::Track& track)
{
    std::vector<double> out;
    for (const auto& played : track.notes)
        out.push_back(played.startBeats);
    return out;
}

midi::Laying layingOf(midi::Song song)
{
    midi::Laying out;
    out.song = std::move(song);
    out.name = "groove";
    out.atBeats = 8.0;
    for (const auto& track : out.song.tracks)
    {
        if (track.notes.empty())
            continue; // a track with no note gets no channel, as the canvas lays it
        out.tracks.push_back(TrackId::generate());
        out.inserts.push_back(TrackId::generate());
        out.rows.push_back(ClipId::generate());
        for (std::size_t index = 0; index < track.notes.size(); ++index)
            out.noteIds.push_back(NoteId::generate());
    }
    out.pattern = PatternId::generate();
    out.placement = PlacementId::generate();
    for (std::size_t index = 1; index < out.song.tempo.size(); ++index)
        out.tempoIds.push_back(TempoPointId::generate());
    return out;
}

} // namespace

TEST_CASE("midi: a pattern exported from its start, one track per channel, the velocity kept")
{
    Written project;
    const auto song = midi::ofPattern(project.harness.state, project.pattern);
    REQUIRE(song.tracks.size() == 1);
    CHECK(song.tracks[0].name == "Piste 1");
    CHECK(starts(song.tracks[0]) == std::vector<double>{0.0, 3.0});
    CHECK(song.tracks[0].notes[1].velocity == 40);
    CHECK(song.tracks[0].notes[1].pitch == 67);
    REQUIRE(song.tempo.size() == 1);
    CHECK(song.tempo[0].beatsPerMinute == doctest::Approx(project.harness.state.tempoAt(0.0)));
}

TEST_CASE("midi: the song unfolds each block as the engine plays it")
{
    Written project;
    project.place(0.0, 0.0, std::nullopt, false); // the whole pattern
    project.place(8.0, 0.0, 10.0, true);          // played again, cut at 10 beats
    project.place(20.0, 2.0, 1.5, false);         // from beat 2, for 1.5 beats: the note at 3 alone

    const auto song = midi::ofSong(project.harness.state);
    REQUIRE(song.tracks.size() == 1);
    CHECK(starts(song.tracks[0]) == std::vector<double>{0.0, 3.0, 8.0, 11.0, 12.0, 15.0, 16.0, 21.0});
    // A note is cut at its block's end: the one at 3 in the third block lasts half a beat, not 1.
    CHECK(song.tracks[0].notes.back().lengthBeats == doctest::Approx(0.5));
    CHECK(song.signature.numerator == project.harness.state.timeSignature().numerator);
}

TEST_CASE("midi: a silenced line is not exported, as it is not played")
{
    Written project;
    project.place(0.0, 0.0, std::nullopt, false);
    const auto other = LaneId::generate();
    REQUIRE(project.harness.bus.execute(std::make_unique<CreateLane>(other, "Autre", 1)).ok());
    REQUIRE(project.harness.bus
                .execute(std::make_unique<PlacePattern>(PlacementId::generate(), project.pattern, 8.0, other))
                .ok());
    REQUIRE(project.harness.bus.execute(std::make_unique<SetLaneMuted>(other, true)).ok());

    const auto song = midi::ofSong(project.harness.state);
    REQUIRE(song.tracks.size() == 1);
    CHECK(starts(song.tracks[0]) == std::vector<double>{0.0, 3.0});
}

TEST_CASE("midi: a block that does not repeat is silent past its pattern")
{
    Written project;
    project.place(0.0, 0.0, 12.0, false);
    const auto song = midi::ofSong(project.harness.state);
    REQUIRE(song.tracks.size() == 1);
    CHECK(starts(song.tracks[0]) == std::vector<double>{0.0, 3.0});
}

TEST_CASE("midi: a file laid in an empty project, its tempo and meter taken, one Ctrl+Z")
{
    daw::testing::Harness harness;
    midi::Song song;
    song.tempo = {TempoPoint{{}, 0.0, 140.0}, TempoPoint{{}, 16.0, 70.0}};
    song.signature = TimeSignature{6, 8};
    song.tracks = {midi::Track{"Lead", {note(0.0, 0.5, 72, 90), note(5.0, 1.5, 74, 110)}},
                   midi::Track{"Vide", {}},
                   midi::Track{"", {note(1.0, 1.0, 36, 127)}}};
    const auto laying = layingOf(song);
    REQUIRE(midi::takesTempo(harness.state));

    const auto before = json::write(harness.state.toValue());
    const auto depth = harness.bus.undoDepth();
    auto commands = midi::commandsFor(harness.state, laying);
    REQUIRE(commands.ok());
    GroupOptions group{};
    group.label = midi::groupLabel("groove.mid");
    REQUIRE(harness.bus.executeGroup(std::move(commands).value(), group).ok());

    const auto* pattern = harness.state.findPattern(laying.pattern);
    REQUIRE(pattern != nullptr);
    CHECK(pattern->name == "groove");
    CHECK(pattern->clips.size() == 2); // the empty track has no channel
    CHECK(pattern->lengthBeats == doctest::Approx(6.5));
    CHECK(harness.state.findTrack(laying.tracks[0])->name == "Lead");
    CHECK(harness.state.findTrack(laying.tracks[1])->name == "MIDI 2");
    const auto* lead = pattern->findClipForTrack(laying.tracks[0]);
    REQUIRE(lead != nullptr);
    REQUIRE(lead->notes.size() == 2);
    CHECK(lead->notes[1].velocity == 110);
    CHECK(harness.state.findPlacement(laying.placement)->startBeats == doctest::Approx(8.0));
    CHECK(harness.state.tempoAt(0.0) == doctest::Approx(140.0));
    CHECK(harness.state.tempoAt(30.0) == doctest::Approx(70.0));
    CHECK(harness.state.timeSignature().denominator == 8);

    CHECK(harness.bus.undoDepth() == depth + 1);
    REQUIRE(harness.bus.undo().ok());
    CHECK(json::write(harness.state.toValue()) == before);
}

TEST_CASE("midi: a project that already plays keeps its tempo and meter")
{
    Written project;
    const auto tempo = project.harness.state.tempoAt(0.0);
    midi::Song song;
    song.tempo = {TempoPoint{{}, 0.0, tempo + 33.0}};
    song.signature = TimeSignature{3, 4};
    song.tracks = {midi::Track{"Basse", {note(0.0, 1.0, 40, 100)}}};
    REQUIRE_FALSE(midi::takesTempo(project.harness.state));

    auto commands = midi::commandsFor(project.harness.state, layingOf(song));
    REQUIRE(commands.ok());
    GroupOptions group{};
    group.label = midi::groupLabel("basse.mid");
    const auto laid = project.harness.bus.executeGroup(std::move(commands).value(), group);
    const auto why = laid.ok() ? std::string{} : laid.error().message;
    INFO(why);
    REQUIRE(laid.ok());
    CHECK(project.harness.state.tempoAt(0.0) == doctest::Approx(tempo));
    CHECK(project.harness.state.timeSignature().numerator == 4);
}

TEST_CASE("midi: a file laid on the line under the pointer, its tempo on a point already there")
{
    daw::testing::Harness harness;
    const auto line = LaneId::generate();
    REQUIRE(harness.bus.execute(std::make_unique<CreateLane>(line, "Ligne", 0)).ok());
    const auto there = TempoPointId::generate();
    REQUIRE(harness.bus.execute(std::make_unique<InsertTempoPoint>(there, 24.0, 100.0)).ok());
    midi::Song song;
    song.tempo = {TempoPoint{{}, 0.0, 140.0}, TempoPoint{{}, 16.0, 70.0}}; // laid at 8: the second at 24
    song.tracks = {midi::Track{"Lead", {note(0.0, 1.0, 72, 90)}}};
    auto laying = layingOf(song);
    laying.lane = line;
    REQUIRE(midi::takesTempo(harness.state));

    auto commands = midi::commandsFor(harness.state, laying);
    REQUIRE(commands.ok());
    GroupOptions group{};
    group.label = midi::groupLabel("groove.mid");
    const auto laid = harness.bus.executeGroup(std::move(commands).value(), group);
    INFO((laid.ok() ? std::string{} : laid.error().message));
    REQUIRE(laid.ok());
    CHECK(harness.state.findPlacement(laying.placement)->laneId == line);
    CHECK(harness.state.tempoPoints().size() == 2);
    CHECK(harness.state.tempoAt(30.0) == doctest::Approx(70.0));
}

TEST_CASE("midi: a file with no note, or an identifier missing, lays nothing")
{
    daw::testing::Harness harness;
    midi::Song empty;
    empty.tempo = {TempoPoint{{}, 0.0, 120.0}};
    empty.tracks = {midi::Track{"Vide", {}}};
    CHECK_FALSE(midi::commandsFor(harness.state, layingOf(empty)).ok());

    midi::Song song = empty;
    song.tracks = {midi::Track{"Lead", {note(0.0, 1.0, 60, 100)}}};
    auto laying = layingOf(song);
    laying.noteIds.clear();
    CHECK_FALSE(midi::commandsFor(harness.state, laying).ok());
}
