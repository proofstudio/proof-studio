// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "EngineTestSupport.h"
#include "TestSettings.h"
#include "daw/domain/commands/PatternCommands.h"
#include "daw/domain/commands/PluginCommands.h"
#include "daw/domain/commands/SampleCommands.h"
#include "daw/domain/commands/SetTrackVolume.h"
#include "daw/domain/project/InternalEffects.h"
#include "daw/engine/ContentStore.h"
#include "daw/ui/model/Inserts.h"

#include <tracktion_engine/utilities/tracktion_TestUtilities.h>

#include <algorithm>
#include <cmath>
#include <memory>
#include <random>
#include <vector>

#include <doctest/doctest.h>

using namespace daw::domain;

// The effects of the DAW, proved where they act: in the rendered sound. A
// parameter read back from the Edit would agree with any projection; a
// spectrum does not.

namespace
{

constexpr double sourceRate = 44100.0;
constexpr double sourceSeconds = 4.0;

juce::MemoryBlock wavOf(const juce::AudioBuffer<float>& buffer)
{
    juce::MemoryBlock bytes;
    {
        std::unique_ptr<juce::OutputStream> stream = std::make_unique<juce::MemoryOutputStream>(bytes, false);
        juce::WavAudioFormat wav;
        auto writer = wav.createWriterFor(stream,
                                          juce::AudioFormatWriterOptions{}
                                              .withSampleRate(sourceRate)
                                              .withNumChannels(1)
                                              .withBitsPerSample(24));
        REQUIRE(writer != nullptr);
        REQUIRE(writer->writeFromAudioSampleBuffer(buffer, 0, buffer.getNumSamples()));
    }
    return bytes;
}

// White noise at -12 dBFS RMS: every band of the spectrum holds energy.
juce::MemoryBlock noise()
{
    juce::AudioBuffer<float> buffer{1, static_cast<int>(sourceSeconds * sourceRate)};
    std::mt19937 random{20};
    std::normal_distribution<float> gauss{0.0f, 0.25f};
    for (int index = 0; index < buffer.getNumSamples(); ++index)
        buffer.setSample(0, index, std::clamp(gauss(random), -0.99f, 0.99f));
    return wavOf(buffer);
}

// Short loud hits over a quiet tone: a high crest factor, which a compressor
// with a fast attack brings down.
juce::MemoryBlock hits()
{
    juce::AudioBuffer<float> buffer{1, static_cast<int>(sourceSeconds * sourceRate)};
    for (int index = 0; index < buffer.getNumSamples(); ++index)
    {
        const auto time = static_cast<double>(index) / sourceRate;
        const auto sinceHit = std::fmod(time, 0.5);
        const auto envelope = sinceHit < 0.05 ? 0.9 : 0.25;
        buffer.setSample(0, index, static_cast<float>(envelope * std::sin(2.0 * 3.14159265 * 220.0 * time)));
    }
    return wavOf(buffer);
}

struct EffectHarness
{
    // The source is played either as a recording on the timeline, or as the
    // sample of a sampler channel held for its whole length: the two roads a
    // sound takes through a track, and an effect has to be on both.
    enum class Road
    {
        recording,
        sampler
    };

    explicit EffectHarness(const juce::MemoryBlock& source, Road road = Road::recording)
        : registry{CommandRegistry::withBuiltinCommands()}
        , bus{state, registry}
        , host{"daw_engine_tests", daw::testing::engineSettingsFolder()}
        , folder{juce::File::createTempFile("effects")}
        , store{folder.getChildFile("blobs")}
        , projector{host.edit(), state, nullptr, &store}
    {
        bus.addObserver(projector);
        Track track{};
        track.id = trackId;
        track.name = "Source";
        REQUIRE(state.addTrack(track).ok());
        projector.reconcile();

        auto blob = store.put(source.getData(), source.getSize());
        REQUIRE(blob.ok());
        SampleRef sample;
        sample.blob = blob.value();
        sample.name = "source.wav";
        sample.format = "wav";
        sample.seconds = sourceSeconds;
        if (road == Road::recording)
        {
            REQUIRE(bus.execute(std::make_unique<PlaceAudio>(AudioClipId::generate(), trackId, sample, 0.0))
                        .ok());
            return;
        }

        REQUIRE(bus.execute(std::make_unique<SetTrackSample>(trackId, sample)).ok());
        const auto pattern = PatternId::generate();
        const auto row = ClipId::generate();
        const auto beats = sourceSeconds * 2.0; // 120 BPM
        REQUIRE(bus.execute(std::make_unique<CreatePattern>(pattern, "Source", beats)).ok());
        REQUIRE(bus.execute(std::make_unique<AddPatternTrack>(pattern, row, trackId)).ok());
        Note held{};
        held.id = NoteId::generate();
        held.pitch = 60;
        held.velocity = 127;
        held.startBeats = 0.0;
        held.lengthBeats = beats;
        REQUIRE(bus.execute(std::make_unique<AddNote>(row, held)).ok());
        REQUIRE(bus.execute(std::make_unique<PlacePattern>(PlacementId::generate(), pattern, 0.0)).ok());
    }

