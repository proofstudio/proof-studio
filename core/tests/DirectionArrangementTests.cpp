// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "TestSupport.h"
#include "daw/domain/commands/AddNote.h"
#include "daw/domain/commands/DirectionCommands.h"
#include "daw/domain/commands/PatternCommands.h"
#include "daw/domain/commands/TempoCommands.h"
#include "daw/domain/commands/TrackCommands.h"
#include "daw/domain/direction/Arrangement.h"
#include "daw/domain/generation/Continuation.h"
#include "daw/domain/serialization/Json.h"

#include <algorithm>
#include <array>
#include <memory>
#include <string>

#include <doctest/doctest.h>

using namespace daw::domain;

namespace
{

// A project of four channels named as a person names them — the mix reads
// their roles from the names — and a pattern each, of known lengths; the
// kick and the voice already laid at the start.
struct Song
{
    daw::testing::Harness harness;
    PatternId kick = PatternId::generate();
    PatternId bass = PatternId::generate();
    PatternId chords = PatternId::generate();
    PatternId voice = PatternId::generate();
    PlacementId kickLaid = PlacementId::generate();
    PlacementId voiceLaid = PlacementId::generate();

    Song()
    {
        const auto channel = [this](const char* name, PatternId pattern, double length)
        {
            const auto track = TrackId::generate();
            REQUIRE(harness.bus.execute(std::make_unique<AddTrack>(track, name)).ok());
            REQUIRE(harness.bus.execute(std::make_unique<CreatePattern>(pattern, name, length)).ok());
            const auto clip = ClipId::generate();
            REQUIRE(harness.bus.execute(std::make_unique<AddPatternTrack>(pattern, clip, track)).ok());
            Note note{}; // a pattern without a note is never laid
            note.id = NoteId::generate();
            REQUIRE(harness.bus.execute(std::make_unique<AddNote>(clip, note)).ok());
        };
        channel("Kick", kick, 4.0);
        channel("Basse", bass, 8.0);
        channel("Accords", chords, 16.0);
        channel("Voix", voice, 4.0);
        REQUIRE(harness.bus.execute(std::make_unique<PlacePattern>(kickLaid, kick, 0.0)).ok());
        REQUIRE(harness.bus.execute(std::make_unique<PlacePattern>(voiceLaid, voice, 0.0)).ok());
    }

    // 120 BPM, a bar is 2 s. A: drums and the rest, 8 bars; B: everything;
    // A again (bass at 0.2: its mean with the first A stays under half); C,
    // three bars of everything, 12 dB under B.
    void refer(bool withTempo = true)
    {
        direction::Reference reference;
        reference.reading.name = "ref.wav";
        reference.reading.digest = std::string(64, 'a');
        reference.reading.seconds = 54.0;
        if (withTempo)
            reference.reading.bpm = 120.0;
        const auto section =
            [&](double from, double to, char label, std::array<double, 4> activity, double db)
        {
            direction::Section made;
            made.fromSeconds = from;
            made.toSeconds = to;
            made.label = label;
            made.activity = activity;
            made.loudnessDb = db;
            reference.reading.sections.push_back(made);
        };
        section(0.0, 16.0, 'A', {0.0, 1.0, 0.0, 1.0}, -10.0);
        section(16.0, 32.0, 'B', {1.0, 1.0, 1.0, 1.0}, -8.0);
        section(32.0, 48.0, 'A', {0.0, 0.8, 0.2, 0.9}, -10.0);
        section(48.0, 54.0, 'C', {0.0, 1.0, 1.0, 1.0}, -20.0);
        direction::Direction wanted;
        wanted.references.push_back(reference);
        REQUIRE(harness.bus.execute(std::make_unique<SetDirection>(wanted)).ok());
    }

    [[nodiscard]] std::vector<direction::Laying> laid(PatternId pattern, double from, double to) const
    {
        std::vector<direction::Laying> out;
        for (const auto& laying : arrangement.laid)
            if (laying.pattern == pattern && laying.startBeats >= from && laying.startBeats < to)
                out.push_back(laying);
        return out;
    }

    direction::Arrangement arrangement;
};

} // namespace

