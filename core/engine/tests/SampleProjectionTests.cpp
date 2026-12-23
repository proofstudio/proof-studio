// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "EngineTestSupport.h"
#include "TestSettings.h"
#include "daw/domain/commands/PatternCommands.h"
#include "daw/domain/commands/SampleCommands.h"
#include "daw/domain/commands/TempoCommands.h"
#include "daw/engine/ContentStore.h"

#include <tracktion_engine/utilities/tracktion_TestUtilities.h>

#include <algorithm>
#include <cmath>
#include <memory>
#include <vector>

#include <doctest/doctest.h>

using namespace daw::domain;

// Samples, proved by ear: a sampler channel that plays its sample on the lit
// cells, and an audio clip that sounds at its beat and keeps its length in
// seconds when the tempo changes.

namespace
{

constexpr double hitSampleRate = 44100.0;
constexpr double hitSeconds = 0.05;
constexpr double sampleSeconds = 0.4;

// A short burst then silence: a drum hit, as far as an onset detector cares.
juce::MemoryBlock makeHit()
{
    juce::AudioBuffer<float> buffer{1, static_cast<int>(sampleSeconds * hitSampleRate)};
    buffer.clear();
    const auto loud = static_cast<int>(hitSeconds * hitSampleRate);
    for (int index = 0; index < loud; ++index)
        buffer.setSample(0, index, 0.8f * std::sin(static_cast<float>(index) * 0.2f));

    juce::MemoryBlock bytes;
    {
        std::unique_ptr<juce::OutputStream> stream = std::make_unique<juce::MemoryOutputStream>(bytes, false);
        juce::WavAudioFormat wav;
        auto writer = wav.createWriterFor(stream,
                                          juce::AudioFormatWriterOptions{}
                                              .withSampleRate(hitSampleRate)
                                              .withNumChannels(1)
                                              .withBitsPerSample(16));
        REQUIRE(writer != nullptr);
        REQUIRE(writer->writeFromAudioSampleBuffer(buffer, 0, buffer.getNumSamples()));
    }
    return bytes;
}

// The engine harness, with a content store: samples are read from it.
struct SampleHarness
{
    SampleHarness()
        : registry{CommandRegistry::withBuiltinCommands()}
        , bus{state, registry}
        , host{"daw_engine_tests", daw::testing::engineSettingsFolder()}
        , folder{juce::File::createTempFile("samples")}
        , store{folder.getChildFile("blobs")}
        , projector{host.edit(), state, nullptr, &store}
    {
        bus.addObserver(projector);

        Track track{};
        track.id = trackId;
        track.name = "Kick";
        REQUIRE(state.addTrack(track).ok());
        projector.reconcile();

        const auto bytes = makeHit();
        auto blob = store.put(bytes.getData(), bytes.getSize());
        REQUIRE(blob.ok());

        sample.blob = blob.value();
        sample.name = "Kick.wav";
        sample.format = "wav";
        sample.seconds = sampleSeconds;
    }

    ~SampleHarness() { static_cast<void>(folder.deleteRecursively()); }

    // The track that plays the notes of the first domain track: where
    // its sampler is.
    [[nodiscard]] tracktion::AudioTrack* track()
    {
        for (auto* each : tracktion::getAudioTracks(host.edit()))
        {
            if (each->state.getProperty("dawDomainRole").toString() == "notes")
                return each;
        }
        return nullptr;
    }

    // Every audio clip of the Edit, whichever Tracktion track holds it: the
    // recordings of a domain track live on a track of their own.
    [[nodiscard]] juce::Array<tracktion::WaveAudioClip*> waves()
    {
        juce::Array<tracktion::WaveAudioClip*> found;
        for (auto* each : tracktion::getAudioTracks(host.edit()))
            found.addArray(tracktion::getClipsOfType<tracktion::WaveAudioClip>(*each));
        return found;
    }