    ~EffectHarness() { static_cast<void>(folder.deleteRecursively()); }

    PluginId insert(std::string_view identifier)
    {
        PluginInstance effect{};
        effect.id = PluginId::generate();
        effect.ref = PluginRef{std::string{PluginRef::internalFormat}, std::string{identifier}, "effet"};
        REQUIRE(bus.execute(std::make_unique<InsertPlugin>(trackId, effect, 0)).ok());
        return effect.id;
    }

    void set(PluginId id, std::string_view parameter, double value)
    {
        REQUIRE(bus.execute(std::make_unique<SetPluginParameter>(id, std::string{parameter}, value)).ok());
    }

    juce::AudioBuffer<float> render()
    {
        auto rendered = tracktion::test_utilities::renderToAudioBuffer(host.edit());
        REQUIRE(rendered.buffer.getNumSamples() > static_cast<int>(sourceRate));
        renderedRate = rendered.sampleRate;
        return rendered.buffer;
    }

    ProjectState state;
    CommandRegistry registry;
    CommandBus bus;
    daw::engine::EngineHost host;
    juce::File folder;
    daw::engine::ContentStore store;
    daw::engine::ProjectProjector projector;
    TrackId trackId{TrackId::generate()};
    double renderedRate{sourceRate};
};

// Mean power in a band, in dB, averaged over the whole render with 4096-point
// Hann windows: what the spectrum of the rendered file holds there.
double bandDb(const juce::AudioBuffer<float>& buffer, double rate, double low, double high)
{
    constexpr int order = 12;
    constexpr int size = 1 << order;
    juce::dsp::FFT fft{order};
    juce::dsp::WindowingFunction<float> window{size, juce::dsp::WindowingFunction<float>::hann, false};
    std::vector<float> frame(2 * size);
    double total = 0.0;
    int frames = 0;
    for (int start = size; start + size < buffer.getNumSamples() - size; start += size / 2)
    {
        std::fill(frame.begin(), frame.end(), 0.0f);
        for (int index = 0; index < size; ++index)
            frame[static_cast<std::size_t>(index)] = buffer.getSample(0, start + index);
        window.multiplyWithWindowingTable(frame.data(), size);
        fft.performFrequencyOnlyForwardTransform(frame.data());
        for (int bin = 1; bin < size / 2; ++bin)
        {
            const auto frequency = bin * rate / size;
            if (frequency >= low && frequency < high)
                total += static_cast<double>(frame[static_cast<std::size_t>(bin)]) *
                         frame[static_cast<std::size_t>(bin)];
        }
        ++frames;
    }
    REQUIRE(frames > 0);
    return 10.0 * std::log10(total / frames + 1e-30);
}

// The crest factor the mix measures: the loudest 10 ms against the whole, in
// RMS. Not the sample peak against the RMS: a compressor without look-ahead
// lets the first cycle of a hit through, and a peak-based figure would say
// nothing of what it did to the hit.
double crestFactorDb(const juce::AudioBuffer<float>& buffer)
{
    const auto window = static_cast<int>(0.010 * sourceRate);
    float loudest = 0.0f;
    for (int start = 0; start + window <= buffer.getNumSamples(); start += window)
        loudest = std::max(loudest, buffer.getRMSLevel(0, start, window));
    const auto rms = buffer.getRMSLevel(0, 0, buffer.getNumSamples());
    REQUIRE(rms > 0.0f);
    return 20.0 * std::log10(loudest / rms);
}

} // namespace

