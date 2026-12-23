// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/domain/BuildInfo.h"

namespace daw::domain
{

std::string_view versionString() noexcept
{
    return DAW_VERSION_STRING;
}

} // namespace daw::domain
