// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "TestSupport.h"
#include "daw/domain/commands/SampleCommands.h"
#include "daw/domain/serialization/Json.h"
#include "daw/domain/transcription/Laying.h"

#include <algorithm>
#include <memory>
#include <string>
#include <vector>

#include <doctest/doctest.h>

using namespace daw::domain;

namespace
{

SampleRef sample(char fill, const std::string& name)
{
    SampleRef out{};
    out.blob.digest = std::string(BlobRef::digestLength, fill);
    out.blob.byteCount = 1000;
    out.name = name;
    out.format = "wav";
    out.seconds = 4.0;
    return out;
}

struct Heard
{
    daw::testing::Harness harness;
    AudioClipId source{AudioClipId::generate()};

    Heard()
    {
        REQUIRE(
            harness.bus
                .execute(std::make_unique<PlaceAudio>(source, harness.trackId, sample('e', "voix.wav"), 8.0))
                .ok());
    }

    transcription::Laying laying(transcription::Role role, std::vector<transcription::Heard> notes) const
    {
        transcription::Laying out;
        out.clip = source;
        out.role = role;
        out.notes = std::move(notes);
        out.clipSeconds = 4.0;
        out.clipName = "voix.wav";
        for (std::size_t index = 0; index < 3; ++index)
        {
            out.tracks[index] = TrackId::generate();
            out.inserts[index] = TrackId::generate();
            out.rows[index] = ClipId::generate();
            out.drumSounds[index] = sample(static_cast<char>('1' + index), "son.wav");
        }
        out.pattern = PatternId::generate();
        out.placement = PlacementId::generate();
        for (std::size_t index = 0; index < out.notes.size(); ++index)
            out.noteIds.push_back(NoteId::generate());
        return out;
    }

    void lay(const transcription::Laying& laying)
    {
        auto commands = transcription::commandsFor(harness.state, laying);
        REQUIRE(commands.ok());
        GroupOptions group{};
        group.label = transcription::groupLabel(laying);
        REQUIRE(harness.bus.executeGroup(std::move(commands).value(), group).ok());
    }

    [[nodiscard]] const Track* trackNamed(const std::string& name) const
    {
        const auto& tracks = harness.state.tracks();
        const auto found = std::find_if(
            tracks.begin(), tracks.end(), [&name](const Track& track) { return track.name == name; });
        return found == tracks.end() ? nullptr : &*found;
    }
};

} // namespace

TEST_CASE(
    "Transcription: a melody on a new channel, a new pattern at the clip, the notes where they were heard")
{
    Heard project;
    const auto perBeat = 60.0 / project.harness.state.tempoAt(8.0);
    const auto laying = project.laying(transcription::Role::melody,
                                       {{0.5, 1.0, 64, 90}, {1.25, 1.5, 67, 127}, {9.0, 9.5, 60, 80}});
    const auto before = json::write(project.harness.state.toValue());
    const auto depth = project.harness.bus.undoDepth();
    project.lay(laying);

    const auto& state = project.harness.state;
    const auto* channel = project.trackNamed("voix · notes");
    REQUIRE(channel != nullptr);
    CHECK_FALSE(channel->sample.has_value()); // the instrument of a new channel
    const auto* pattern = state.findPattern(laying.pattern);
    REQUIRE(pattern != nullptr);
    CHECK(pattern->name == "voix · notes");
    CHECK(pattern->lengthBeats == doctest::Approx(4.0 / perBeat));
    REQUIRE(pattern->clips.size() == 1);
    const auto& notes = pattern->clips.front().notes;
    REQUIRE(notes.size() == 2); // the third was heard past the clip's end
    CHECK(notes[0].startBeats == doctest::Approx(0.5 / perBeat));
    CHECK(notes[0].lengthBeats == doctest::Approx(0.5 / perBeat));
    CHECK(notes[0].pitch == 64);
    CHECK(notes[1].velocity == 127);
    const auto* block = state.findPlacement(laying.placement);
    REQUIRE(block != nullptr);
    CHECK(block->startBeats == doctest::Approx(8.0));
    CHECK(state.findAudioClip(project.source) != nullptr); // the clip is left as it is

    CHECK(project.harness.bus.undoDepth() == depth + 1);
    REQUIRE(project.harness.bus.undo().ok());
    CHECK(json::write(project.harness.state.toValue()) == before);
}

TEST_CASE("Transcription: drums on Kick, Caisse claire and Charley, Proof's sounds, a tom left out")
{
    Heard project;
    const auto laying = project.laying(
        transcription::Role::drums,
        {{0.0, 0.1, 36, 100}, {0.5, 0.6, 38, 100}, {0.25, 0.35, 42, 100}, {1.0, 1.1, 47, 100}});
    project.lay(laying);

    const auto* pattern = project.harness.state.findPattern(laying.pattern);
    REQUIRE(pattern != nullptr);
    REQUIRE(pattern->clips.size() == 3);
    const char* names[] = {"Kick", "Caisse claire", "Charley"};
    for (std::size_t index = 0; index < 3; ++index)
    {
        const auto* channel = project.trackNamed(names[index]);
        REQUIRE(channel != nullptr);
        REQUIRE(channel->sample.has_value());
        CHECK(channel->sample->blob.digest == laying.drumSounds[index].blob.digest);
        const auto row = std::find_if(pattern->clips.begin(),
                                      pattern->clips.end(),
                                      [&channel](const Clip& clip) { return clip.trackId == channel->id; });
        REQUIRE(row != pattern->clips.end());
        REQUIRE(row->notes.size() == 1);
        CHECK(row->notes.front().pitch == 60);
    }
}

TEST_CASE("Transcription: refused, touching nothing, without a clip, a note or a new identifier")
{
    Heard project;
    auto empty = project.laying(transcription::Role::bass, {});
    CHECK_FALSE(transcription::commandsFor(project.harness.state, empty).ok());

    auto elsewhere = project.laying(transcription::Role::bass, {{0.0, 1.0, 40, 100}});
    elsewhere.clip = AudioClipId::generate();
    CHECK_FALSE(transcription::commandsFor(project.harness.state, elsewhere).ok());

    auto reused = project.laying(transcription::Role::bass, {{0.0, 1.0, 40, 100}});
    reused.tracks[0] = project.harness.trackId;
    CHECK_FALSE(transcription::commandsFor(project.harness.state, reused).ok());
    CHECK(transcription::groupLabel(reused) == "En faire des notes : voix.wav");
}

TEST_CASE("Transcription: a stem laid by Proof says its role by its name, another clip none")
{
    CHECK(transcription::roleOfStem("Basse — Chanson.wav") == transcription::Role::bass);
    CHECK(transcription::roleOfStem("Batterie — Chanson.wav") == transcription::Role::drums);
    CHECK(transcription::roleOfStem("Voix — Chanson.wav") == transcription::Role::melody);
    CHECK(transcription::roleOfStem("Le reste — Chanson.wav") == transcription::Role::melody);
    CHECK_FALSE(transcription::roleOfStem("Basse.wav").has_value());
    CHECK_FALSE(transcription::roleOfStem("Chanson.wav").has_value());
}
