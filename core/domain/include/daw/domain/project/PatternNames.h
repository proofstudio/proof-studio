// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "daw/domain/project/ProjectState.h"

#include <string>
#include <vector>

namespace daw::domain
{

// The name a pattern is shown by: its own, else « Pattern <its rank> ».
[[nodiscard]] std::string shownName(const ProjectState& state, const Pattern& pattern);

// The names the project's patterns are shown by, in its order.
[[nodiscard]] std::vector<std::string> shownNames(const ProjectState& state);

// « Pattern N », N the smallest number no name of `taken` holds: every pattern
// Proof makes, new, cloned or written by a door, is named so, as in FL.
// A name holds N when it is « Pattern N »,
// or begins with it and a space: beside the « Pattern 2 · Synth » of a project
// of before, a new pattern is not a second « Pattern 2 ».
[[nodiscard]] std::string freePatternName(const std::vector<std::string>& taken);

} // namespace daw::domain