    ProjectState state;
    CommandRegistry registry;
    CommandBus bus;
    daw::engine::EngineHost host;
    juce::File folder;
    daw::engine::ContentStore store;
    daw::engine::ProjectProjector projector;
    TrackId trackId{TrackId::generate()};
    SampleRef sample;
};

// The beats at which something starts sounding, at 120 BPM.
std::vector<int> onsetBeats(tracktion::Edit& edit, double& seconds)
{
    const auto rendered = tracktion::test_utilities::renderToAudioBuffer(edit);
    REQUIRE(rendered.buffer.getNumSamples() > 0);
    seconds = static_cast<double>(rendered.buffer.getNumSamples()) / rendered.sampleRate;

    const auto perBeat = static_cast<int>(std::lround(0.5 * rendered.sampleRate));
    const auto window = perBeat / 8;

    std::vector<float> levels;
    for (int beat = 0; beat * perBeat < rendered.buffer.getNumSamples(); ++beat)
    {
        const auto length = std::min(window, rendered.buffer.getNumSamples() - beat * perBeat);
        levels.push_back(rendered.buffer.getRMSLevel(0, beat * perBeat, length));
    }

    const auto loudest = *std::max_element(levels.begin(), levels.end());
    REQUIRE(loudest > 0.001f);

    std::vector<int> beats;
    for (std::size_t beat = 0; beat < levels.size(); ++beat)
    {
        if (levels[beat] > loudest * 0.3f)
            beats.push_back(static_cast<int>(beat));
    }
    return beats;
}

} // namespace

TEST_CASE("A sampler channel plays its sample on the lit cells, instead of the fallback synth")
{
    SampleHarness harness;
    REQUIRE(harness.bus.execute(std::make_unique<SetTrackSample>(harness.trackId, harness.sample)).ok());

    auto* track = harness.track();
    REQUIRE(track != nullptr);
    CHECK(track->pluginList.getPluginsOfType<tracktion::SamplerPlugin>().size() == 1);
    CHECK(track->pluginList.getPluginsOfType<tracktion::FourOscPlugin>().isEmpty());

    const auto patternId = PatternId::generate();
    const auto rowId = ClipId::generate();
    REQUIRE(harness.bus.execute(std::make_unique<CreatePattern>(patternId, "Beat", 4.0)).ok());
    REQUIRE(harness.bus.execute(std::make_unique<AddPatternTrack>(patternId, rowId, harness.trackId)).ok());
    for (const double beat : {0.0, 1.0, 2.0, 3.0})
    {
        Note note{};
        note.id = NoteId::generate();
        note.pitch = 60;
        note.velocity = 110;
        note.startBeats = beat;
        note.lengthBeats = 0.25;
        REQUIRE(harness.bus.execute(std::make_unique<AddNote>(rowId, note)).ok());
    }
    REQUIRE(
        harness.bus.execute(std::make_unique<PlacePattern>(PlacementId::generate(), patternId, 0.0)).ok());

    double seconds = 0.0;
    const auto beats = onsetBeats(harness.host.edit(), seconds);
    MESSAGE("sampler channel: " << seconds << " s, hits at beats " << beats.size());
    CHECK(beats == std::vector<int>{0, 1, 2, 3});

    // Back to its chain: the sampler leaves, the fallback synth returns.
    REQUIRE(harness.bus.undo().ok()); // placement
    REQUIRE(harness.bus.execute(std::make_unique<SetTrackSample>(harness.trackId, std::nullopt)).ok());
    CHECK(track->pluginList.getPluginsOfType<tracktion::SamplerPlugin>().isEmpty());
    CHECK(track->pluginList.getPluginsOfType<tracktion::FourOscPlugin>().size() == 1);
}

