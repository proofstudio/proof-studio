// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "TestSupport.h"
#include "daw/domain/commands/PatternCommands.h"
#include "daw/domain/project/PatternNames.h"

#include <memory>
#include <string>
#include <vector>

#include <doctest/doctest.h>

using namespace daw::domain;

TEST_CASE("A free pattern name is Pattern and the smallest number no name holds")
{
    CHECK(freePatternName({}) == "Pattern 1");
    CHECK(freePatternName({"Pattern 1", "Pattern 2"}) == "Pattern 3");
    CHECK(freePatternName({"Pattern 1", "Pattern 3"}) == "Pattern 2");
    CHECK(freePatternName({"Couplet", "Pattern 2"}) == "Pattern 1");
    // The names of before hold their number; a longer number holds its own.
    CHECK(freePatternName({"Pattern 1 · Synth", "Pattern 2 · Synth (copie)"}) == "Pattern 3");
    CHECK(freePatternName({"Pattern 10", "Pattern 1x"}) == "Pattern 1");
}

TEST_CASE("The names shown: a pattern without a name is shown by its rank")
{
    daw::testing::Harness harness;
    REQUIRE(
        harness.bus.execute(std::make_unique<CreatePattern>(PatternId::generate(), "Couplet", 16.0)).ok());
    REQUIRE(harness.bus.execute(std::make_unique<CreatePattern>(PatternId::generate(), std::string{}, 16.0))
                .ok());

    CHECK(shownNames(harness.state) == std::vector<std::string>{"Couplet", "Pattern 2"});
    // The unnamed one holds the 2 its rank shows.
    CHECK(freePatternName(shownNames(harness.state)) == "Pattern 1");
    REQUIRE(
        harness.bus.execute(std::make_unique<CreatePattern>(PatternId::generate(), "Pattern 1", 16.0)).ok());
    CHECK(freePatternName(shownNames(harness.state)) == "Pattern 3");
}
