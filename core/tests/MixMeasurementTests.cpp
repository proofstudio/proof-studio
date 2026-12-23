// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/domain/mix/Measurement.h"

#include <cmath>
#include <functional>
#include <numbers>
#include <random>
#include <tuple>
#include <vector>

#include <doctest/doctest.h>

using namespace daw::domain::mix;

namespace
{

constexpr double rate = 48000.0;

struct Segment
{
    double seconds;
    double levelDb; // peak amplitude of the sine, dBFS
};

// The 1 kHz stereo sine of EBU Tech 3341, in segments of given levels. Fed in
// blocks of 512, as a render hands them over.
StreamMeasure sineSegments(const std::vector<Segment>& segments, double frequency = 1000.0)
{
    StreamAnalyser analyser{rate};
    std::vector<float> block(512);
    double phase = 0.0;
    for (const auto& segment : segments)
    {
        const auto amplitude = std::pow(10.0, segment.levelDb / 20.0);
        auto remaining = static_cast<std::size_t>(std::lround(segment.seconds * rate));
        while (remaining > 0)
        {
            const auto count = std::min<std::size_t>(remaining, block.size());
            for (std::size_t index = 0; index < count; ++index)
            {
                block[index] = static_cast<float>(amplitude * std::sin(phase));
                phase += 2.0 * std::numbers::pi * frequency / rate;
            }
            analyser.process(block.data(), block.data(), count);
            remaining -= count;
        }
    }
    return analyser.finish();
}

StreamMeasure stereo(double seconds, const std::function<std::pair<float, float>(std::size_t)>& sample)
{
    StreamAnalyser analyser{rate};
    const auto total = static_cast<std::size_t>(seconds * rate);
    std::vector<float> left(total), right(total);
    for (std::size_t index = 0; index < total; ++index)
        std::tie(left[index], right[index]) = sample(index);
    analyser.process(left.data(), right.data(), total);
    return analyser.finish();
}

} // namespace

TEST_CASE("loudness: the stationary sines of EBU Tech 3341, cases 1 and 2")
{
    CHECK(sineSegments({{20.0, -23.0}}).integratedLufs == doctest::Approx(-23.0).epsilon(0.1 / 23.0));
    CHECK(sineSegments({{20.0, -33.0}}).integratedLufs == doctest::Approx(-33.0).epsilon(0.1 / 33.0));
}

TEST_CASE("loudness: the gated programmes of EBU Tech 3341, cases 3, 4 and 5")
{
    const auto three = sineSegments({{10.0, -36.0}, {60.0, -23.0}, {10.0, -36.0}});
    const auto four =
        sineSegments({{10.0, -72.0}, {10.0, -36.0}, {60.0, -23.0}, {10.0, -36.0}, {10.0, -72.0}});
    const auto five = sineSegments({{20.0, -26.0}, {20.1, -20.0}, {20.0, -26.0}});
    MESSAGE("case 3: " << three.integratedLufs << ", case 4: " << four.integratedLufs
                       << ", case 5: " << five.integratedLufs);
    CHECK(std::abs(three.integratedLufs + 23.0) <= 0.1);
    CHECK(std::abs(four.integratedLufs + 23.0) <= 0.1);
    CHECK(std::abs(five.integratedLufs + 23.0) <= 0.1);
}

TEST_CASE("loudness: short-term and momentary maxima of a step")
{
    const auto step = sineSegments({{10.0, -30.0}, {10.0, -20.0}});
    CHECK(step.shortTermMaxLufs == doctest::Approx(-20.0).epsilon(0.01));
    CHECK(step.momentaryMaxLufs == doctest::Approx(-20.0).epsilon(0.01));
}

TEST_CASE("true peak: a sine at a quarter of the rate, sampled 45 degrees off its crest")
{
    // Every sample is at 0.7071 of the crest: the sample peak reads -3 dB, the
    // signal between the samples reaches 0 dB.
    const auto measure =
        stereo(2.0,
               [](std::size_t index)
               {
                   const auto value = static_cast<float>(std::sin(
                       std::numbers::pi / 2.0 * static_cast<double>(index) + std::numbers::pi / 4.0));
                   return std::pair{value, value};
               });
    MESSAGE("sample peak " << measure.samplePeakDb << " dB, true peak " << measure.truePeakDb << " dBTP");
    CHECK(measure.samplePeakDb == doctest::Approx(-3.01).epsilon(0.01));
    CHECK(measure.truePeakDb > -0.4);
    CHECK(measure.truePeakDb < 0.3);
}

TEST_CASE("bands: a 1 kHz sine sits in the 1 kHz octave, at its mean square")
{
    const auto measure = sineSegments({{5.0, 0.0}});
    CHECK(measure.bandsDb[5] == doctest::Approx(-3.01).epsilon(0.03));
    for (std::size_t band = 0; band < bandCount; ++band)
    {
        if (band != 5)
            CHECK(measure.bandsDb[band] < measure.bandsDb[5] - 40.0);
    }
}

