// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/domain/mix/Echo.h"

#include <algorithm>
#include <cmath>
#include <vector>

#include <doctest/doctest.h>

using namespace daw::domain::mix;

TEST_CASE("the echo gives a click back after its time, each repeat lower by its feedback, and nothing dry")
{
    constexpr double rate = 48000.0;
    Echo echo;
    echo.prepare(rate);
    echo.set(250.0, -6.0);
    std::vector<float> left(static_cast<std::size_t>(rate), 0.0f);
    left[0] = 1.0f;
    auto right = left;
    // In blocks of an odd size, as a card gives them.
    for (std::size_t at = 0; at < left.size(); at += 479)
        echo.process(left.data() + at, right.data() + at, std::min<std::size_t>(479, left.size() - at));

    const auto step = static_cast<std::size_t>(0.25 * rate);
    CHECK(left[0] == 0.0f); // nothing dry
    CHECK(left[step] == doctest::Approx(1.0f));
    CHECK(left[2 * step] == doctest::Approx(std::pow(10.0, -6.0 / 20.0)));
    CHECK(left[3 * step] == doctest::Approx(std::pow(10.0, -12.0 / 20.0)));
    CHECK(right[step] == left[step]);
    for (std::size_t index = 1; index < step; ++index)
        REQUIRE(left[index] == 0.0f);

    // At -30 dB and under: one repeat. A longer time asked while it runs allocates nothing: the
    // longest is there since prepare().
    Echo once;
    once.prepare(rate);
    once.set(100.0, -30.0);
    std::vector<float> click(static_cast<std::size_t>(rate), 0.0f);
    click[0] = 1.0f;
    auto other = click;
    once.process(click.data(), other.data(), 4800);
    once.set(2000.0, -30.0);
    once.process(click.data() + 4800, other.data() + 4800, click.size() - 4800);
    CHECK(click[static_cast<std::size_t>(0.2 * rate)] == 0.0f);
}