TEST_CASE("Arranged like the reference: each section plays the patterns whose stem plays there")
{
    Song song;
    song.refer();
    song.arrangement = direction::arrangeLikeReference(song.harness.state);
    REQUIRE(song.arrangement.refused.empty());
    REQUIRE(song.arrangement.sections.size() == 4);

    // A, bars 1 to 8: the kick in whole blocks, the chords; no bass.
    CHECK(song.laid(song.kick, 0.0, 32.0).size() == 8);
    CHECK(song.laid(song.chords, 0.0, 32.0).size() == 2);
    CHECK(song.laid(song.bass, 0.0, 32.0).empty());
    // B: everything.
    CHECK(song.laid(song.bass, 32.0, 64.0).size() == 4);
    // The second A makes the same choice as the first.
    CHECK(song.laid(song.bass, 64.0, 96.0).empty());
    CHECK(song.laid(song.kick, 64.0, 96.0).size() == 8);
    // C, 12 dB under B: half kept, the bass first taken off; the chords' last
    // block cut at the section's end.
    CHECK(song.arrangement.sections[3].quieter);
    CHECK(song.laid(song.bass, 96.0, 200.0).empty());
    CHECK(song.laid(song.kick, 96.0, 200.0).size() == 3);
    const auto chordsInC = song.laid(song.chords, 96.0, 200.0);
    REQUIRE(chordsInC.size() == 1);
    REQUIRE(chordsInC.front().lengthBeats.has_value());
    CHECK(*chordsInC.front().lengthBeats == doctest::Approx(12.0));

    // The voice arranges nothing and stays; the kick's old block goes.
    CHECK(song.laid(song.voice, 0.0, 200.0).empty());
    CHECK(song.arrangement.removed == std::vector<PlacementId>{song.kickLaid});
    CHECK(song.arrangement.said[0] == "A, mesures 1 à 8 : Kick, Accords.");
    CHECK(song.arrangement.said[3] ==
          "C, mesures 25 à 27 : Kick, Accords ; plus calme : sans Basse (basse).");
}

TEST_CASE("Arranged like the reference: one group, undone to the byte")
{
    Song song;
    song.refer();
    const auto before = json::write(song.harness.state.toValue());
    song.arrangement = direction::arrangeLikeReference(song.harness.state);
    GroupOptions group{};
    group.label = "arranger comme la référence";
    REQUIRE(song.harness.bus.executeGroup(direction::commandsOf(song.arrangement), group).ok());

    const auto& placed = song.harness.state.arrangement();
    CHECK(placed.size() == song.arrangement.laid.size() + 1); // the voice's block stays
    CHECK(std::any_of(
        placed.begin(), placed.end(), [&song](const Placement& item) { return item.id == song.voiceLaid; }));
    CHECK(song.harness.state.playedLength(placed.back()) == doctest::Approx(12.0));

    REQUIRE(song.harness.bus.undo().ok());
    CHECK(json::write(song.harness.state.toValue()) == before);
}

// One drum part, the same everywhere, whatever the reference's stems say.
TEST_CASE("Arranged like the reference: one drum pattern, none empty, none waiting for Garder")
{
    Song song;
    auto& bus = song.harness.bus;
    const auto pattern = [&bus](const char* channel, std::size_t hits)
    {
        const auto track = TrackId::generate();
        const auto made = PatternId::generate();
        const auto clip = ClipId::generate();
        REQUIRE(bus.execute(std::make_unique<AddTrack>(track, channel)).ok());
        REQUIRE(bus.execute(std::make_unique<CreatePattern>(made, channel, 4.0)).ok());
        REQUIRE(bus.execute(std::make_unique<AddPatternTrack>(made, clip, track)).ok());
        for (std::size_t hit = 0; hit < hits; ++hit)
        {
            Note note{};
            note.id = NoteId::generate();
            note.startBeats = static_cast<double>(hit) * 0.25;
            note.lengthBeats = 0.25;
            REQUIRE(bus.execute(std::make_unique<AddNote>(clip, note)).ok());
        }
        return std::pair{made, track};
    };
    // A drum pattern denser than the Song's kick (one note a bar), an empty one, and a transcription.
    const auto [hats, hatsTrack] = pattern("Hats", 8);
    const auto [empty, emptyTrack] = pattern("Accords 2", 0);
    const auto [heard, heardTrack] = pattern("Snare 2", 12);
    static_cast<void>(hatsTrack);
    static_cast<void>(emptyTrack);
    song.refer();

    song.arrangement = direction::arrangeLikeReference(song.harness.state, {heardTrack});
    REQUIRE(song.arrangement.refused.empty());
    for (const auto& section : song.arrangement.sections)
        for (const auto absent : {song.kick, empty, heard})
            CHECK(std::find(section.patterns.begin(), section.patterns.end(), absent) ==
                  section.patterns.end());
    CHECK(song.laid(hats, 0.0, 32.0).size() == 8); // the densest drums, alone
    CHECK(song.laid(song.chords, 0.0, 32.0).size() == 2);
    // The kick left out was already laid: its block goes too, or two drum patterns would play together.
    CHECK(song.arrangement.removed == std::vector<PlacementId>{song.kickLaid});

    // Kept, the transcription is the denser: it alone plays the drums.
    song.arrangement = direction::arrangeLikeReference(song.harness.state);
    CHECK(song.laid(heard, 0.0, 32.0).size() == 8);
    CHECK(song.laid(hats, 0.0, 32.0).empty());
}