TEST_CASE("An audio clip sounds at its beat, and a tempo change moves it without stretching it")
{
    SampleHarness harness;
    const auto clipId = AudioClipId::generate();
    REQUIRE(
        harness.bus.execute(std::make_unique<PlaceAudio>(clipId, harness.trackId, harness.sample, 8.0)).ok());

    const auto waves = harness.waves();
    REQUIRE(waves.size() == 1);
    CHECK(waves.getFirst()->getPosition().getStart().inSeconds() == doctest::Approx(4.0));
    CHECK(waves.getFirst()->getPosition().getLength().inSeconds() == doctest::Approx(sampleSeconds));

    double seconds = 0.0;
    const auto beats = onsetBeats(harness.host.edit(), seconds);
    CHECK(beats == std::vector<int>{8});
    CHECK(seconds == doctest::Approx(4.0 + sampleSeconds).epsilon(0.02));

    // At 60 BPM beat 8 is eight seconds in, and the recording still lasts
    // what it lasts: a tempo moves where it starts, never how long it is.
    const auto identity = waves.getFirst()->itemID;
    REQUIRE(harness.bus.execute(std::make_unique<SetTempoPointBpm>(ProjectState::originTempoPointId(), 60.0))
                .ok());

    const auto after = harness.waves();
    REQUIRE(after.size() == 1);
    CHECK(after.getFirst()->itemID == identity);
    CHECK(after.getFirst()->getPosition().getStart().inSeconds() == doctest::Approx(8.0));
    CHECK(after.getFirst()->getPosition().getLength().inSeconds() == doctest::Approx(sampleSeconds));

    // Moved, then removed, through the bus like everything else.
    REQUIRE(harness.bus.execute(std::make_unique<MoveAudio>(clipId, 4.0)).ok());
    CHECK(harness.waves().getFirst()->getPosition().getStart().inSeconds() == doctest::Approx(4.0));

    REQUIRE(harness.bus.execute(std::make_unique<RemoveAudio>(clipId)).ok());
    CHECK(harness.waves().isEmpty());
}

// A FLAC clip blocked the offline render once (the demonstration then
// shipped WAV): Tracktion was suspected of waiting for the proxy it makes of
// a compressed file. The same hit, in FLAC, rendered as played.
TEST_CASE("A FLAC clip renders at its beat, as a WAV one does")
{
    SampleHarness harness;
    juce::MemoryBlock flac;
    {
        juce::AudioBuffer<float> buffer{1, static_cast<int>(sampleSeconds * hitSampleRate)};
        buffer.clear();
        for (int index = 0; index < static_cast<int>(hitSeconds * hitSampleRate); ++index)
            buffer.setSample(0, index, 0.8f * std::sin(static_cast<float>(index) * 0.2f));
        std::unique_ptr<juce::OutputStream> stream = std::make_unique<juce::MemoryOutputStream>(flac, false);
        juce::FlacAudioFormat format;
        auto writer = format.createWriterFor(stream,
                                             juce::AudioFormatWriterOptions{}
                                                 .withSampleRate(hitSampleRate)
                                                 .withNumChannels(1)
                                                 .withBitsPerSample(16));
        REQUIRE(writer != nullptr);
        REQUIRE(writer->writeFromAudioSampleBuffer(buffer, 0, buffer.getNumSamples()));
    }
    auto blob = harness.store.put(flac.getData(), flac.getSize());
    REQUIRE(blob.ok());
    auto sample = harness.sample;
    sample.blob = blob.value();
    sample.name = "Kick.flac";
    sample.format = "flac";

    REQUIRE(harness.bus
                .execute(std::make_unique<PlaceAudio>(AudioClipId::generate(), harness.trackId, sample, 8.0))
                .ok());
    REQUIRE(harness.waves().size() == 1);

    double seconds = 0.0;
    const auto started = juce::Time::getMillisecondCounterHiRes();
    const auto beats = onsetBeats(harness.host.edit(), seconds);
    MESSAGE("rendered in " << juce::Time::getMillisecondCounterHiRes() - started << " ms");
    CHECK(beats == std::vector<int>{8});
    CHECK(seconds == doctest::Approx(4.0 + sampleSeconds).epsilon(0.02));
}

TEST_CASE("Pattern mode leaves the audio clips of the song silent")
{
    SampleHarness harness;
    REQUIRE(harness.bus
                .execute(std::make_unique<PlaceAudio>(
                    AudioClipId::generate(), harness.trackId, harness.sample, 0.0))
                .ok());
    REQUIRE(harness.bus.execute(std::make_unique<TransportSetMode>(PlayMode::pattern, PatternId{})).ok());

    CHECK(harness.waves().isEmpty());

    REQUIRE(harness.bus.execute(std::make_unique<TransportSetMode>(PlayMode::song, PatternId{})).ok());
    CHECK(harness.waves().size() == 1);
}

