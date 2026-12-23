// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/ui/model/KeyAnswer.h"

#include <doctest/doctest.h>

using daw::ui::keyAnswer;

TEST_CASE("A key Anthropic refuses is not kept, and Proof says so")
{
    for (const auto status : {401, 403})
    {
        CAPTURE(status);
        const auto answer = keyAnswer(status);
        CHECK_FALSE(answer.kept);
        CHECK(answer.said.find("pas rangée") != std::string::npos);
    }
}

TEST_CASE("A key Anthropic accepts, or cannot judge now, is kept")
{
    // A ceiling (400), too many requests, Anthropic down, no network: never a good key refused.
    for (const auto status : {200, 0, 400, 429, 500, 529})
    {
        CAPTURE(status);
        const auto answer = keyAnswer(status);
        CHECK(answer.kept);
        CHECK(answer.said.starts_with("Clé rangée."));
    }
}