TEST_CASE(
    "The equaliser of the DAW: a -6 dB bell at 1 kHz is a 6 dB dip in the rendered spectrum, there only")
{
    for (const auto road : {EffectHarness::Road::recording, EffectHarness::Road::sampler})
    {
        CAPTURE(road == EffectHarness::Road::recording ? "recording" : "sampler");
        EffectHarness harness{noise(), road};
        const auto flat = harness.render();

        const auto eq = harness.insert(internal::equaliser);
        harness.set(eq, internal::mid1Frequency, 1000.0);
        harness.set(eq, internal::mid1Gain, -6.0);
        harness.set(eq, internal::mid1Q, 4.0);
        const auto dipped = harness.render();

        const auto rate = harness.renderedRate;
        const auto at1k = bandDb(dipped, rate, 970.0, 1030.0) - bandDb(flat, rate, 970.0, 1030.0);
        const auto at100 = bandDb(dipped, rate, 90.0, 110.0) - bandDb(flat, rate, 90.0, 110.0);
        const auto at8k = bandDb(dipped, rate, 7500.0, 8500.0) - bandDb(flat, rate, 7500.0, 8500.0);
        MESSAGE("rendered: " << at1k << " dB at 1 kHz, " << at100 << " dB at 100 Hz, " << at8k
                             << " dB at 8 kHz");
        CHECK(at1k == doctest::Approx(-6.0).epsilon(0.08));
        CHECK(std::abs(at100) < 0.3);
        CHECK(std::abs(at8k) < 0.3);

        // The curve the screen draws is the one the render measured.
        const auto* drawn = harness.state.findPlugin(eq);
        REQUIRE(drawn != nullptr);
        CHECK(std::abs(equaliserGainDb(*drawn, 1000.0, rate) - at1k) < 0.5);

        // Bypassed, it does nothing.
        REQUIRE(harness.bus.execute(std::make_unique<SetPluginBypassed>(eq, true)).ok());
        const auto bypassed = harness.render();
        CHECK(std::abs(bandDb(bypassed, rate, 970.0, 1030.0) - bandDb(flat, rate, 970.0, 1030.0)) < 0.3);
    }
}

TEST_CASE("The high-pass of the DAW's equaliser empties the low end of the render, and is off at 20 Hz")
{
    EffectHarness harness{noise()};
    const auto flat = harness.render();
    const auto rate = harness.renderedRate;

    const auto eq = harness.insert(internal::equaliser);
    harness.set(eq, internal::highPassFrequency, internal::highPassOff);
    const auto off = harness.render();
    CHECK(std::abs(bandDb(off, rate, 25.0, 45.0) - bandDb(flat, rate, 25.0, 45.0)) < 0.3);

    harness.set(eq, internal::highPassFrequency, 300.0);
    const auto cut = harness.render();
    const auto at40 = bandDb(cut, rate, 30.0, 50.0) - bandDb(flat, rate, 30.0, 50.0);
    const auto at3k = bandDb(cut, rate, 2800.0, 3200.0) - bandDb(flat, rate, 2800.0, 3200.0);
    MESSAGE("high-pass at 300 Hz: " << at40 << " dB at 40 Hz, " << at3k << " dB at 3 kHz");
    CHECK(at40 < -30.0);
    CHECK(std::abs(at3k) < 0.3);
}

TEST_CASE("The compressor of the DAW lowers the crest factor of what it renders")
{
    EffectHarness harness{hits()};
    const auto open = harness.render();
    const auto before = crestFactorDb(open);

    const auto comp = harness.insert(internal::compressor);
    harness.set(comp, internal::threshold, -12.0);
    harness.set(comp, internal::ratio, 8.0);
    harness.set(comp, internal::attack, 0.3);
    harness.set(comp, internal::release, 50.0);
    const auto squeezed = harness.render();
    const auto after = crestFactorDb(squeezed);
    MESSAGE("crest factor: " << before << " dB open, " << after << " dB compressed");
    CHECK(after < before - 3.0);

    // A gentle ratio does less than a hard one: the effect follows the number.
    harness.set(comp, internal::ratio, 1.5);
    const auto gentle = crestFactorDb(harness.render());
    MESSAGE("crest factor at 1.5:1: " << gentle << " dB");
    CHECK(gentle > after + 1.0);
}

