// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include <string_view>

namespace daw::domain
{

// Version of the core module, set by CMake from project(VERSION).
[[nodiscard]] std::string_view versionString() noexcept;

} // namespace daw::domain
