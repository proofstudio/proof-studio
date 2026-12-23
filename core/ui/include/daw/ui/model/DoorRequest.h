// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "daw/domain/Result.h"
#include "daw/domain/command/Command.h"
#include "daw/domain/command/CommandQueue.h"
#include "daw/domain/project/ProjectState.h"

#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace daw::ui::door
{

// The MCP door's own tools (copilot/DoorTools.h) turned into the commands the gestures that
// already do the same write: the sample page, the starting drums' grammar, Ctrl+H. Nothing here reaches the
// bus: CopilotRequest::expand applies what it returns to its copy, as every step of a request.
//
// The tools that import or measure a sound (sampler.add, sampler.replace, sample.tune) need the library,
// which lives with JUCE: DoorSamples.h gives them to expand as `Sounds`.

// The commands of one tool, and what Proof says of it besides « Fait : … » (the note a sound was measured
// at).
struct Step
{
    std::vector<std::unique_ptr<domain::Command>> commands;
    std::string told;
};

using Sounds =
    std::function<domain::Result<Step>(const domain::ProjectState&, const domain::CommandQueue::Step&)>;

// sampler.add, sampler.replace, sample.tune.
[[nodiscard]] bool needsSounds(std::string_view type);

// sample.set, drums.write, drums.style, notes.humanize.
[[nodiscard]] domain::Result<Step> commandsOf(const domain::ProjectState& state,
                                              const domain::CommandQueue::Step& step);

} // namespace daw::ui::door