TEST_CASE("Arranged like the reference: a reference at another tempo says so")
{
    Song song;
    song.refer(); // 120 BPM
    REQUIRE(song.harness.bus
                .execute(std::make_unique<SetTempoPointBpm>(ProjectState::originTempoPointId(), 145.0))
                .ok());
    const auto arrangement = direction::arrangeLikeReference(song.harness.state);
    REQUIRE(arrangement.said.size() == arrangement.sections.size() + 1);
    CHECK(arrangement.said.back().rfind("La référence joue à 120 BPM, le projet à 145", 0) == 0);

    REQUIRE(song.harness.bus
                .execute(std::make_unique<SetTempoPointBpm>(ProjectState::originTempoPointId(), 120.0))
                .ok());
    CHECK(direction::arrangeLikeReference(song.harness.state).said.size() == arrangement.sections.size());
}

// The 612 notes of a transcription not yet kept made the song
// read in B-flat minor instead of A minor.
TEST_CASE("The key of the song leaves out a channel whose card still waits for Garder")
{
    daw::testing::Harness harness;
    auto& bus = harness.bus;
    const auto row = [&bus](const char* name, const std::vector<std::vector<int>>& chords, double length)
    {
        const auto track = TrackId::generate();
        const auto pattern = PatternId::generate();
        const auto clip = ClipId::generate();
        REQUIRE(bus.execute(std::make_unique<AddTrack>(track, name)).ok());
        REQUIRE(bus.execute(std::make_unique<CreatePattern>(pattern, name, 16.0)).ok());
        REQUIRE(bus.execute(std::make_unique<AddPatternTrack>(pattern, clip, track)).ok());
        for (std::size_t at = 0; at < chords.size(); ++at)
            for (const auto pitch : chords[at])
            {
                Note note{};
                note.id = NoteId::generate();
                note.pitch = pitch;
                note.startBeats = static_cast<double>(at) * length;
                note.lengthBeats = length;
                REQUIRE(bus.execute(std::make_unique<AddNote>(clip, note)).ok());
            }
        return track;
    };
    // Am F C G, a bar each.
    row("Accords", {{45, 57, 60, 64}, {41, 57, 60, 65}, {48, 55, 60, 64}, {43, 55, 59, 62}}, 4.0);
    // The transcription: B-flat minor, sixteen notes a bar for four bars.
    std::vector<std::vector<int>> heard;
    for (int step = 0; step < 64; ++step)
        heard.push_back({std::array{58, 61, 65, 66, 68, 70, 73, 77}[static_cast<std::size_t>(step % 8)]});
    const auto transcribed = row("morceau · notes", heard, 0.25);

    const generation::Key aMinor{9, generation::Mode::minor};
    CHECK(generation::keyOfSong(harness.state) != aMinor);
    CHECK(generation::keyOfSong(harness.state, {transcribed}) == aMinor);
}

TEST_CASE("Arranged like the reference: without a reference or a tempo, nothing is guessed")
{
    Song song;
    CHECK_FALSE(direction::arrangeLikeReference(song.harness.state).refused.empty());
    song.refer(false);
    const auto refused = direction::arrangeLikeReference(song.harness.state);
    CHECK(refused.laid.empty());
    CHECK(refused.refused.find("tempo") != std::string::npos);
}
