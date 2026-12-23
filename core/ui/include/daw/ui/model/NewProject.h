// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "daw/domain/command/Command.h"
#include "daw/domain/project/ProjectState.h"

#include <memory>
#include <string>
#include <vector>

namespace daw::ui::newProject
{

// The channel a new project starts with, as FL's empty
// template has its own: without a channel a pattern has no band, so the canvas
// has nothing to zoom into and nothing to unfold on a double-click. The
// piano of Proof (the built-in synth before, « Synth »), the one "+ instrument"
// offers first. No new verb: a track.add and a plugin.insert, their identifiers made here, by the caller,
// as the bus asks.
inline constexpr const char* starterName = "Piano";

// The piano of Proof as an instance to insert first on a channel, its identifier drawn here: what every
// place of the screen that makes a piano channel writes.
[[nodiscard]] domain::PluginInstance pianoInstance();

// A sample given to a channel: track.set_sample, after the plugin.remove of the instrument of Proof the
// channel played, since both cannot play (schema 17), and the track.rename of a channel still called
// after the sound it played. One group, one Ctrl+Z. Every place of the screen that replaces the
// sound of a channel already there writes this.
[[nodiscard]] std::vector<std::unique_ptr<domain::Command>> sampleOn(const domain::Track& channel,
                                                                     domain::SampleRef sample);

[[nodiscard]] std::vector<std::unique_ptr<domain::Command>> starter();

// The label of the group the starter is written in.
[[nodiscard]] std::string starterLabel();

// Whether nothing was done in a project but its start: no pattern, no block,
// no audio clip, at most one channel that plays nothing of its own. A launch
// opens a new project, as FL does, and reopens the last
// "Sans titre" in that state rather than making another, so that launching
// Proof Studio ten times does not leave ten empty projects.
[[nodiscard]] bool untouched(const domain::ProjectState& state);

} // namespace daw::ui::newProject
