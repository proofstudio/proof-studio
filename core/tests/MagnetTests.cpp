// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/ui/model/Magnet.h"

#include <ostream>

#include <doctest/doctest.h>

using namespace daw::ui;

TEST_CASE("magnet: what was kept is found again, and what was not falls to the default")
{
    for (const auto& choice : magnet::choices)
        CHECK(magnet::choiceOf(choice.key, magnet::rollDefault).key == choice.key);
    CHECK(magnet::choiceOf("", magnet::rollDefault).beats == doctest::Approx(0.25));
    CHECK(magnet::choiceOf("1/128", magnet::canvasDefault).beats == doctest::Approx(magnet::bar));
}

TEST_CASE("magnet: the resolutions are in notes, a sixteenth a quarter of a beat")
{
    CHECK(magnet::choiceOf("1/4", magnet::rollDefault).beats == doctest::Approx(1.0));
    CHECK(magnet::choiceOf("1/32", magnet::rollDefault).beats == doctest::Approx(0.125));
    CHECK(magnet::choiceOf("1/64", magnet::rollDefault).beats == doctest::Approx(0.0625));
    CHECK(magnet::choiceOf("1/16 T", magnet::rollDefault).beats == doctest::Approx(1.0 / 6.0));
}

TEST_CASE("magnet: the roll has no bar among its choices")
{
    for (auto index = magnet::firstOfRoll; index < magnet::choices.size(); ++index)
        CHECK(magnet::choices[index].beats != doctest::Approx(magnet::bar));
}

TEST_CASE("magnet: a position lands on a line, on a triplet too, or stays without a magnet")
{
    CHECK(magnet::floorTo(0.3, 0.25) == doctest::Approx(0.25));
    CHECK(magnet::nearestTo(0.4, 0.25) == doctest::Approx(0.5));
    CHECK(magnet::floorTo(0.5, 1.0 / 3.0) == doctest::Approx(1.0 / 3.0));
    CHECK(magnet::nearestTo(0.6, 1.0 / 3.0) == doctest::Approx(2.0 / 3.0));
    CHECK(magnet::floorTo(0.317, magnet::none) == doctest::Approx(0.317));
    CHECK(magnet::nearestTo(0.317, magnet::none) == doctest::Approx(0.317));
}

TEST_CASE("magnet: half a step is the same place, and next to nothing without a magnet")
{
    CHECK(magnet::sameWithin(0.25) == doctest::Approx(0.125));
    CHECK(magnet::sameWithin(magnet::none) < 1e-6);
}

TEST_CASE("magnet: a line drawn on the pixel under the hand is the hand's, half a pixel below it too")
{
    // 40 pixels a beat: beat 4 drawn at the pixel whose left half beatAtX reads as 3.9875.
    const auto perPixel = 1.0 / 40.0;
    CHECK(magnet::floorAtPixel(3.9999, 1.0, perPixel) == doctest::Approx(4.0));
    CHECK(magnet::floorAtPixel(4.0 - perPixel / 2.0, 1.0, perPixel) == doctest::Approx(4.0));
    CHECK(magnet::floorAtPixel(4.0 - perPixel, 1.0, perPixel) == doctest::Approx(3.0));
    CHECK(magnet::floorAtPixel(4.3, 1.0, perPixel) == doctest::Approx(4.0));
    CHECK(magnet::floorAtPixel(4.3, magnet::none, perPixel) == doctest::Approx(4.3)); // free, where it is
}