// plugin.move: the engine moves the plugins it holds, it does not make
// them again; and what is heard is the chain in its new order.
TEST_CASE(
    "A plugin moved in its chain is the same plugin in the engine, and the render follows its new place")
{
    // A track that plays a recording carries its chain twice, on itself and
    // on its companion: each one is looked at.
    const auto partsIn = [](tracktion::AudioTrack& track, PluginId id)
    {
        std::vector<tracktion::Plugin*> parts;
        for (auto* plugin : track.pluginList.getPlugins())
            if (plugin->state.getProperty("dawDomainPluginId").toString() == juce::String(id.toString()))
                parts.push_back(plugin);
        return parts;
    };

    // A high shelf of +12 dB and a hard compressor: before the compressor the
    // boost is squeezed, after it the boost is heard whole.
    EffectHarness moved{noise()};
    const auto eq = moved.insert(internal::equaliser);
    moved.set(eq, internal::highFrequency, 1000.0);
    moved.set(eq, internal::highGain, 12.0);
    const auto comp = moved.insert(internal::compressor); // inserted at 0: in front of the equaliser
    moved.set(comp, internal::threshold, -30.0);
    moved.set(comp, internal::ratio, 8.0);
    const auto before = moved.render();

    struct Held
    {
        tracktion::AudioTrack* track;
        std::vector<tracktion::Plugin*> eq;
        std::vector<tracktion::Plugin*> comp;
    };
    std::vector<Held> held;
    for (auto* track : tracktion::getAudioTracks(moved.host.edit()))
    {
        auto eqParts = partsIn(*track, eq);
        auto compParts = partsIn(*track, comp);
        if (eqParts.empty() && compParts.empty())
            continue;
        REQUIRE(eqParts.size() == 2); // the high-pass and the four bands
        REQUIRE(compParts.size() == 1);
        CHECK(track->pluginList.indexOf(compParts.front()) < track->pluginList.indexOf(eqParts.front()));
        held.push_back({track, eqParts, compParts});
    }
    REQUIRE_FALSE(held.empty());

    REQUIRE(moved.bus.execute(std::make_unique<MovePlugin>(comp, 1)).ok());
    for (const auto& chain : held)
    {
        const auto& list = chain.track->pluginList;
        CHECK(partsIn(*chain.track, eq) == chain.eq);
        CHECK(partsIn(*chain.track, comp) == chain.comp);
        CHECK(list.indexOf(chain.eq.back()) < list.indexOf(chain.comp.front()));
        CHECK(list.indexOf(chain.eq.front()) + 1 == list.indexOf(chain.eq.back()));
    }
    const auto after = moved.render();

    // The same chain, made directly in the new order.
    EffectHarness made{noise()};
    const auto comp2 = made.insert(internal::compressor);
    made.set(comp2, internal::threshold, -30.0);
    made.set(comp2, internal::ratio, 8.0);
    const auto eq2 = made.insert(internal::equaliser); // at 0: in front
    made.set(eq2, internal::highFrequency, 1000.0);
    made.set(eq2, internal::highGain, 12.0);
    const auto expected = made.render();

    const auto rms = [](const juce::AudioBuffer<float>& buffer)
    { return buffer.getRMSLevel(0, 0, buffer.getNumSamples()); };
    REQUIRE(after.getNumSamples() == expected.getNumSamples());
    juce::AudioBuffer<float> difference{after};
    difference.addFrom(0, 0, expected, 0, 0, expected.getNumSamples(), -1.0f);
    const auto apart = 20.0 * std::log10(rms(difference) / rms(expected) + 1e-12);
    juce::AudioBuffer<float> reordered{after};
    reordered.addFrom(0, 0, before, 0, 0, before.getNumSamples(), -1.0f);
    const auto orders = 20.0 * std::log10(rms(reordered) / rms(after) + 1e-12);
    MESSAGE("moved against made in that order: " << apart << " dB ; the two orders differ by " << orders
                                                 << " dB");
    CHECK(apart < -60.0);
    CHECK(orders > -20.0);
}

