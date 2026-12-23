// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/engine/MidiFiles.h"

#include <juce_audio_basics/juce_audio_basics.h>

#include <doctest/doctest.h>

using namespace daw;

namespace
{

domain::Note note(double start, double length, int pitch, int velocity)
{
    domain::Note out{};
    out.startBeats = start;
    out.lengthBeats = length;
    out.pitch = pitch;
    out.velocity = velocity;
    return out;
}

struct TemporaryMidi
{
    juce::TemporaryFile file{".mid"};
    [[nodiscard]] const juce::File& path() const { return file.getFile(); }
};

} // namespace

TEST_CASE("midi file: what is written is read back, note by note, with the tempo map and the meter")
{
    domain::midi::Song song;
    song.tempo = {domain::TempoPoint{{}, 0.0, 93.0}, domain::TempoPoint{{}, 32.0, 140.0}};
    song.signature = domain::TimeSignature{6, 8};
    song.tracks = {domain::midi::Track{"808", {note(0.0, 1.5, 36, 127), note(2.25, 0.25, 43, 1)}},
                   domain::midi::Track{"Mélodie", {note(1.0 / 64.0, 1.0 / 64.0, 72, 64)}}};

    TemporaryMidi target;
    REQUIRE(engine::writeMidiFile(song, target.path()));
    const auto read = engine::readMidiFile(target.path());
    REQUIRE(read.has_value());

    REQUIRE(read->tempo.size() == 2);
    CHECK(read->tempo[0].beatsPerMinute == doctest::Approx(93.0).epsilon(0.001));
    CHECK(read->tempo[1].startBeats == doctest::Approx(32.0));
    CHECK(read->tempo[1].beatsPerMinute == doctest::Approx(140.0).epsilon(0.001));
    CHECK(read->signature.numerator == 6);
    CHECK(read->signature.denominator == 8);

    REQUIRE(read->tracks.size() == 2);
    CHECK(read->tracks[0].name == "808");
    CHECK(read->tracks[1].name == song.tracks[1].name); // a name beyond ASCII, kept to the byte
    REQUIRE(read->tracks[0].notes.size() == 2);
    for (std::size_t index = 0; index < 2; ++index)
    {
        const auto& wanted = song.tracks[0].notes[index];
        const auto& got = read->tracks[0].notes[index];
        CHECK(got.pitch == wanted.pitch);
        CHECK(got.velocity == wanted.velocity);
        CHECK(got.startBeats == doctest::Approx(wanted.startBeats));
        CHECK(got.lengthBeats == doctest::Approx(wanted.lengthBeats));
    }
    // A 1/64 lands on a tick: 960 per quarter note.
    CHECK(read->tracks[1].notes[0].startBeats == doctest::Approx(1.0 / 64.0));
}

TEST_CASE("midi file: one written by another sequencer, at 96 ticks and without a tempo, reads at 120")
{
    juce::MidiFile file;
    file.setTicksPerQuarterNote(96);
    juce::MidiMessageSequence track;
    track.addEvent(juce::MidiMessage::noteOn(10, 38, static_cast<juce::uint8>(100)), 48.0);
    track.addEvent(juce::MidiMessage::noteOff(10, 38), 72.0);
    track.updateMatchedPairs();
    file.addTrack(track);
    TemporaryMidi target;
    {
        juce::FileOutputStream stream{target.path()};
        REQUIRE(stream.openedOk());
        REQUIRE(file.writeTo(stream, 0));
    }

    const auto read = engine::readMidiFile(target.path());
    REQUIRE(read.has_value());
    REQUIRE(read->tempo.size() == 1);
    CHECK(read->tempo[0].beatsPerMinute == doctest::Approx(120.0));
    REQUIRE(read->tracks.size() == 1);
    REQUIRE(read->tracks[0].notes.size() == 1);
    CHECK(read->tracks[0].notes[0].startBeats == doctest::Approx(0.5));
    CHECK(read->tracks[0].notes[0].lengthBeats == doctest::Approx(0.25));
}

TEST_CASE("midi file: a type 0 file comes as a track per MIDI channel, its tempo within a project's")
{
    juce::MidiFile file;
    file.setTicksPerQuarterNote(96);
    juce::MidiMessageSequence track;
    track.addEvent(juce::MidiMessage::tempoMetaEvent(150'000), 0.0); // 400 bpm, past what a project takes
    track.addEvent(juce::MidiMessage::noteOn(1, 60, static_cast<juce::uint8>(90)), 0.0);
    track.addEvent(juce::MidiMessage::noteOff(1, 60), 96.0);
    track.addEvent(juce::MidiMessage::noteOn(10, 36, static_cast<juce::uint8>(120)), 0.0);
    track.addEvent(juce::MidiMessage::noteOff(10, 36), 24.0);
    track.updateMatchedPairs();
    file.addTrack(track);
    TemporaryMidi target;
    {
        juce::FileOutputStream stream{target.path()};
        REQUIRE(stream.openedOk());
        REQUIRE(file.writeTo(stream, 0));
    }

    const auto read = engine::readMidiFile(target.path());
    REQUIRE(read.has_value());
    CHECK(read->tempo[0].beatsPerMinute == doctest::Approx(domain::ProjectState::maxTempo));
    REQUIRE(read->tracks.size() == 2);
    CHECK(read->tracks[0].name == "Canal 1");
    CHECK(read->tracks[1].name == "Canal 10");
    REQUIRE(read->tracks[1].notes.size() == 1);
    CHECK(read->tracks[1].notes[0].pitch == 36);
}

TEST_CASE("midi file: a track name in Latin-1, as older sequencers write it, reads as its letters")
{
    juce::MidiFile file;
    file.setTicksPerQuarterNote(96);
    juce::MidiMessageSequence track;
    // « Mélodie » in Latin-1: é is the one byte 0xE9, which UTF-8 never starts a letter with alone.
    const juce::uint8 name[] = {0xff, 0x03, 7, 'M', 0xe9, 'l', 'o', 'd', 'i', 'e'};
    track.addEvent(juce::MidiMessage{name, static_cast<int>(sizeof(name))}, 0.0);
    track.addEvent(juce::MidiMessage::noteOn(1, 60, static_cast<juce::uint8>(90)), 0.0);
    track.addEvent(juce::MidiMessage::noteOff(1, 60), 96.0);
    track.updateMatchedPairs();
    file.addTrack(track);
    TemporaryMidi target;
    {
        juce::FileOutputStream stream{target.path()};
        REQUIRE(stream.openedOk());
        REQUIRE(file.writeTo(stream, 0));
    }

    const auto read = engine::readMidiFile(target.path());
    REQUIRE(read.has_value());
    REQUIRE(read->tracks.size() == 1);
    CHECK(read->tracks[0].name == "M\xc3\xa9lodie"); // the same letters, in UTF-8
}

TEST_CASE("midi file: a file that is not MIDI reads as nothing")
{
    TemporaryMidi target;
    REQUIRE(target.path().replaceWithText("ceci n'est pas un fichier MIDI"));
    CHECK_FALSE(engine::readMidiFile(target.path()).has_value());
}
