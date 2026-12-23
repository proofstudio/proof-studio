// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "CommandFuzz.h"
#include "daw/domain/command/CommandBus.h"
#include "daw/domain/command/CommandRegistry.h"
#include "daw/domain/project/ProjectState.h"

#include <string>
#include <vector>

namespace daw::testing::fuzz
{

// One step of the game, drawn and applied: an undo, a redo, or a command of the registry against the
// state as it is. Whatever the bus answers, the step is over. Two processes given the same seed take the
// same steps: the one that is killed, and the one that says afterwards what it had done.
inline void advance(domain::CommandBus& bus,
                    const domain::ProjectState& state,
                    const domain::CommandRegistry& registry,
                    const std::vector<std::string>& types,
                    Rng& rng)
{
    const auto dice = rng() % 10;
    if (dice == 0)
    {
        if (bus.canUndo())
            static_cast<void>(bus.undo());
        return;
    }
    if (dice == 1)
    {
        if (bus.canRedo())
            static_cast<void>(bus.redo());
        return;
    }
    const auto& type = types[static_cast<std::size_t>(rng() % types.size())];
    const auto payload = payloadFor(type, state, rng);
    if (!payload.has_value())
        return;
    auto command = registry.create(type, *payload);
    if (!command.ok())
        return;
    static_cast<void>(bus.execute(std::move(command).value()));
}

} // namespace daw::testing::fuzz