TEST_CASE("bands: white noise climbs 3 dB an octave")
{
    std::mt19937 random{3};
    std::normal_distribution<float> gauss{0.0f, 0.1f};
    const auto measure = stereo(10.0,
                                [&](std::size_t)
                                {
                                    const auto value = gauss(random);
                                    return std::pair{value, value};
                                });
    for (std::size_t band = 3; band + 1 < bandCount - 1; ++band)
        CHECK(measure.bandsDb[band + 1] - measure.bandsDb[band] == doctest::Approx(3.01).epsilon(0.1));
}

TEST_CASE("stereo width: mono, opposite, and two unrelated channels")
{
    std::mt19937 random{5};
    std::normal_distribution<float> gauss{0.0f, 0.1f};
    const auto mono = stereo(2.0,
                             [&](std::size_t)
                             {
                                 const auto value = gauss(random);
                                 return std::pair{value, value};
                             });
    const auto opposite = stereo(2.0,
                                 [&](std::size_t)
                                 {
                                     const auto value = gauss(random);
                                     return std::pair{value, -value};
                                 });
    const auto wide = stereo(2.0, [&](std::size_t) { return std::pair{gauss(random), gauss(random)}; });
    CHECK(mono.correlation == doctest::Approx(1.0));
    CHECK(mono.sideShare == doctest::Approx(0.0));
    CHECK(opposite.correlation == doctest::Approx(-1.0));
    CHECK(opposite.sideShare == doctest::Approx(1.0));
    CHECK(std::abs(wide.correlation) < 0.05);
    CHECK(wide.sideShare == doctest::Approx(0.5).epsilon(0.05));
}

TEST_CASE("crest factor: a steady sine has none, a hit over a quiet tone has some")
{
    const auto steady = sineSegments({{4.0, -10.0}});
    CHECK(std::abs(steady.crestDb) < 0.2);
    const auto hits = stereo(4.0,
                             [](std::size_t index)
                             {
                                 const auto time = static_cast<double>(index) / rate;
                                 const auto loud = std::fmod(time, 0.5) < 0.05;
                                 const auto value = static_cast<float>(
                                     (loud ? 0.9 : 0.1) * std::sin(2.0 * std::numbers::pi * 220.0 * time));
                                 return std::pair{value, value};
                             });
    MESSAGE("crest of hits: " << hits.crestDb << " dB");
    CHECK(hits.crestDb > 8.0);
}

TEST_CASE("activity: silence then a tone plays half the time")
{
    const auto half = sineSegments({{10.0, -200.0}, {10.0, -20.0}});
    CHECK(half.activeShare == doctest::Approx(0.5).epsilon(0.05));
}

TEST_CASE("a kick's margin on its hits sees what masking cannot: the level of the bass under it")
{
    // A kick that decays from -6 to -46 dB at every beat, over a bass held at
    // -20 then at -30. Each hit crosses the bass on its way down at both
    // levels; the margin on the loudest fifth of the hops moves by the 10 dB.
    const auto stream = [](const std::function<float(int)>& level)
    {
        StreamMeasure out;
        for (int hop = 0; hop < 200; ++hop)
        {
            std::array<float, bandCount> bands{};
            bands.fill(-120.0f);
            bands[1] = level(hop);
            out.hopBands.push_back(bands);
            out.hopActive.push_back(true);
        }
        return out;
    };
    const auto kick = stream([](int hop) { return -6.0f - 4.0f * static_cast<float>(hop % 10); });
    const auto loud = stream([](int) { return -20.0f; });
    const auto quiet = stream([](int) { return -30.0f; });

    const auto overLoud = hitMarginDb(kick, loud, 1);
    const auto overQuiet = hitMarginDb(kick, quiet, 1);
    REQUIRE(overLoud.has_value());
    REQUIRE(overQuiet.has_value());
    // The loudest fifth: the hops at -6 and -10 dB, a mean of -8.
    CHECK(*overLoud == doctest::Approx(12.0));
    CHECK(*overQuiet == doctest::Approx(22.0));
    CHECK_FALSE(hitMarginDb(kick, StreamMeasure{}, 1).has_value());

    // A kick that stops while the bass holds (the demonstration: 13 bars of 95): its silence
    // is not where it plays, the margin stays. Over the whole song it was -4 dB.
    auto stops = kick;
    auto longBass = loud;
    for (int hop = 0; hop < 800; ++hop)
    {
        std::array<float, bandCount> silent{};
        silent.fill(-120.0f);
        stops.hopBands.push_back(silent);
        stops.hopActive.push_back(false);
        longBass.hopBands.push_back(loud.hopBands.front());
        longBass.hopActive.push_back(true);
    }
    const auto overHeld = hitMarginDb(stops, longBass, 1);
    REQUIRE(overHeld.has_value());
    CHECK(*overHeld == doctest::Approx(12.0));
    auto never = stops;
    never.hopActive.assign(never.hopActive.size(), false);
    CHECK_FALSE(hitMarginDb(never, longBass, 1).has_value());
}

