// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "EngineTestSupport.h"
#include "TestSettings.h"
#include "daw/domain/commands/NoteEditCommands.h"
#include "daw/domain/commands/PatternCommands.h"
#include "daw/domain/commands/SampleCommands.h"
#include "daw/engine/ContentStore.h"

#include <tracktion_engine/utilities/tracktion_TestUtilities.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <memory>
#include <numbers>
#include <vector>

#include <doctest/doctest.h>

using namespace daw::domain;

// The glide of a sampler channel, proved by ear: a gliding note starts no sound, the sound
// still ringing goes from its pitch to the note's over the note's length; a channel without glide plays as
// it did before Tracktion's sampler was patched (docs/correctifs/tracktion-sampler-glide.patch).

namespace
{

constexpr double toneRate = 44100.0;
constexpr double toneHz = 440.0; // played on its root, the C of note 60
constexpr double toneSeconds = 3.0;

// A steady sine, long enough to ring through the glide: its pitch is what is measured.
juce::MemoryBlock makeTone()
{
    juce::AudioBuffer<float> buffer{1, static_cast<int>(toneSeconds * toneRate)};
    for (int index = 0; index < buffer.getNumSamples(); ++index)
        buffer.setSample(
            0,
            index,
            0.5f * static_cast<float>(std::sin(2.0 * std::numbers::pi * toneHz * index / toneRate)));

    juce::MemoryBlock bytes;
    {
        std::unique_ptr<juce::OutputStream> stream = std::make_unique<juce::MemoryOutputStream>(bytes, false);
        juce::WavAudioFormat wav;
        auto writer = wav.createWriterFor(
            stream,
            juce::AudioFormatWriterOptions{}.withSampleRate(toneRate).withNumChannels(1).withBitsPerSample(
                24));
        REQUIRE(writer != nullptr);
        REQUIRE(writer->writeFromAudioSampleBuffer(buffer, 0, buffer.getNumSamples()));
    }
    return bytes;
}

// A sampler channel playing the tone, and a pattern of one row laid at the song's start.
struct GlideHarness
{
    GlideHarness()
        : registry{CommandRegistry::withBuiltinCommands()}
        , bus{state, registry}
        , host{"daw_engine_tests", daw::testing::engineSettingsFolder()}
        , folder{juce::File::createTempFile("glide")}
        , store{folder.getChildFile("blobs")}
        , projector{host.edit(), state, nullptr, &store}
    {
        bus.addObserver(projector);

        Track track{};
        track.id = trackId;
        track.name = "808";
        REQUIRE(state.addTrack(track).ok());
        projector.reconcile();

        const auto bytes = makeTone();
        auto blob = store.put(bytes.getData(), bytes.getSize());
        REQUIRE(blob.ok());
        SampleRef sample{};
        sample.blob = blob.value();
        sample.name = "Tone.wav";
        sample.format = "wav";
        sample.seconds = toneSeconds;
        REQUIRE(bus.execute(std::make_unique<SetTrackSample>(trackId, sample)).ok());

        REQUIRE(bus.execute(std::make_unique<CreatePattern>(patternId, "808", 4.0)).ok());
        REQUIRE(bus.execute(std::make_unique<AddPatternTrack>(patternId, rowId, trackId)).ok());
    }

    ~GlideHarness() { static_cast<void>(folder.deleteRecursively()); }

    NoteId add(int pitch, double startBeats, double lengthBeats)
    {
        Note note{};
        note.id = NoteId::generate();
        note.pitch = pitch;
        note.velocity = 100;
        note.startBeats = startBeats;
        note.lengthBeats = lengthBeats;
        REQUIRE(bus.execute(std::make_unique<AddNote>(rowId, note)).ok());
        return note.id;
    }

    void place()
    {
        REQUIRE(bus.execute(std::make_unique<PlacePattern>(PlacementId::generate(), patternId, 0.0)).ok());
    }