// A project from before schema 11, brought to the inserts at its opening:
// the channel's effects move after its fader, onto its insert.
// The same sound when they are linear. A compressor now hears the channel's
// fader, its pan law included: -3 dB at the centre even at 0 dB,
// measured here.
TEST_CASE("An older project moved to inserts renders the same with linear effects, and a compressor hears "
          "its fader")
{
    const auto apartDb = [](const juce::AudioBuffer<float>& a, const juce::AudioBuffer<float>& b)
    {
        const auto length = std::min(a.getNumSamples(), b.getNumSamples());
        juce::AudioBuffer<float> difference{1, length};
        difference.copyFrom(0, 0, a, 0, 0, length);
        difference.addFrom(0, 0, b, 0, 0, length, -1.0f);
        return 20.0 * std::log10(difference.getRMSLevel(0, 0, length) / b.getRMSLevel(0, 0, length) + 1e-12);
    };
    const auto toInserts = [](EffectHarness& harness)
    {
        auto commands = daw::ui::inserts::toInserts(
            harness.state, [](const PluginRef&) { return false; }, [] { return TrackId::generate(); });
        REQUIRE_FALSE(commands.empty());
        GroupOptions group{};
        group.label = "mis aux inserts";
        REQUIRE(harness.bus.executeGroup(std::move(commands), group).ok());
        REQUIRE(harness.state.findTrack(harness.trackId)->plugins.empty());
    };

    // A high shelf of +12 dB, the fader at -6 dB.
    EffectHarness linear{noise()};
    const auto eq = linear.insert(internal::equaliser);
    linear.set(eq, internal::highFrequency, 1000.0);
    linear.set(eq, internal::highGain, 12.0);
    REQUIRE(linear.bus.execute(std::make_unique<SetTrackVolume>(linear.trackId, -6.0)).ok());
    const auto linearBefore = linear.render();
    toInserts(linear);
    const auto linearAfter = linear.render();

    // A hard compressor, the fader at 0 dB (-3 dB by the pan law), then at
    // -12 dB.
    EffectHarness flat{hits()};
    const auto comp = flat.insert(internal::compressor);
    flat.set(comp, internal::threshold, -30.0);
    flat.set(comp, internal::ratio, 8.0);
    const auto flatBefore = flat.render();
    toInserts(flat);
    const auto flatAfter = flat.render();

    EffectHarness lowered{hits()};
    const auto squeeze = lowered.insert(internal::compressor);
    lowered.set(squeeze, internal::threshold, -30.0);
    lowered.set(squeeze, internal::ratio, 8.0);
    REQUIRE(lowered.bus.execute(std::make_unique<SetTrackVolume>(lowered.trackId, -12.0)).ok());
    const auto loweredBefore = lowered.render();
    toInserts(lowered);
    const auto loweredAfter = lowered.render();

    const auto linearApart = apartDb(linearAfter, linearBefore);
    const auto flatApart = apartDb(flatAfter, flatBefore);
    const auto loweredApart = apartDb(loweredAfter, loweredBefore);
    MESSAGE("before against after: equaliser, fader -6 dB: "
            << linearApart << " dB ; compressor, fader 0 dB: " << flatApart
            << " dB ; compressor, fader -12 dB: " << loweredApart << " dB");
    CHECK(linearApart < -60.0);
    CHECK(flatApart > -40.0);
    CHECK(loweredApart > flatApart);
}