TEST_CASE("masking: two lows at the same level overlap in their octave, a high does not")
{
    const auto kick = sineSegments({{8.0, -12.0}}, 55.0);
    const auto bass = sineSegments({{8.0, -14.0}}, 70.0);
    const auto voice = sineSegments({{8.0, -12.0}}, 2000.0);
    const auto found = overlaps({kick, bass, voice});
    REQUIRE_FALSE(found.empty());
    CHECK(found.front().first == 0);
    CHECK(found.front().second == 1);
    CHECK(found.front().band == 1); // 63 Hz
    CHECK(found.front().share > 0.9);
    REQUIRE_FALSE(found.front().spans.empty());
    CHECK(found.front().spans.front().toSeconds - found.front().spans.front().fromSeconds > 7.0);
    for (const auto& overlap : found)
        CHECK(overlap.second != 2);

    // Ten decibels apart, they no longer mask each other.
    const auto quiet = sineSegments({{8.0, -24.0}}, 70.0);
    CHECK(overlaps({kick, quiet}).empty());
}

TEST_CASE("gained: a fader moves every level and nothing else, and ends a masking")
{
    const auto kick = sineSegments({{8.0, -12.0}}, 55.0);
    const auto bass = sineSegments({{8.0, -14.0}}, 70.0);
    const auto faded = gained(bass, -10.0);
    CHECK(faded.integratedLufs == doctest::Approx(bass.integratedLufs - 10.0).epsilon(0.001));
    CHECK(faded.truePeakDb == doctest::Approx(bass.truePeakDb - 10.0).epsilon(0.001));
    CHECK(faded.bandsDb[1] == doctest::Approx(bass.bandsDb[1] - 10.0).epsilon(0.001));
    CHECK(faded.crestDb == doctest::Approx(bass.crestDb).epsilon(0.001));
    CHECK(faded.correlation == doctest::Approx(bass.correlation).epsilon(0.001));
    CHECK(faded.activeShare == doctest::Approx(bass.activeShare).epsilon(0.001));

    // The same two strips: masking at their faders' unity, not 10 dB apart.
    CHECK_FALSE(overlaps({kick, bass}).empty());
    CHECK(overlaps({kick, faded}).empty());
}

TEST_CASE("combine: a track's two roads add their powers, and silence adds nothing")
{
    std::mt19937 first{11};
    std::mt19937 second{12};
    std::normal_distribution<float> gauss{0.0f, 0.05f};
    const auto a = stereo(6.0,
                          [&](std::size_t)
                          {
                              const auto value = gauss(first);
                              return std::pair{value, value};
                          });
    const auto b = stereo(6.0,
                          [&](std::size_t)
                          {
                              const auto value = gauss(second);
                              return std::pair{value, value};
                          });
    const auto both = combine(a, b);
    CHECK(both.integratedLufs - a.integratedLufs == doctest::Approx(3.01).epsilon(0.05));
    CHECK(both.bandsDb[6] - a.bandsDb[6] == doctest::Approx(3.01).epsilon(0.1));

    const auto silent = sineSegments({{6.0, -200.0}});
    const auto alone = combine(a, silent);
    CHECK(alone.integratedLufs == doctest::Approx(a.integratedLufs).epsilon(0.001));
    CHECK(alone.truePeakDb == doctest::Approx(a.truePeakDb));
}

// The « Après » of a mix late by its effects' latency: found to the sample.
TEST_CASE("lagOf finds how late one render is behind the other, to the sample, either way")
{
    std::mt19937 noise{2026};
    std::normal_distribution<float> draw{0.0f, 0.3f};
    std::vector<float> sound(48000);
    for (auto& sample : sound)
        sample = draw(noise);
    const auto shifted = [&sound](int lag)
    {
        std::vector<float> out(sound.size(), 0.0f);
        for (std::size_t index = 0; index < sound.size(); ++index)
        {
            const auto from = static_cast<std::ptrdiff_t>(index) - lag;
            if (from >= 0 && from < static_cast<std::ptrdiff_t>(sound.size()))
                out[index] = sound[static_cast<std::size_t>(from)];
        }
        return out;
    };
    for (const int lag : {0, 37, 64, -120, 1001})
    {
        const auto later = shifted(lag);
        CHECK(daw::domain::mix::lagOf(sound.data(), later.data(), sound.size(), 4096) == lag);
    }
    // Silence says nothing of a lag: none, not the first one tried.
    const std::vector<float> silence(sound.size(), 0.0f);
    CHECK(daw::domain::mix::lagOf(silence.data(), silence.data(), silence.size(), 4096) == 0);
}