    ProjectState state;
    CommandRegistry registry;
    CommandBus bus;
    daw::engine::EngineHost host;
    juce::File folder;
    daw::engine::ContentStore store;
    daw::engine::ProjectProjector projector;
    TrackId trackId{TrackId::generate()};
    PatternId patternId{PatternId::generate()};
    ClipId rowId{ClipId::generate()};
};

// The pitch around `seconds`, from the rising zero crossings of 40 ms of the first channel, each placed
// between its two samples.
double pitchAt(const juce::AudioBuffer<float>& buffer, double rate, double seconds)
{
    const auto from = static_cast<int>(seconds * rate);
    const auto to = std::min(buffer.getNumSamples() - 1, from + static_cast<int>(0.04 * rate));
    const auto* data = buffer.getReadPointer(0);
    std::vector<double> crossings;
    for (int index = from; index < to; ++index)
        if (data[index] <= 0.0f && data[index + 1] > 0.0f)
            crossings.push_back(index + data[index] / (data[index] - data[index + 1]));
    if (crossings.size() < 2)
        return 0.0;
    return rate * static_cast<double>(crossings.size() - 1) / (crossings.back() - crossings.front());
}

// The level of 10 ms, to see a sound start again.
float levelAt(const juce::AudioBuffer<float>& buffer, double rate, double seconds)
{
    return buffer.getRMSLevel(0, static_cast<int>(seconds * rate), static_cast<int>(0.01 * rate));
}

double hzOf(int pitch)
{
    return toneHz * std::pow(2.0, (pitch - 60) / 12.0);
}

} // namespace

TEST_CASE("A gliding note bends the ringing sample from its pitch to its own, without starting it again")
{
    // At 120 BPM: a C for a beat, then an E that glides over its beat, 0.5 s.
    GlideHarness harness;
    harness.add(60, 0.0, 1.0);
    const auto gliding = harness.add(64, 1.0, 1.0);
    // Laid first, then told to glide: the clip already in the Edit is written again.
    harness.place();
    REQUIRE(
        harness.bus.execute(std::make_unique<SetNoteGlide>(harness.rowId, std::vector<NoteId>{gliding}, true))
            .ok());

    const auto rendered = tracktion::test_utilities::renderToAudioBuffer(harness.host.edit());
    const auto rate = rendered.sampleRate;
    const auto& audio = rendered.buffer;
    REQUIRE(audio.getNumSamples() > static_cast<int>(1.3 * rate));

    const auto before = pitchAt(audio, rate, 0.4);
    const auto middle = pitchAt(audio, rate, 0.73); // the glide is half done at 0.75 s
    const auto after = pitchAt(audio, rate, 1.1);
    MESSAGE("glide: " << before << " Hz, then " << middle << " Hz, then " << after << " Hz");
    CHECK(before == doctest::Approx(hzOf(60)).epsilon(0.01));
    // Half way in time is half way in pitch: two semitones.
    CHECK(middle == doctest::Approx(hzOf(62)).epsilon(0.02));
    CHECK(after == doctest::Approx(hzOf(64)).epsilon(0.01));

    // One sound: no second voice where the glide starts, the level is the sine's all along (two would add).
    float loudest = 0.0f;
    for (double at = 0.5; at < 1.3; at += 0.01)
        loudest = std::max(loudest, levelAt(audio, rate, at));
    MESSAGE("level: " << levelAt(audio, rate, 0.45) << " before, " << loudest << " at most after");
    CHECK(loudest == doctest::Approx(levelAt(audio, rate, 0.45)).epsilon(0.1));
}

TEST_CASE("A note that does not glide starts its own sound, at its own pitch")
{
    GlideHarness harness;
    harness.add(60, 0.0, 1.0);
    harness.add(64, 1.0, 1.0);
    harness.place();

    const auto rendered = tracktion::test_utilities::renderToAudioBuffer(harness.host.edit());
    const auto rate = rendered.sampleRate;
    // Two sounds at once after beat 1: the C rings on, the E starts; no single pitch near the C's.
    CHECK(pitchAt(rendered.buffer, rate, 0.4) == doctest::Approx(hzOf(60)).epsilon(0.01));
    CHECK(levelAt(rendered.buffer, rate, 0.6) > levelAt(rendered.buffer, rate, 0.4) * 1.2f);

    // What a channel without glide renders, kept once before the sampler was patched and compared after:
    // DAW_SAMPLER_REFERENCE names the file; absent, it is written.
    if (const auto* path = std::getenv("DAW_SAMPLER_REFERENCE"); path != nullptr)
    {
        const juce::File reference{juce::String::fromUTF8(path)};
        const auto& buffer = rendered.buffer;
        juce::MemoryBlock bytes;
        for (int channel = 0; channel < buffer.getNumChannels(); ++channel)
            bytes.append(buffer.getReadPointer(channel),
                         sizeof(float) * static_cast<std::size_t>(buffer.getNumSamples()));
        if (!reference.existsAsFile())
            REQUIRE(reference.replaceWithData(bytes.getData(), bytes.getSize()));
        else
        {
            juce::MemoryBlock kept;
            REQUIRE(reference.loadFileAsData(kept));
            CHECK(kept == bytes);
        }
    }
}
