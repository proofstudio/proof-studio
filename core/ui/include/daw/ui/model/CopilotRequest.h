// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "daw/domain/Result.h"
#include "daw/domain/command/CommandQueue.h"
#include "daw/domain/command/CommandRegistry.h"
#include "daw/domain/copilot/NotesWriting.h"
#include "daw/domain/generation/StyleModel.h"
#include "daw/domain/project/ProjectState.h"
#include "daw/ui/model/DoorRequest.h"

#include <cstddef>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace daw::ui::copilot
{

// A copilot request, tried on a copy of the project before anything is
// applied.
//
// Each step is created by the registry and applied to the copy, in order, so
// a step sees what the steps before it made: the track, the pattern and the
// row created two calls earlier exist when pattern.generate writes into them.
// The first step the copy refuses is named by its rank, and the model can be
// told which of its calls to correct, in the same request, before the project
// has moved at all.
//
// pattern.generate is turned here into the note.remove and note.add the
// generator's proposal would write on Tab (GhostProposal::accept). An
// audio.remove or a track.remove that leaves its track's line empty is
// followed by the lane.remove the screen would add (laneEditing).
// notes.write, the line the model composed itself, is checked whole and
// turned into commands the same way. What reaches the bus is only commands of
// the registry.
struct Refusal
{
    std::size_t index{0}; // the step, in the order the model sent them
    domain::ErrorCode code{domain::ErrorCode::invalidPayload};
    std::string message;
};

struct Expansion
{
    std::vector<domain::CommandQueue::Step> steps; // what the bus will run
    std::optional<Refusal> refusal;
    // What each notes.write wrote, by the rank of its step: said back to the model, which is told what
    // Proof wrote and not what it meant.
    std::vector<std::pair<std::size_t, domain::Value>> written;
    // What the MCP door's tools say besides « Fait : … »: the note a sound was measured at.
    std::vector<std::string> told;

    [[nodiscard]] bool ok() const noexcept { return !refusal.has_value(); }
};

// `unkept`: the channels whose card waits for « Garder », which pattern.generate does not hear.
// `sounds`: the MCP door's tools that import and measure a sound (DoorSamples.h); without it they are
// refused.
[[nodiscard]] Expansion expand(const domain::ProjectState& state,
                               const domain::CommandRegistry& registry,
                               const std::vector<domain::CommandQueue::Step>& steps,
                               const domain::generation::StyleModel& model,
                               const std::vector<domain::TrackId>& unkept = {},
                               const door::Sounds& sounds = {});

// The note.remove and note.add one pattern.generate stands for, in `state`.
[[nodiscard]] domain::Result<std::vector<std::unique_ptr<domain::Command>>>
generateCommands(const domain::ProjectState& state,
                 const domain::Value& payload,
                 const domain::generation::StyleModel& model,
                 const std::vector<domain::TrackId>& unkept = {});

// What one notes.write stands for: the line the model composed, already checked whole by
// the domain (copilot::readWrittenNotes), as a pattern.set_length when the pattern must grow, the
// note.remove of what the line held when it replaces, and its note.add, identifiers drawn here.
[[nodiscard]] std::vector<std::unique_ptr<domain::Command>>
writeCommands(const domain::ProjectState& state, const domain::copilot::WrittenNotes& written);

} // namespace daw::ui::copilot
