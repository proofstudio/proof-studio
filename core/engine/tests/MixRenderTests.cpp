// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "EngineTestSupport.h"
#include "TestSettings.h"
#include "daw/domain/commands/PatternCommands.h"
#include "daw/domain/commands/PluginCommands.h"
#include "daw/domain/commands/SampleCommands.h"
#include "daw/domain/commands/SetTrackVolume.h"
#include "daw/domain/commands/TrackCommands.h"
#include "daw/domain/commands/TransportCommands.h"
#include "daw/domain/project/InternalEffects.h"
#include "daw/engine/ContentStore.h"
#include "daw/engine/MixRender.h"
#include "daw/engine/MixTap.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <functional>
#include <map>
#include <memory>
#include <numbers>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <doctest/doctest.h>

using namespace daw::domain;
using daw::engine::MixRender;

namespace
{

constexpr double toneRate = 44100.0;
constexpr double toneSeconds = 6.0;

juce::MemoryBlock tone(double frequency, double levelDb)
{
    juce::AudioBuffer<float> buffer{1, static_cast<int>(toneSeconds * toneRate)};
    const auto amplitude = std::pow(10.0, levelDb / 20.0);
    for (int index = 0; index < buffer.getNumSamples(); ++index)
        buffer.setSample(
            0,
            index,
            static_cast<float>(amplitude * std::sin(2.0 * std::numbers::pi * frequency * index / toneRate)));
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

struct MixHarness
{
    MixHarness()
        : registry{CommandRegistry::withBuiltinCommands()}
        , bus{state, registry}
        , host{"daw_engine_tests", daw::testing::engineSettingsFolder()}
        , folder{juce::File::createTempFile("mixrender")}
        , store{folder.getChildFile("blobs")}
        , projector{host.edit(), state, nullptr, &store}
    {
        bus.addObserver(projector);
        lows = addTone("Basse", 60.0, -12.0);
        highs = addTone("Lead", 1000.0, -12.0);
    }

    ~MixHarness() { static_cast<void>(folder.deleteRecursively()); }

    TrackId addTone(const std::string& name, double frequency, double levelDb)
    {
        const auto id = TrackId::generate();
        REQUIRE(bus.execute(std::make_unique<AddTrack>(id, name, 0.0)).ok());
        const auto bytes = tone(frequency, levelDb);
        auto blob = store.put(bytes.getData(), bytes.getSize());
        REQUIRE(blob.ok());
        SampleRef sample;
        sample.blob = blob.value();
        sample.name = name + ".wav";
        sample.format = "wav";
        sample.seconds = toneSeconds;
        REQUIRE(bus.execute(std::make_unique<PlaceAudio>(AudioClipId::generate(), id, sample, 0.0)).ok());
        return id;
    }

    std::unique_ptr<MixRender::Measured> measure(const ProjectState* proposed = nullptr,
                                                 juce::File* released = nullptr,
                                                 const std::function<void(MixRender&)>& before = {},
                                                 const std::function<void(MixRender&)>& after = {},
                                                 bool inserts = false)
    {
        auto render = MixRender::prepare(host.edit(), state, proposed, nullptr, &store, inserts);
        REQUIRE(render != nullptr);
        if (before)
            before(*render);
        std::unique_ptr<MixRender::Measured> measured;
        std::atomic<bool> cancelled{false};

        // Off the message thread, the way the application runs it; the
        // message loop keeps turning meanwhile, as it does in the application.
        std::atomic<bool> done{false};
        std::thread worker{[&]
                           {
                               measured = render->run(cancelled, {});
                               done = true;
                           }};
        const auto until = juce::Time::getMillisecondCounterHiRes() + 120000.0;
        while (!done && juce::Time::getMillisecondCounterHiRes() < until)
            juce::MessageManager::getInstance()->runDispatchLoopUntil(10);
        if (!done)
            cancelled = true;
        worker.join();
        REQUIRE(measured != nullptr);
        if (released != nullptr)
            *released = render->releaseFile();
        if (after)
            after(*render);
        return measured;
    }

    int tapsInLiveEdit()
    {
        int count = 0;
        for (auto* track : tracktion::getAudioTracks(host.edit()))
            count += track->pluginList.getPluginsOfType<daw::engine::MixTap>().size();
        return count + host.edit().getMasterPluginList().getPluginsOfType<daw::engine::MixTap>().size();
    }

    ProjectState state;
    CommandRegistry registry;
    CommandBus bus;
    daw::engine::EngineHost host;
    juce::File folder;
    daw::engine::ContentStore store;
    daw::engine::ProjectProjector projector;
    TrackId lows;
    TrackId highs;
};

} // namespace

TEST_CASE("The mix render hears each track before its fader, and the master as it leaves")
{
    MixHarness harness;
    const auto open = harness.measure();
    const auto& lows = open->tracks.at(harness.lows.toString());
    const auto& highs = open->tracks.at(harness.highs.toString());
    MESSAGE("lows " << lows.integratedLufs << " LUFS, highs " << highs.integratedLufs << " LUFS, master "
                    << open->master.integratedLufs << " LUFS, in " << open->renderSeconds << " s");

    // The song and nothing else: not the half second the renderer runs
    // before 0 to settle the plugins.
    CHECK(open->master.seconds == doctest::Approx(toneSeconds).epsilon(0.001));
    CHECK(lows.seconds == doctest::Approx(toneSeconds).epsilon(0.001));

    // Each track's tone in its own octave.
    CHECK(lows.bandsDb[1] > lows.bandsDb[5] + 30.0);
    CHECK(highs.bandsDb[5] > highs.bandsDb[1] + 30.0);
    CHECK(lows.activeShare > 0.9);

    // A fader moves the master, never the track's own measure.
    REQUIRE(harness.bus.execute(std::make_unique<SetTrackVolume>(harness.highs, -10.0)).ok());
    const auto faded = harness.measure();
    CHECK(std::abs(faded->tracks.at(harness.highs.toString()).integratedLufs - highs.integratedLufs) < 0.05);
    CHECK(faded->master.bandsDb[5] == doctest::Approx(open->master.bandsDb[5] - 10.0).epsilon(0.02));

    // And the Edit that plays never held a tap.
    CHECK(harness.tapsInLiveEdit() == 0);
}

TEST_CASE("An insert is measured only when asked, after the fader of the channel that feeds it")
{
    MixHarness harness;
    const auto channel = TrackId::generate();
    const auto insert = TrackId::generate();
    REQUIRE(harness.bus.execute(std::make_unique<AddTrack>(channel, "Kick", -6.0, insert)).ok());
    const auto bytes = tone(60.0, -12.0);
    auto blob = harness.store.put(bytes.getData(), bytes.getSize());
    REQUIRE(blob.ok());
    SampleRef sample;
    sample.blob = blob.value();
    sample.name = "Kick.wav";
    sample.format = "wav";
    sample.seconds = toneSeconds;
    REQUIRE(harness.bus.execute(std::make_unique<PlaceAudio>(AudioClipId::generate(), channel, sample, 0.0))
                .ok());

    // « Mixer » reads the channels: the insert is not there.
    CHECK(harness.measure()->tracks.count(insert.toString()) == 0);

    // The bench asks for it: the channel's sound after its fader (-6 dB) and
    // its constant-power law at the centre (-3 dB).
    const auto asked = harness.measure(nullptr, nullptr, {}, {}, true);
    REQUIRE(asked->tracks.count(insert.toString()) == 1);
    const auto& heard = asked->tracks.at(insert.toString());
    const auto& sent = asked->tracks.at(channel.toString());
    CHECK(heard.integratedLufs == doctest::Approx(sent.integratedLufs - 9.0).epsilon(0.01));
    CHECK(asked->tracks.count(harness.lows.toString()) == 1);
}

TEST_CASE("The song is measured whatever the session plays: pattern mode, a loop, the playhead elsewhere")
{
    MixHarness harness;

    // As the beatmaker opens: pattern mode, the Edit holding no song, a loop
    // over one beat, the playhead in the middle.
    REQUIRE(harness.bus.execute(std::make_unique<TransportSetMode>(PlayMode::pattern, PatternId{})).ok());
    REQUIRE(harness.bus.execute(std::make_unique<TransportSetLoop>(true, 0.0, 1.0)).ok());
    REQUIRE(harness.bus.execute(std::make_unique<TransportSetPosition>(4.0)).ok());
    MESSAGE("the session's Edit lasts " << harness.host.edit().getLength().inSeconds() << " s");

    const auto measured = harness.measure();
    CHECK(measured->master.seconds == doctest::Approx(toneSeconds).epsilon(0.001));
    CHECK(measured->tracks.at(harness.lows.toString()).activeShare > 0.9);
    CHECK(harness.state.transport().mode == PlayMode::pattern);
}

TEST_CASE("The rendered master is handed over: it outlives the render and sounds as measured")
{
    MixHarness harness;
    juce::File file;
    const auto measured = harness.measure(nullptr, &file);
    REQUIRE(file.existsAsFile());

    // Read back and measured again: the same loudness as the render said.
    juce::AudioFormatManager formats;
    formats.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> reader{formats.createReaderFor(file)};
    REQUIRE(reader != nullptr);
    // At the measure's own rate, whatever card is open.
    CHECK(reader->sampleRate == MixRender::rate);
    juce::AudioBuffer<float> samples{2, static_cast<int>(reader->lengthInSamples)};
    REQUIRE(reader->read(&samples, 0, samples.getNumSamples(), 0, true, true));
    daw::domain::mix::StreamAnalyser analyser{reader->sampleRate};
    analyser.process(samples.getReadPointer(0),
                     samples.getReadPointer(1),
                     static_cast<std::size_t>(samples.getNumSamples()));
    const auto again = analyser.finish();
    MESSAGE("render " << measured->master.integratedLufs << " LUFS, file " << again.integratedLufs
                      << " LUFS");
    CHECK(again.integratedLufs == doctest::Approx(measured->master.integratedLufs).epsilon(0.001));
    reader.reset();
    CHECK(file.deleteFile());
}

TEST_CASE("A proposal is measured on a copy: its effect is heard there, and nowhere else")
{
    MixHarness harness;
    const auto before = harness.measure();
    const auto projectBefore = harness.state.toValue();

    auto proposed = harness.state;
    PluginInstance eq{};
    eq.id = PluginId::generate();
    eq.ref = PluginRef{std::string{PluginRef::internalFormat}, std::string{internal::equaliser}, "Égaliseur"};
    eq.params = {{std::string{internal::mid1Frequency}, 1000.0},
                 {std::string{internal::mid1Gain}, -6.0},
                 {std::string{internal::mid1Q}, 1.0}};
    std::sort(eq.params.begin(),
              eq.params.end(),
              [](const auto& a, const auto& b) { return a.paramId < b.paramId; });
    REQUIRE(proposed.insertPlugin(harness.highs, eq, 0).ok());

    const auto after = harness.measure(&proposed);
    const auto dip = after->tracks.at(harness.highs.toString()).bandsDb[5] -
                     before->tracks.at(harness.highs.toString()).bandsDb[5];
    MESSAGE("proposed equaliser: " << dip << " dB at 1 kHz on the copy");
    CHECK(dip == doctest::Approx(-6.0).epsilon(0.05));
    CHECK(std::abs(after->tracks.at(harness.lows.toString()).bandsDb[1] -
                   before->tracks.at(harness.lows.toString()).bandsDb[1]) < 0.1);

    // The project and the Edit that plays did not move.
    CHECK(harness.state.toValue() == projectBefore);
    const auto again = harness.measure();
    CHECK(std::abs(again->tracks.at(harness.highs.toString()).bandsDb[5] -
                   before->tracks.at(harness.highs.toString()).bandsDb[5]) < 0.05);
    CHECK(harness.tapsInLiveEdit() == 0);
}

namespace
{
void timeSixteenTracks(bool samplers)
{
    // Twelve 4OSC tracks playing notes and four recordings, 90 bars at
    // 120 BPM (180 s): the size of a song the brief asks to measure under
    // 20 s. What the user's own plugins cost is theirs and is not here.
    MixHarness harness;
    const auto pattern = PatternId::generate();
    REQUIRE(harness.bus.execute(std::make_unique<CreatePattern>(pattern, "Couplet", 16.0)).ok());
    for (int index = 0; index < 12; ++index)
    {
        const auto track = TrackId::generate();
        REQUIRE(harness.bus.execute(std::make_unique<AddTrack>(track, "Synthé " + std::to_string(index), 0.0))
                    .ok());
        const auto row = ClipId::generate();
        REQUIRE(harness.bus.execute(std::make_unique<AddPatternTrack>(pattern, row, track)).ok());
        for (int step = 0; step < 32; ++step)
        {
            Note note{};
            note.id = NoteId::generate();
            note.pitch = 36 + 3 * index + (step % 5);
            note.velocity = 90;
            note.startBeats = step * 0.5;
            note.lengthBeats = 0.45;
            REQUIRE(harness.bus.execute(std::make_unique<AddNote>(row, note)).ok());
        }
    }
    for (int bar = 0; bar < 90; bar += 4)
        REQUIRE(
            harness.bus.execute(std::make_unique<PlacePattern>(PlacementId::generate(), pattern, bar * 4.0))
                .ok());
    for (int index = 0; index < 2; ++index)
        static_cast<void>(harness.addTone("Voix " + std::to_string(index), 300.0 + 100.0 * index, -18.0));

    const auto started = juce::Time::getMillisecondCounterHiRes();
    auto render = MixRender::prepare(harness.host.edit(), harness.state, nullptr, nullptr, &harness.store);
    REQUIRE(render != nullptr);
    const auto prepared = juce::Time::getMillisecondCounterHiRes();
    std::unique_ptr<MixRender::Measured> measured;
    std::atomic<bool> cancelled{false};
    std::atomic<bool> done{false};
    std::thread worker{[&]
                       {
                           measured = render->run(cancelled, {});
                           done = true;
                       }};
    while (!done)
        juce::MessageManager::getInstance()->runDispatchLoopUntil(10);
    worker.join();
    REQUIRE(measured != nullptr);
    const auto finished = juce::Time::getMillisecondCounterHiRes();
    MESSAGE(std::string{samplers ? "16 tracks (samplers), " : "16 tracks (4OSC), "}
            << measured->master.seconds << " s of song: copy " << (prepared - started) << " ms, render and "
            << "analysis " << measured->renderSeconds << " s, total " << (finished - started) / 1000.0
            << " s");
    CHECK(measured->tracks.size() == 16);
    CHECK(measured->master.seconds > 179.0);
}
} // namespace

TEST_CASE("A render waiting for a message that never comes stops when its thread is told to")
{
    MixHarness harness;
    static_cast<void>(harness.addTone("Voix", 300.0, -18.0));
    auto render = MixRender::prepare(harness.host.edit(), harness.state, nullptr, nullptr, &harness.store);
    REQUIRE(render != nullptr);

    // The message loop does not turn, as once the application quits.
    std::atomic<bool> cancelled{true};
    std::atomic<bool> done{false};
    daw::engine::RenderThread worker{[&]
                                     {
                                         static_cast<void>(render->run(cancelled, {}));
                                         done = true;
                                     }};
    juce::Thread::sleep(300);
    CHECK_FALSE(done); // cancelled, and still waiting: the flag alone does not end it

    const auto told = juce::Time::getMillisecondCounterHiRes();
    worker.stop();
    CHECK(done);
    CHECK(juce::Time::getMillisecondCounterHiRes() - told < 1000.0);
}

TEST_CASE("Timing: sixteen tracks of three minutes, twelve of them on 4OSC")
{
    timeSixteenTracks(false);
}

TEST_CASE("Timing: sixteen tracks of three minutes, twelve of them sampler channels")
{
    timeSixteenTracks(true);
}

TEST_CASE("The flux of a proposal is captured on its copy: each place, a second of it, the change heard")
{
    MixHarness harness;
    auto proposed = harness.state;
    REQUIRE(proposed.setTrackVolume(harness.lows, -6.0).ok());

    std::map<std::tuple<std::string, std::string, bool>, std::vector<float>> captured;
    double rate = 0.0;
    static_cast<void>(harness.measure(
        &proposed,
        nullptr,
        // The tones last six seconds: from 5.5 s, half a second of them,
        // then silence.
        [](MixRender& render) { render.captureFlux(5.5, 1.0); },
        [&](MixRender& render)
        {
            captured = render.fluxCaptured();
            rate = render.fluxRate();
        }));

    const auto peakDb = [&](TrackId track, const std::string& slot)
    {
        // The tones are recordings, summed in the strip: its taps.
        const auto found = captured.find({track.toString(), slot, false});
        REQUIRE(found != captured.end());
        CHECK(found->second.size() == static_cast<std::size_t>(std::llround(rate)));
        float peak = 0.0f;
        for (const auto sample : found->second)
            peak = std::max(peak, std::abs(sample));
        return 20.0 * std::log10(std::max(1e-9, static_cast<double>(peak)));
    };

    // The fader of the bass lowered 6 dB by the proposal, the lead's left
    // alone: both take the pan law (3 dB), the bass 6 more.
    const auto bass = peakDb(harness.lows, "source") - peakDb(harness.lows, "fader");
    const auto lead = peakDb(harness.highs, "source") - peakDb(harness.highs, "fader");
    MESSAGE("from the source to after the fader: bass " << bass << " dB, lead " << lead << " dB");
    CHECK(peakDb(harness.lows, "source") == doctest::Approx(-12.0).epsilon(0.02));
    CHECK(bass == doctest::Approx(9.0).epsilon(0.05));
    CHECK(lead == doctest::Approx(3.0).epsilon(0.1));
    CHECK(captured.contains({ProjectState::masterTrackId().toString(), "fader", false}));

    const auto& source = captured.at({harness.lows.toString(), "source", false});
    const auto half = source.size() / 2;
    const auto loudest = [&](std::size_t from, std::size_t to)
    {
        float peak = 0.0f;
        for (auto index = from; index < to; ++index)
            peak = std::max(peak, std::abs(source[index]));
        return peak;
    };
    // Away from the end of the tones by a tenth of a second on each side.
    const auto margin = static_cast<std::size_t>(rate / 10.0);
    const auto early = loudest(0, half - margin);
    const auto late = loudest(half + margin, source.size());
    CHECK(early > 0.2f);
    CHECK(late < 1e-4f);
}
