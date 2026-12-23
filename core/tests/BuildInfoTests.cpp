// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/domain/BuildInfo.h"

#include <doctest/doctest.h>

TEST_CASE("The domain reports the version CMake gave it")
{
    CHECK_FALSE(daw::domain::versionString().empty());
}