// The sidechain (schema 13): a bass at 1 kHz, a kick of 60 Hz bursts on another strip.
namespace
{

juce::MemoryBlock steadyTone(double frequency, double amplitude)
{
    juce::AudioBuffer<float> buffer{1, static_cast<int>(sourceSeconds * sourceRate)};
    for (int index = 0; index < buffer.getNumSamples(); ++index)
        buffer.setSample(
            0,
            index,
            static_cast<float>(amplitude * std::sin(2.0 * 3.14159265 * frequency * index / sourceRate)));
    return wavOf(buffer);
}

// 60 ms of 60 Hz at 0.9 at the start of every half second, silence between.
juce::MemoryBlock kickBursts()
{
    juce::AudioBuffer<float> buffer{1, static_cast<int>(sourceSeconds * sourceRate)};
    for (int index = 0; index < buffer.getNumSamples(); ++index)
    {
        const auto time = static_cast<double>(index) / sourceRate;
        const auto on = std::fmod(time, 0.5) < 0.06;
        buffer.setSample(
            0, index, on ? static_cast<float>(0.9 * std::sin(2.0 * 3.14159265 * 60.0 * time)) : 0.0f);
    }
    return wavOf(buffer);
}

// The level of one frequency over a short window, dB: what the bass alone does under the kick.
double
toneDb(const juce::AudioBuffer<float>& buffer, double rate, double frequency, double from, double seconds)
{
    const auto start = static_cast<int>(from * rate);
    const auto count = static_cast<int>(seconds * rate);
    REQUIRE(start + count <= buffer.getNumSamples());
    double real = 0.0;
    double imaginary = 0.0;
    for (int index = 0; index < count; ++index)
    {
        const auto phase = 2.0 * 3.14159265358979 * frequency * index / rate;
        const auto sample = static_cast<double>(buffer.getSample(0, start + index));
        real += sample * std::cos(phase);
        imaginary += sample * std::sin(phase);
    }
    return 20.0 * std::log10(2.0 * std::sqrt(real * real + imaginary * imaginary) / count + 1e-12);
}

} // namespace

TEST_CASE("A compressor that listens to the kick lowers the bass on its hits, and only then")
{
    EffectHarness harness{steadyTone(1000.0, 0.25)};
    Track kick{};
    kick.id = TrackId::generate();
    kick.name = "Kick";
    REQUIRE(harness.state.addTrack(kick).ok());
    harness.projector.reconcile();
    const auto bursts = kickBursts();
    auto blob = harness.store.put(bursts.getData(), bursts.getSize());
    REQUIRE(blob.ok());
    SampleRef sample;
    sample.blob = blob.value();
    sample.name = "kick.wav";
    sample.format = "wav";
    sample.seconds = sourceSeconds;
    REQUIRE(harness.bus.execute(std::make_unique<PlaceAudio>(AudioClipId::generate(), kick.id, sample, 0.0))
                .ok());

    const auto comp = harness.insert(internal::compressor);
    harness.set(comp, internal::threshold, -20.0);
    harness.set(comp, internal::ratio, 6.0);
    harness.set(comp, internal::attack, 1.0);
    harness.set(comp, internal::release, 60.0);

    // The bass on the hits (15 to 45 ms after each) and between them (350 to 380 ms after).
    struct Levels
    {
        double hit{0.0};
        double rest{0.0};
    };
    const auto levels = [&harness]
    {
        const auto rendered = harness.render();
        Levels out;
        for (int beat = 1; beat <= 6; ++beat)
        {
            out.hit += toneDb(rendered, harness.renderedRate, 1000.0, 0.5 * beat + 0.015, 0.03) / 6.0;
            out.rest += toneDb(rendered, harness.renderedRate, 1000.0, 0.5 * beat + 0.35, 0.03) / 6.0;
        }
        return out;
    };

    const auto own = levels();
    MESSAGE("its own strip: " << own.hit << " dB on the hits, " << own.rest << " dB between");
    CHECK(std::abs(own.hit - own.rest) < 1.0);

    REQUIRE(harness.bus.execute(std::make_unique<SetPluginSidechain>(comp, kick.id)).ok());
    const auto ducked = levels();
    MESSAGE("the kick: " << ducked.hit << " dB on the hits, " << ducked.rest << " dB between");
    CHECK(ducked.hit < ducked.rest - 3.0);
    // Between the hits nothing triggers it: the bass is back, louder than when it compressed itself.
    CHECK(ducked.rest > own.rest + 3.0);

    REQUIRE(harness.bus.execute(std::make_unique<SetPluginSidechain>(comp, std::nullopt)).ok());
    const auto again = levels();
    CHECK(std::abs(again.hit - again.rest) < 1.0);
    CHECK(again.rest == doctest::Approx(own.rest).epsilon(0.02));
}