// The page of a sample: what is played is the sound its edit renders,
// beside the copy of its blob, and an undo plays the copy again.
TEST_CASE("An edited audio clip plays its rendered sound, and an undo plays its file again")
{
    SampleHarness harness;
    const auto clipId = AudioClipId::generate();
    REQUIRE(
        harness.bus.execute(std::make_unique<PlaceAudio>(clipId, harness.trackId, harness.sample, 8.0)).ok());

    // Reversed and twice as long: the hit is at the end, an octave down.
    sample::SampleEdit edit;
    edit.reverse = true;
    edit.stretch = sample::SampleEdit::Stretch::ratio;
    edit.ratio = 2.0;
    REQUIRE(harness.bus.execute(std::make_unique<EditSample>(clipId, edit)).ok());

    auto waves = harness.waves();
    REQUIRE(waves.size() == 1);
    CHECK(waves.getFirst()->getPosition().getLength().inSeconds() == doctest::Approx(2.0 * sampleSeconds));
    const auto rendered = waves.getFirst()->getOriginalFile();
    CHECK(rendered.getFileName().startsWith(juce::String{harness.sample.blob.digest} + "-"));
    CHECK(rendered.existsAsFile());

    const auto output = tracktion::test_utilities::renderToAudioBuffer(harness.host.edit());
    const auto at = [&output](double seconds) { return static_cast<int>(seconds * output.sampleRate); };
    REQUIRE(output.buffer.getNumSamples() >= at(4.0 + 2.0 * sampleSeconds));
    const auto early = output.buffer.getRMSLevel(0, at(4.0), at(0.1));
    const auto late = output.buffer.getRMSLevel(0, at(4.0 + 2.0 * sampleSeconds - 0.1), at(0.1));
    MESSAGE("reversed clip: " << early << " at its start, " << late << " at its end");
    CHECK(early < 0.001f);
    CHECK(late > 0.05f);

    // Undone: the file again, at its length; redone: the same rendered file.
    REQUIRE(harness.bus.undo().ok());
    waves = harness.waves();
    REQUIRE(waves.size() == 1);
    CHECK(waves.getFirst()->getPosition().getLength().inSeconds() == doctest::Approx(sampleSeconds));
    CHECK(waves.getFirst()->getOriginalFile().getFileNameWithoutExtension() ==
          juce::String{harness.sample.blob.digest});
    REQUIRE(harness.bus.redo().ok());
    CHECK(harness.waves().getFirst()->getOriginalFile() == rendered);
}

TEST_CASE("A sampler channel plays its edited sound, rendered at the song's tempo")
{
    SampleHarness harness;
    REQUIRE(harness.bus.execute(std::make_unique<SetTrackSample>(harness.trackId, harness.sample)).ok());

    sample::SampleEdit edit;
    edit.stretch = sample::SampleEdit::Stretch::tempo;
    edit.sampleBpm = 60.0;
    REQUIRE(harness.bus.execute(std::make_unique<EditSample>(harness.trackId, edit)).ok());

    const auto samplerOf = [&harness]() -> tracktion::SamplerPlugin*
    {
        auto* track = harness.track();
        if (track == nullptr)
            return nullptr;
        const auto samplers = track->pluginList.getPluginsOfType<tracktion::SamplerPlugin>();
        return samplers.size() == 1 ? samplers.getFirst() : nullptr;
    };
    auto* sampler = samplerOf();
    REQUIRE(sampler != nullptr);
    REQUIRE(sampler->getNumSounds() == 1);
    // From 60 to the song's 120 BPM, resampled: half as long.
    CHECK(sampler->getSoundFile(0).getFile().getFileName().startsWith(
        juce::String{harness.sample.blob.digest} + "-"));
    CHECK(sampler->getSoundFile(0).getLength() == doctest::Approx(sampleSeconds / 2.0).epsilon(0.001));

    // The tempo alone renders it again.
    REQUIRE(harness.bus.execute(std::make_unique<SetTempoPointBpm>(ProjectState::originTempoPointId(), 90.0))
                .ok());
    sampler = samplerOf();
    REQUIRE(sampler != nullptr);
    CHECK(sampler->getSoundFile(0).getLength() ==
          doctest::Approx(sampleSeconds * 60.0 / 90.0).epsilon(0.001));
}
