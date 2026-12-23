// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/ui/model/StepBrush.h"

#include <doctest/doctest.h>

using daw::ui::stepBrush::crossed;

TEST_CASE("a stroke of the step brush crosses every sixteenth between two readings of the hand")
{
    CHECK(crossed(0.1, 0.1, 0.25, 4.0) == std::vector<int>{0});
    CHECK(crossed(0.1, 1.1, 0.25, 4.0) == std::vector<int>{0, 1, 2, 3, 4});
    CHECK(crossed(1.1, 0.6, 0.25, 4.0) == std::vector<int>{4, 3, 2});
}

TEST_CASE("the block brush lays a pattern end to end up to the block under the hand")
{
    using daw::ui::stepBrush::blockStarts;
    CHECK(blockStarts(16.0, 16.0, 20.0) == std::vector<double>{16.0});
    CHECK(blockStarts(16.0, 16.0, 32.0) == std::vector<double>{16.0, 32.0});
    CHECK(blockStarts(16.0, 16.0, 70.0) == std::vector<double>{16.0, 32.0, 48.0, 64.0});
    CHECK(blockStarts(16.0, 16.0, 4.0) == std::vector<double>{16.0});
}

TEST_CASE("the step brush writes nothing outside the pattern")
{
    CHECK(crossed(3.6, 5.0, 0.25, 4.0) == std::vector<int>{14, 15});
    CHECK(crossed(-0.6, 0.3, 0.25, 4.0) == std::vector<int>{0, 1});
    CHECK(crossed(4.2, 4.9, 0.25, 4.0).empty());
}
