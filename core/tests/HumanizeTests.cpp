// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/domain/humanize/Humanize.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

#include <doctest/doctest.h>

namespace humanize = daw::domain::humanize;
using daw::domain::Note;
using daw::domain::NoteId;

// « Humaniser avec Proof »: the rules by role, their bounds, and the chance drawn
// by the caller.

namespace
{

Note note(double start, int pitch, double length = 0.25, int velocity = 100)
{
    Note made{};
    made.id = NoteId::generate();
    made.startBeats = start;
    made.pitch = pitch;
    made.lengthBeats = length;
    made.velocity = velocity;
    return made;
}

constexpr double beatsPerSecond = 2.0; // 120 BPM
constexpr double msPerBeat = 1000.0 / beatsPerSecond;

double shiftMs(const Note& before, const humanize::Moved& after)
{
    return (after.startBeats - before.startBeats) * msPerBeat;
}

std::vector<Note> phrase()
{
    // A bar of eighths, a rest, two notes: what a mouse writes.
    std::vector<Note> notes;
    for (auto step = 0; step < 8; ++step)
        notes.push_back(note(step * 0.5, 60 + (step % 5), 0.5));
    notes.push_back(note(6.0, 67, 1.0));
    notes.push_back(note(7.0, 65, 1.0));
    return notes;
}

} // namespace

TEST_CASE("humanize: the same seed gives the same notes, another seed others")
{
    const auto notes = phrase();
    humanize::Settings settings{};
    settings.feel = humanize::Feel::melody;
    settings.amount = 1.0;
    settings.seed = 42;
    const auto first = humanize::plan(notes, settings);
    CHECK(first == humanize::plan(notes, settings));
    settings.seed = 43;
    CHECK(first != humanize::plan(notes, settings));
}

TEST_CASE("humanize: nothing moves at an amount of zero")
{
    const auto notes = phrase();
    humanize::Settings settings{};
    settings.amount = 0.0;
    settings.seed = 7;
    const auto moved = humanize::plan(notes, settings);
    REQUIRE(moved.size() == notes.size());
    for (std::size_t index = 0; index < notes.size(); ++index)
    {
        CHECK(moved[index].id == notes[index].id);
        CHECK(moved[index].startBeats == notes[index].startBeats);
        CHECK(moved[index].velocity == notes[index].velocity);
    }
}

TEST_CASE("humanize: every feel, every seed, within 20 ms and 12 of velocity, never before the start")
{
    auto notes = phrase();
    notes.push_back(note(0.0, 48, 4.0));
    notes.push_back(note(0.0, 64, 4.0));
    notes.push_back(note(0.0, 67, 4.0, 20));
    notes.push_back(note(0.75, 42, 0.25, 127));
    for (const auto feel : {humanize::Feel::chords,
                            humanize::Feel::melody,
                            humanize::Feel::bass,
                            humanize::Feel::kick,
                            humanize::Feel::snare,
                            humanize::Feel::hats,
                            humanize::Feel::percussion})
        for (std::uint64_t seed = 0; seed < 50; ++seed)
        {
            humanize::Settings settings{};
            settings.feel = feel;
            settings.amount = 1.0;
            settings.seed = seed;
            const auto moved = humanize::plan(notes, settings);
            for (std::size_t index = 0; index < notes.size(); ++index)
            {
                CHECK(std::abs(shiftMs(notes[index], moved[index])) <= humanize::maxMilliseconds + 1e-9);
                CHECK(std::abs(moved[index].velocity - notes[index].velocity) <= humanize::maxVelocityChange);
                CHECK(moved[index].startBeats >= 0.0);
                CHECK(moved[index].velocity >= Note::lowestVelocity);
                CHECK(moved[index].velocity <= Note::highestVelocity);
            }
        }
}

TEST_CASE("humanize: a chord struck on the beat is spread from its lowest note to its highest")
{
    const std::vector<Note> chord{note(4.0, 64, 2.0), note(4.0, 60, 2.0), note(4.0, 67, 2.0)};
    humanize::Settings settings{};
    settings.feel = humanize::Feel::chords;
    settings.amount = 1.0;
    for (std::uint64_t seed = 0; seed < 20; ++seed)
    {
        settings.seed = seed;
        const auto moved = humanize::plan(chord, settings);
        // 60, then 64, then 67, each a few ms after the one under it.
        CHECK(moved[1].startBeats < moved[0].startBeats);
        CHECK(moved[0].startBeats < moved[2].startBeats);
        CHECK(shiftMs(chord[1], moved[1]) - shiftMs(chord[2], moved[2]) <= -6.0 + 1e-9);
    }
}

