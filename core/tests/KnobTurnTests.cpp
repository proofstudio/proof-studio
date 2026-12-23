// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/ui/model/KnobTurn.h"

#include <doctest/doctest.h>

using daw::ui::knobTurn::turned;

TEST_CASE("a level turned by the hand follows it to the right and upward")
{
    // A bar of 34 px, the whole range over 104 px upward.
    CHECK(turned(0.5, 17.0, 0.0, 34.0, 104.0, false) == doctest::Approx(1.0));
    CHECK(turned(0.5, -17.0, 0.0, 34.0, 104.0, false) == doctest::Approx(0.0));
    CHECK(turned(0.5, 0.0, -52.0, 34.0, 104.0, false) == doctest::Approx(1.0));
    CHECK(turned(0.5, 0.0, 26.0, 34.0, 104.0, false) == doctest::Approx(0.25));
    // Ctrl: ten times finer.
    CHECK(turned(0.5, 0.0, -52.0, 34.0, 104.0, true) == doctest::Approx(0.55));
}

TEST_CASE("past an end, the hand turning back moves the level at once")
{
    // Up by three times the range, step by step: the top, and no further.
    auto level = 0.5;
    for (int step = 0; step < 30; ++step)
        level = turned(level, 0.0, -10.0, 34.0, 100.0, false);
    CHECK(level == doctest::Approx(1.0));
    // The first step back down is felt.
    CHECK(turned(level, 0.0, 10.0, 34.0, 100.0, false) == doctest::Approx(0.9));
}