TEST_CASE("The limiter of the DAW holds what it renders under its ceiling, and makes it louder")
{
    EffectHarness harness{hits()};
    const auto open = harness.render();
    const auto before = open.getRMSLevel(0, 0, open.getNumSamples());

    const auto limiter = harness.insert(internal::limiter);
    harness.set(limiter, internal::limiterGain, 9.0);
    harness.set(limiter, internal::limiterCeiling, -1.0);
    const auto limited = harness.render();
    const auto peak = limited.getMagnitude(0, 0, limited.getNumSamples());
    const auto after = limited.getRMSLevel(0, 0, limited.getNumSamples());
    MESSAGE("peak " << juce::Decibels::gainToDecibels(peak) << " dBFS, level "
                    << juce::Decibels::gainToDecibels(before) << " -> "
                    << juce::Decibels::gainToDecibels(after));
    // The hits at 0.9 pushed 9 dB would reach +8 dBFS: held at -1, before the strip's own pan law,
    // which the open render shows on the same hits.
    const auto law = juce::Decibels::gainToDecibels(open.getMagnitude(0, 0, open.getNumSamples()) / 0.9f);
    CHECK(juce::Decibels::gainToDecibels(peak) - law == doctest::Approx(-1.0).epsilon(0.1));
    CHECK(juce::Decibels::gainToDecibels(after) > juce::Decibels::gainToDecibels(before) + 3.0);

    // No gain: nothing passes -1 dBFS in this source, the render is the source again.
    harness.set(limiter, internal::limiterGain, 0.0);
    const auto idle = harness.render();
    CHECK(juce::Decibels::gainToDecibels(idle.getRMSLevel(0, 0, idle.getNumSamples())) ==
          doctest::Approx(juce::Decibels::gainToDecibels(before)).epsilon(0.01));
}

// The level of a window of a render, dB.
namespace
{

double windowDb(const juce::AudioBuffer<float>& buffer, double rate, double from, double seconds)
{
    const auto start = static_cast<int>(from * rate);
    const auto count = static_cast<int>(seconds * rate);
    REQUIRE(start + count <= buffer.getNumSamples());
    return juce::Decibels::gainToDecibels(buffer.getRMSLevel(0, start, count), -120.0f);
}

} // namespace

TEST_CASE("The reverb of the DAW gives a tail and no dry sound, and a longer one lasts longer")
{
    // 60 ms of kick at the start of every half second, silence between.
    EffectHarness harness{kickBursts()};
    const auto open = harness.render();
    // 300 to 400 ms after a hit: silence in the source.
    CHECK(windowDb(open, harness.renderedRate, 1.3, 0.1) < -80.0);

    const auto reverb = harness.insert(internal::reverb);
    harness.set(reverb, internal::reverbDecay, 0.4);
    const auto shortTail = harness.render();
    harness.set(reverb, internal::reverbDecay, 3.0);
    const auto longTail = harness.render();
    const auto brief = windowDb(shortTail, harness.renderedRate, 1.3, 0.1);
    const auto lasting = windowDb(longTail, harness.renderedRate, 1.3, 0.1);
    MESSAGE("300 ms after a hit: " << brief << " dB at 0.4 s, " << lasting << " dB at 3 s");
    CHECK(lasting > -50.0);
    CHECK(lasting > brief + 10.0);
    // The wet sound alone: while the hit plays (its first 25 ms), before the pre-delay and the
    // shortest line let anything out, far less than the hit itself.
    CHECK(windowDb(longTail, harness.renderedRate, 0.0, 0.025) <
          windowDb(open, harness.renderedRate, 0.0, 0.025) - 30.0);
}

TEST_CASE("The echo of the DAW repeats a hit after its time, and no dry sound")
{
    EffectHarness harness{kickBursts()};
    const auto echo = harness.insert(internal::delay);
    harness.set(echo, internal::delayTime, 250.0);
    harness.set(echo, internal::delayFeedback, -30.0);
    const auto rendered = harness.render();
    // The hit of 1.0 s comes back at 1.25 s; nothing of it at 1.0 s itself but the echo of 0.5 s,
    // 30 dB down, and silence at 1.15 s.
    const auto repeat = windowDb(rendered, harness.renderedRate, 1.255, 0.04);
    const auto dry = windowDb(rendered, harness.renderedRate, 1.005, 0.04);
    const auto between = windowDb(rendered, harness.renderedRate, 1.15, 0.04);
    MESSAGE("the repeat " << repeat << " dB, where the hit was " << dry << " dB, between " << between
                          << " dB");
    CHECK(repeat > -20.0);
    CHECK(dry < repeat - 20.0);
    CHECK(between < repeat - 40.0);
}