TEST_CASE("humanize: the last note of a phrase is softer than its first, on the bar")
{
    const auto notes = phrase();
    humanize::Settings settings{};
    settings.feel = humanize::Feel::melody;
    settings.amount = 1.0;
    for (std::uint64_t seed = 0; seed < 20; ++seed)
    {
        settings.seed = seed;
        const auto moved = humanize::plan(notes, settings);
        CHECK(moved.back().velocity < moved.front().velocity);
    }
}

TEST_CASE("humanize: the kick stays tight, the snare is laid back")
{
    const std::vector<Note> kick{note(0.0, 36), note(1.0, 36), note(2.0, 36), note(3.0, 36)};
    const std::vector<Note> snare{note(1.0, 38), note(3.0, 38)};
    humanize::Settings settings{};
    settings.amount = 1.0;
    for (std::uint64_t seed = 0; seed < 20; ++seed)
    {
        settings.seed = seed;
        settings.feel = humanize::Feel::kick;
        for (std::size_t index = 0; index < kick.size(); ++index)
            CHECK(std::abs(shiftMs(kick[index], humanize::plan(kick, settings)[index])) <= 1.5 + 1e-9);
        settings.feel = humanize::Feel::snare;
        const auto laid = humanize::plan(snare, settings);
        CHECK(shiftMs(snare[0], laid[0]) >= 2.0 - 1e-9);
        CHECK(shiftMs(snare[1], laid[1]) >= 2.0 - 1e-9);
    }
}

TEST_CASE("humanize: the ghost notes of a snare come a little ahead, the backbeat behind")
{
    // Two soft notes between the backbeats (velocity under 60): ahead by 1 to 3 ms, never behind.
    const std::vector<Note> snare{
        note(1.0, 38), note(1.75, 38, 0.25, 40), note(2.5, 38, 0.25, 45), note(3.0, 38)};
    humanize::Settings settings{};
    settings.feel = humanize::Feel::snare;
    settings.amount = 1.0;
    for (std::uint64_t seed = 0; seed < 20; ++seed)
    {
        settings.seed = seed;
        const auto laid = humanize::plan(snare, settings);
        for (const auto ghost : {std::size_t{1}, std::size_t{2}})
        {
            CHECK(shiftMs(snare[ghost], laid[ghost]) <= -1.0 + 1e-9);
            CHECK(shiftMs(snare[ghost], laid[ghost]) >= -3.0 - 1e-9);
        }
        CHECK(shiftMs(snare[0], laid[0]) >= 2.0 - 1e-9);
        CHECK(shiftMs(snare[3], laid[3]) >= 2.0 - 1e-9);
    }
}

TEST_CASE("humanize: a note never runs into the next one of its pitch")
{
    // Sixteenths of one pitch, end to end: the chance must not make two of them overlap.
    std::vector<Note> notes;
    for (auto step = 0; step < 16; ++step)
        notes.push_back(note(step * 0.25, 42, 0.25));
    humanize::Settings settings{};
    settings.feel = humanize::Feel::percussion;
    settings.amount = 1.0;
    for (std::uint64_t seed = 0; seed < 50; ++seed)
    {
        settings.seed = seed;
        const auto moved = humanize::plan(notes, settings);
        for (std::size_t index = 1; index < notes.size(); ++index)
            CHECK(moved[index - 1].startBeats + notes[index - 1].lengthBeats <=
                  moved[index].startBeats + 1e-9);
    }
}

TEST_CASE("humanize: a note that ended within the pattern still does, one ending with it keeps its start")
{
    // The last note ends with the pattern: late, it would lengthen the pattern by a few milliseconds;
    // early, the length read from the notes would shrink at the next edit by hand.
    const std::vector<Note> notes{note(0.0, 60, 1.0), note(3.0, 62, 1.0)};
    humanize::Settings settings{};
    settings.feel = humanize::Feel::melody;
    settings.amount = 1.0;
    settings.patternLength = 4.0;
    for (std::uint64_t seed = 0; seed < 50; ++seed)
    {
        settings.seed = seed;
        const auto moved = humanize::plan(notes, settings);
        CHECK(moved[1].startBeats + notes[1].lengthBeats <= 4.0 + 1e-9);
        CHECK(moved[1].startBeats == notes[1].startBeats);
    }
}

TEST_CASE("humanize: the feel of a row, the person's role first, then its notes, a rhythm row by its name")
{
    daw::domain::Track track{};
    track.name = "Kick 808";
    track.sample = daw::domain::SampleRef{};
    const std::vector<Note> one{note(0.0, 60), note(1.0, 60)};
    CHECK(humanize::feelOf(track, one) == humanize::Feel::kick);
    track.role = daw::domain::MixRole::snare;
    CHECK(humanize::feelOf(track, one) == humanize::Feel::snare);

    daw::domain::Track keys{};
    keys.name = "Piano";
    const std::vector<Note> chord{note(0.0, 60), note(0.0, 64), note(0.0, 67), note(2.0, 62)};
    CHECK(humanize::feelOf(keys, chord) == humanize::Feel::chords);
}
