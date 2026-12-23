// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/domain/mix/Reverb.h"

#include <algorithm>
#include <cmath>
#include <random>
#include <vector>

#include <doctest/doctest.h>

using namespace daw::domain::mix;

namespace
{

constexpr double rate = 48000.0;

// The level of 50 ms from `seconds`, dB.
double levelDb(const std::vector<float>& samples, double seconds)
{
    const auto from = static_cast<std::size_t>(seconds * rate);
    const auto count = static_cast<std::size_t>(0.05 * rate);
    double sum = 0.0;
    for (std::size_t index = from; index < from + count && index < samples.size(); ++index)
        sum += static_cast<double>(samples[index]) * samples[index];
    return 10.0 * std::log10(sum / static_cast<double>(count) + 1e-30);
}

struct Tail
{
    std::vector<float> left;
    std::vector<float> right;
};

// A click into the reverb, `seconds` of what comes out.
Tail click(double decay, double damping, double seconds)
{
    Reverb reverb;
    reverb.prepare(rate);
    reverb.set(decay, damping, 12.0);
    Tail tail;
    tail.left.assign(static_cast<std::size_t>(seconds * rate), 0.0f);
    tail.right = tail.left;
    tail.left[0] = 1.0f;
    tail.right[0] = 1.0f;
    // In blocks of an odd size, as a card gives them.
    for (std::size_t at = 0; at < tail.left.size(); at += 479)
        reverb.process(
            tail.left.data() + at, tail.right.data() + at, std::min<std::size_t>(479, tail.left.size() - at));
    return tail;
}

} // namespace

TEST_CASE("the reverb's tail falls 60 dB in about the time asked, and a longer one lasts longer")
{
    for (const double decay : {0.8, 1.5, 3.0})
    {
        const auto tail = click(decay, 0.0, decay + 0.6);
        // From 0.1 s to 0.1 s + half the decay: 30 dB, within 6.
        const auto fall = levelDb(tail.left, 0.1) - levelDb(tail.left, 0.1 + decay / 2.0);
        CAPTURE(decay);
        MESSAGE("fell " << fall << " dB over " << decay / 2.0 << " s");
        CHECK(fall == doctest::Approx(30.0).epsilon(0.2));
    }
}

TEST_CASE("the reverb gives the wet sound alone, late by its pre-delay, different on each side")
{
    const auto tail = click(1.5, 0.3, 2.0);
    // Nothing of the click itself, and nothing before the pre-delay and the shortest line (41 ms).
    for (std::size_t index = 0; index < static_cast<std::size_t>(0.04 * rate); ++index)
        REQUIRE(tail.left[index] == 0.0f);
    double both = 0.0;
    double lefts = 0.0;
    double rights = 0.0;
    for (std::size_t index = 0; index < tail.left.size(); ++index)
    {
        both += static_cast<double>(tail.left[index]) * tail.right[index];
        lefts += static_cast<double>(tail.left[index]) * tail.left[index];
        rights += static_cast<double>(tail.right[index]) * tail.right[index];
    }
    REQUIRE(lefts > 0.0);
    REQUIRE(rights > 0.0);
    const auto correlation = both / std::sqrt(lefts * rights);
    MESSAGE("left against right: " << correlation);
    CHECK(std::abs(correlation) < 0.5);
}

TEST_CASE("the reverb stays bounded under loud noise, darker when damped, and dies after it")
{
    std::mt19937 random{19};
    std::uniform_real_distribution<float> noise{-1.0f, 1.0f};
    const auto run = [&](double damping)
    {
        Reverb reverb;
        reverb.prepare(rate);
        reverb.set(1.5, damping, 12.0);
        std::vector<float> left(static_cast<std::size_t>(5.0 * rate), 0.0f);
        for (std::size_t index = 0; index < static_cast<std::size_t>(rate); ++index)
            left[index] = noise(random);
        auto right = left;
        reverb.process(left.data(), right.data(), left.size());
        return left;
    };
    const auto bright = run(0.0);
    float peak = 0.0f;
    for (const auto sample : bright)
        peak = std::max(peak, std::abs(sample));
    CHECK(peak < 2.0f);
    CHECK(levelDb(bright, 4.9) < -100.0);

    // Damped: fewer sign changes in the tail, which is what « darker » is.
    const auto crossings = [](const std::vector<float>& samples)
    {
        int count = 0;
        for (std::size_t index = static_cast<std::size_t>(1.2 * rate);
             index < static_cast<std::size_t>(1.7 * rate);
             ++index)
            count += (samples[index] > 0.0f) != (samples[index - 1] > 0.0f) ? 1 : 0;
        return count;
    };
    CHECK(crossings(run(1.0)) < crossings(bright) * 0.7);
}
