// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "daw/domain/command/CommandQueue.h"
#include "daw/domain/project/ProjectState.h"

#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace daw::domain::copilot
{

// What a copilot group applied, written by the DAW.
// The sentence the person reads under the copilot's own: the model's
// text is what it says, this is what was done, read from the steps the group
// carried and the project after them. One phrase per step, in order;
// `labelOf` names a command type this function has no phrase for (the
// history's label).
[[nodiscard]] std::vector<std::string>
describeApplied(const ProjectState& state,
                const std::vector<CommandQueue::Step>& steps,
                const std::function<std::string(std::string_view)>& labelOf);

} // namespace daw::domain::copilot
