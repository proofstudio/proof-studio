// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "daw/domain/Result.h"
#include "daw/domain/Value.h"
#include "daw/domain/command/CommandQueue.h"
#include "daw/domain/project/ProjectState.h"
#include "daw/ui/model/DoorRequest.h"
#include "daw/ui/model/SampleHost.h"

#include <juce_core/juce_core.h>

#include <string>
#include <string_view>

namespace daw::ui::door
{

// What the MCP door needs of the browser's sounds. On the message thread.

// The path rule: a sound of a folder of the browser, or one of
// Proof's own sounds, its real path resolved first (« .. », links, junctions). Nothing else is read.
[[nodiscard]] domain::Result<juce::File> allowedSample(const SampleHost& samples, std::string_view path);

// samples.search: the browser's search (readQuery, searchSounds) over its folders and Proof's sounds:
// the path, the role, the root measured, the length, the tempo of a loop. At most `limit` (20 by default,
// 100 at most).
[[nodiscard]] domain::Value searchAnswer(const SampleHost& samples, const domain::Value& arguments);

// samples.folders: the folders of the browser, the sounds listed in each, Proof's sounds, and where the
// measure of the index stands (`measuring`, the kit's own words).
[[nodiscard]] domain::Value foldersAnswer(const SampleHost& samples, const std::string& measuring);

// sampler.add, sampler.replace, sample.tune: the sound imported as a glide under the rack imports it, into
// the project's store, and measured as « Remplacer ce son » and the copilot's « Accorder » measure it.
[[nodiscard]] domain::Result<Step> soundCommandsOf(const domain::ProjectState& state,
                                                   const domain::CommandQueue::Step& step,
                                                   SampleHost& samples);

} // namespace daw::ui::door
