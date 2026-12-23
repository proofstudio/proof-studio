// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "TestSupport.h"
#include "daw/domain/commands/PatternCommands.h"
#include "daw/domain/serialization/Json.h"

#include <memory>
#include <string>

#include <doctest/doctest.h>

using namespace daw::domain;

// The pattern's length by hand and the block that repeats only when asked
// (schema 10).

TEST_CASE("A block laid now does not repeat its pattern, one replayed from an older payload does")
{
    daw::testing::Harness harness;
    const auto pattern = PatternId::generate();
    REQUIRE(harness.bus.execute(std::make_unique<CreatePattern>(pattern, "Couplet", 4.0)).ok());

    const auto block = PlacementId::generate();
    const PlacePattern now{block, pattern, 0.0};
    CHECK(json::write(now.payload()).find("\"repeats\":false") != std::string::npos);
    REQUIRE(harness.bus.execute(std::make_unique<PlacePattern>(block, pattern, 0.0)).ok());
    REQUIRE(harness.state.findPlacement(block) != nullptr);
    CHECK_FALSE(harness.state.findPlacement(block)->repeats);

    // Written before schema 10: no word of it, the block repeats, as it did.
    const auto other = PlacementId::generate();
    auto older2 = Value::object({{"placementId", Value{other.toString()}},
                                 {"patternId", Value{pattern.toString()}},
                                 {"startBeats", Value{8.0}}});
    auto oldCommand = PlacePattern::fromPayload(older2);
    REQUIRE(oldCommand.ok());
    REQUIRE(harness.bus.execute(std::move(oldCommand).value()).ok());
    CHECK(harness.state.findPlacement(other)->repeats);
}

TEST_CASE("placement.set_repeat: the explicit gesture, one Ctrl+Z to the byte")
{
    daw::testing::Harness harness;
    const auto pattern = PatternId::generate();
    const auto block = PlacementId::generate();
    REQUIRE(harness.bus.execute(std::make_unique<CreatePattern>(pattern, "Couplet", 4.0)).ok());
    REQUIRE(harness.bus.execute(std::make_unique<PlacePattern>(block, pattern, 0.0)).ok());
    const auto before = json::write(harness.state.toValue());

    REQUIRE(harness.bus.execute(std::make_unique<SetPlacementRepeat>(block, true)).ok());
    CHECK(harness.state.findPlacement(block)->repeats);
    REQUIRE(harness.bus.undo().ok());
    CHECK(json::write(harness.state.toValue()) == before);
}

TEST_CASE("pattern.set_length fixed: the length is the person's, undone to the byte, an older payload leaves "
          "the flag")
{
    daw::testing::Harness harness;
    const auto pattern = PatternId::generate();
    REQUIRE(harness.bus.execute(std::make_unique<CreatePattern>(pattern, "Couplet", 4.0)).ok());
    const auto before = json::write(harness.state.toValue());
    CHECK(before.find("lengthFixed") == std::string::npos);

    REQUIRE(harness.bus.execute(std::make_unique<SetPatternLength>(pattern, 8.0, true)).ok());
    CHECK(harness.state.findPattern(pattern)->lengthFixed);
    CHECK(harness.state.findPattern(pattern)->lengthBeats == doctest::Approx(8.0));

    // A length without the flag, as the copilot or an older payload says it.
    REQUIRE(harness.bus.execute(std::make_unique<SetPatternLength>(pattern, 6.0)).ok());
    CHECK(harness.state.findPattern(pattern)->lengthFixed);

    REQUIRE(harness.bus.undo().ok());
    REQUIRE(harness.bus.undo().ok());
    CHECK(json::write(harness.state.toValue()) == before);
}
