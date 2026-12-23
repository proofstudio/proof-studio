// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/ui/model/PromptReader.h"

#include <algorithm>
#include <string>

#include <doctest/doctest.h>

using namespace daw;
using namespace daw::ui;
using domain::generation::Role;

TEST_CASE("prompt reading: the local words that ask to rework notes are used, not ignored")
{
    const auto reading = PromptReader::parse("plus sombre en croches", true);
    REQUIRE(reading.transform.has_value());
    CHECK(*reading.transform == domain::generation::Transform::darker);
    // "en" is a filler the words report; "plus" and "sombre" were used.
    const auto& ignored = reading.interpretation.ignored;
    CHECK(std::find(ignored.begin(), ignored.end(), "plus") == ignored.end());
    CHECK(std::find(ignored.begin(), ignored.end(), "sombre") == ignored.end());
    CHECK(reading.interpretation.constraints.resolution == domain::generation::Resolution::eighth);

    CHECK_FALSE(PromptReader::parse("Am basse", true).transform.has_value());
}

TEST_CASE("prompt reading: 'humanise' is the trial of Ctrl+H, not a rework, read first")
{
    const auto reading = PromptReader::parse("humanise plus sombre", true);
    CHECK(reading.humanize);
    CHECK_FALSE(reading.transform.has_value());
    const auto& ignored = reading.interpretation.ignored;
    CHECK(std::find(ignored.begin(), ignored.end(), "humanise") == ignored.end());

    CHECK_FALSE(PromptReader::parse("plus sombre", true).humanize);
    CHECK_FALSE(PromptReader::parse("humanise", false).humanize);
}

TEST_CASE("prompt reading: over an empty zone, a word to rework notes is said ignored, not lost")
{
    // Nothing to rework: "sombre" is no constraint of a new proposal. In earlier versions
    // it left the ignored words all the same, and vanished unsaid.
    const auto reading = PromptReader::parse("Am doubles dense grave basse sombre", false);
    CHECK_FALSE(reading.transform.has_value());
    const auto& ignored = reading.interpretation.ignored;
    CHECK(std::find(ignored.begin(), ignored.end(), "sombre") != ignored.end());
    CHECK(reading.interpretation.constraints.role == Role::bass);
}
