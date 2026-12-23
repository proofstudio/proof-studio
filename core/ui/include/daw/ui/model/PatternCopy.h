// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "daw/domain/Ids.h"
#include "daw/domain/command/Command.h"
#include "daw/domain/project/ProjectState.h"

#include <memory>
#include <string>
#include <vector>

namespace daw::ui::patternCopy
{

// A copy of a pattern, for a variation: the chorus with one
// more hi-hat, without writing the whole beat again. No new verb: a
// pattern.create, then for each row an pattern.add_track and its notes, every
// identifier made here, by the caller, as the bus asks.
struct Copy
{
    domain::PatternId patternId{};
    std::vector<std::unique_ptr<domain::Command>> commands;
};

// The commands that copy the pattern, named `name`. `ownLane` as
// pattern.create has it: a clone gets a line of its own, a block made unique
// stays on the line it was on. Empty when the pattern does not exist.
[[nodiscard]] Copy
duplicate(const domain::ProjectState& state, domain::PatternId source, const std::string& name, bool ownLane);

// A block that plays a copy of its pattern from now on, the other blocks of
// the pattern unchanged: the copy, laid where the block is, and the block
// removed. Empty when the block does not exist.
[[nodiscard]] Copy
makeUnique(const domain::ProjectState& state, domain::PlacementId placement, const std::string& name);

} // namespace daw::ui::patternCopy
