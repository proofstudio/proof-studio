// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/domain/mix/Limiter.h"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <vector>

#include <doctest/doctest.h>

using namespace daw::domain::mix;

namespace
{

constexpr double rate = 48000.0;

// A quiet tone with a loud hit every quarter of a second, two seconds, on both sides.
std::vector<float> hits()
{
    std::vector<float> samples(static_cast<std::size_t>(2.0 * rate));
    for (std::size_t index = 0; index < samples.size(); ++index)
    {
        const auto time = static_cast<double>(index) / rate;
        const auto loud = std::fmod(time, 0.25) < 0.02;
        samples[index] =
            static_cast<float>((loud ? 0.9 : 0.1) * std::sin(2.0 * std::numbers::pi * 220.0 * time));
    }
    return samples;
}

float peakOf(const std::vector<float>& samples, std::size_t from = 0)
{
    float peak = 0.0f;
    for (std::size_t index = from; index < samples.size(); ++index)
        peak = std::max(peak, std::abs(samples[index]));
    return peak;
}

} // namespace

TEST_CASE("the limiter never lets a sample pass its ceiling, however hard it is pushed")
{
    for (const double gainDb : {0.0, 6.0, 12.0, 24.0})
    {
        Limiter limiter;
        limiter.prepare(rate);
        limiter.set(gainDb, -1.0, 80.0);
        auto left = hits();
        auto right = left;
        // In blocks of an odd size, as a card gives them.
        for (std::size_t at = 0; at < left.size(); at += 479)
            limiter.process(
                left.data() + at, right.data() + at, std::min<std::size_t>(479, left.size() - at));
        const auto ceiling = static_cast<float>(std::pow(10.0, -1.0 / 20.0));
        CAPTURE(gainDb);
        CHECK(peakOf(left) <= ceiling * 1.0001f);
        CHECK(peakOf(right) <= ceiling * 1.0001f);
        // Pushed 12 dB, the hits (0.9 x 4) are held 12 dB down: that much reduction, no more than a dB off.
        if (gainDb == 12.0)
            CHECK(limiter.deepestReductionDb() ==
                  doctest::Approx(20.0 * std::log10(0.9 * 3.981 / 0.891)).epsilon(0.1));
    }
}

TEST_CASE("under its ceiling the limiter is a delay of its look-ahead and nothing else")
{
    Limiter limiter;
    limiter.prepare(rate);
    limiter.set(0.0, -1.0, 80.0);
    REQUIRE(limiter.latency() == 240); // 5 ms at 48 kHz
    std::vector<float> source(4800);
    for (std::size_t index = 0; index < source.size(); ++index)
        source[index] = static_cast<float>(
            0.5 * std::sin(2.0 * std::numbers::pi * 440.0 * static_cast<double>(index) / rate));
    auto left = source;
    auto right = source;
    limiter.process(left.data(), right.data(), left.size());
    for (std::size_t index = limiter.latency(); index < source.size(); ++index)
        REQUIRE(left[index] == source[index - limiter.latency()]);
    CHECK(limiter.deepestReductionDb() == 0.0);
}

TEST_CASE("after a hit the limiter comes back within its release, and the quiet part keeps its level")
{
    Limiter limiter;
    limiter.prepare(rate);
    limiter.set(12.0, -1.0, 60.0);
    auto left = hits();
    auto right = left;
    limiter.process(left.data(), right.data(), left.size());
    // 150 to 240 ms after each hit began (the hit lasts 20 ms, the release 60): the quiet tone at
    // 0.1 x 3.98, untouched.
    float quiet = 0.0f;
    for (int hit = 1; hit < 7; ++hit)
    {
        const auto from = static_cast<std::size_t>((0.25 * hit + 0.15) * rate);
        for (std::size_t index = from; index < from + static_cast<std::size_t>(0.09 * rate); ++index)
            quiet = std::max(quiet, std::abs(left[index]));
    }
    CHECK(quiet == doctest::Approx(0.398).epsilon(0.02));
}
