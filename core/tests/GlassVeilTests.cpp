// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/ui/model/GlassPace.h"
#include "daw/ui/model/GlassVeil.h"

#include <doctest/doctest.h>

namespace veil = daw::ui::glassveil;

TEST_CASE("The glass veil stays light over a ground that lets the text be read")
{
    // Dark ink on a white veil, over a light grey: the lightest veil already holds.
    CHECK(veil::alphaFor(0xffffffffU, {0xff0e1018U}, {0xffe2e5eeU, 0xfff5f6f9U}, 0.45, 0.75, 4.5) ==
          doctest::Approx(0.45));
}

TEST_CASE("The glass veil rises over a dark ground until the text keeps its ratio, and no further")
{
    const std::vector<std::uint32_t> inks{0xff0e1018U, 0xff4a4e5aU};
    const std::vector<std::uint32_t> ground{0xffe2e5eeU, 0xff606060U};
    const auto alpha = veil::alphaFor(0xffffffffU, inks, ground, 0.45, 0.75, 4.5);
    CHECK(alpha > 0.45);
    CHECK(alpha < 0.75);
    for (const auto ink : inks)
        for (const auto under : ground)
            CHECK(veil::contrast(ink, veil::over(0xffffffffU, alpha, under)) >= 4.5);
    // One step lighter, some text would not hold.
    bool fails = false;
    for (const auto ink : inks)
        for (const auto under : ground)
            fails = fails || veil::contrast(ink, veil::over(0xffffffffU, alpha - 0.05, under)) < 4.5;
    CHECK(fails);
}

TEST_CASE("The glass veil stops at its fullest when nothing lighter holds")
{
    CHECK(veil::alphaFor(0xffffffffU, {0xff6b707dU}, {0xff000000U}, 0.45, 0.75, 4.5) ==
          doctest::Approx(0.75));
}

TEST_CASE("The glass is too slow after three slow freezes in a row, never after one alone")
{
    daw::ui::glasspace::Judge judge{50.0, 3};
    CHECK_FALSE(judge.tooSlow(300.0)); // a launch, a disk
    CHECK_FALSE(judge.tooSlow(60.0));
    CHECK_FALSE(judge.tooSlow(9.0)); // a quick one starts the count again
    CHECK_FALSE(judge.tooSlow(60.0));
    CHECK_FALSE(judge.tooSlow(60.0));
    CHECK(judge.tooSlow(60.0));
    CHECK_FALSE(judge.tooSlow(60.0)); // said once
}
