// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include <cstdint>
#include <vector>

namespace daw::app
{

// The processes the DAW starts, and theirs.
//
// A service is started through `uv run`, which starts Python, which on
// Windows is a venv launcher starting Python again: killing the process
// juce::ChildProcess knows (uv) left the two Pythons running. Found:
// copilots of earlier runs alive half an hour later, one of them answering
// the next copilot's socket.
//
// So the process a service was started as is found right after its start,
// and killed with every process under it. And the DAW is put, at start, in a
// Windows job that kills every process it started, and theirs, when the DAW's
// own process ends — a crash included.
namespace processes
{

using Id = std::uint32_t;

// Once, at start: every process started from now on dies with this one.
void dieWithThisProcess();

// Right before starting the process that takes over from this one (another
// project, a project refused): it is in this job too, and must outlive this
// process. From then on, what this process started no longer dies with it;
// the services are still stopped one by one at closing.
void letGoOfChildren();

// The memory of the machine not in use now, in megabytes: the model of the sounds kept
// loaded lets go of its own when it runs short. Zero when it cannot be read.
[[nodiscard]] std::uint64_t freeMegabytes();

// The processes this one started that are alive now.
[[nodiscard]] std::vector<Id> children();

// The one in `after` that was not in `before`: the process just started.
// Zero when there is none, or more than one.
[[nodiscard]] Id startedBetween(const std::vector<Id>& before, const std::vector<Id>& after);

// Kills `root` and every process under it, the deepest first.
void killTree(Id root);

} // namespace processes
} // namespace daw::app
