// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/domain/Numbers.h"

#include <doctest/doctest.h>

using daw::domain::panWord;
using daw::domain::written;

TEST_CASE("A number is written with a comma, never as minus zero")
{
    CHECK(written(-12.0) == "-12,0");
    CHECK(written(2.0, 0) == "2");
    CHECK(written(0.354, 2) == "0,35");
    CHECK(written(-0.04) == "0,0");
    CHECK(written(-0.4, 0) == "0");
    CHECK(written(-0.004, 2) == "0,00");
    CHECK(written(-0.05, 1) == "-0,1");
}

TEST_CASE("A pan is said as a mixing desk says it")
{
    CHECK(panWord(0.0) == "centre");
    CHECK(panWord(-0.004) == "centre");
    CHECK(panWord(-0.25) == "25 % G");
    CHECK(panWord(1.0) == "100 % D");
}
