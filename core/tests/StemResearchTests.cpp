// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/domain/stems/Research.h"

#include <doctest/doctest.h>

using namespace daw::domain::stems;

TEST_CASE("stems.the best separation asks once, then runs HTDemucs on a yes and Spleeter on a no")
{
    Asked asked{};
    asked.best = true;
    CHECK(wayOf(asked) == Way::ask);
    asked.research = true;
    CHECK(wayOf(asked) == Way::best);
    asked.research = false;
    CHECK(wayOf(asked) == Way::fast);
}

TEST_CASE("stems.the fast separation and a light machine never ask and never run HTDemucs")
{
    Asked fast{};
    CHECK(wayOf(fast) == Way::fast);
    Asked light{};
    light.best = true;
    light.light = true;
    CHECK(wayOf(light) == Way::fast);
    light.research = true;
    CHECK(wayOf(light) == Way::fast);
}

TEST_CASE("stems.drums in notes ask once, then are refused on a no, even on a light machine")
{
    Asked drums{};
    drums.transcription = true;
    drums.drums = true;
    drums.light = true;
    CHECK(wayOf(drums) == Way::ask);
    drums.research = false;
    CHECK(wayOf(drums) == Way::refuse);
    drums.research = true;
    CHECK(wayOf(drums) == Way::fast);
    drums.light = false;
    CHECK(wayOf(drums) == Way::best);
}

TEST_CASE("stems.a melody in notes separates by Spleeter on a no, and a stem is never separated again")
{
    Asked melody{};
    melody.transcription = true;
    CHECK(wayOf(melody) == Way::ask);
    melody.research = false;
    CHECK(wayOf(melody) == Way::fast);
    Asked stem{};
    stem.transcription = true;
    stem.stem = true;
    CHECK(wayOf(stem) == Way::fast);
}
