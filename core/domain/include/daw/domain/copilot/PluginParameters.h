// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "daw/domain/Ids.h"
#include "daw/domain/Value.h"
#include "daw/domain/command/CommandQueue.h"
#include "daw/domain/project/ProjectState.h"

#include <cstddef>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace daw::domain::copilot
{

// The parameters of a plugin of the person, as the copilot must name them.
//
// The domain accepts any parameter identifier on a hosted plugin: it cannot
// know what an opaque plugin declares. The copilot wrote
// paramId "Mix" on a Valhalla VintageVerb, whose parameters have numeric
// identifiers; the project kept it, the projection found no such parameter
// and played nothing, and the copilot said it had set the mix. What the
// copilot asks for is therefore checked here against what the plugin declares,
// read by the application, before anything is applied; and what is applied is
// checked against what the plugin plays.

struct DeclaredParameter
{
    std::string id;   // what plugin.set_parameter takes
    std::string name; // what the plugin shows
};

// What a plugin of this machine declares, empty when nothing is known (an
// internal effect, a plugin not installed, one that would not load).
using DeclaredParametersOf = std::function<std::optional<std::vector<DeclaredParameter>>(const PluginRef&)>;

struct ParameterRefusal
{
    std::size_t index{0}; // the step refused
    std::string message;  // in French, for the copilot to correct its call
};

// The first plugin.set_parameter that names a parameter its plugin does not
// declare. The plugin is the one in the project, or the one a plugin.insert
// earlier in the same steps creates. A plugin whose parameters are not known
// is not refused here: nothing would be proven either way, and what it plays
// is checked once applied (unplayedParameters).
[[nodiscard]] std::optional<ParameterRefusal>
checkPluginParameters(const ProjectState& state,
                      const std::vector<CommandQueue::Step>& steps,
                      const DeclaredParametersOf& declared);

// What plugin.parameters answers: the identifier and the name of each.
[[nodiscard]] Value describeParameters(const PluginRef& ref,
                                       const std::vector<DeclaredParameter>& parameters);

// A parameter written by the steps that the plugin does not play, as the
// application read it after the group was applied.
struct UnplayedParameter
{
    PluginId pluginId{};
    std::string pluginName;
    std::string paramId;
    double wanted{0.0};
    std::optional<double> played; // empty: the plugin has no such parameter
};

// What a hosted plugin plays now for one parameter, normalised: empty when the
// application does not follow the plugin (it is not checked then).
struct PlayedReading
{
    bool followed{false};
    std::optional<double> value;
};
using PlayedParameter = std::function<PlayedReading(PluginId, const std::string&)>;

// After the group is applied: each plugin.set_parameter on a hosted plugin
// whose plugin does not play the value written. The last write to a parameter
// is the one compared.
[[nodiscard]] std::vector<UnplayedParameter> unplayedParameters(const ProjectState& state,
                                                                const std::vector<CommandQueue::Step>& steps,
                                                                const PlayedParameter& played);

// The sentence the person reads after the copilot's own, when the plugin does
// not play what was asked: the copilot's word is never the last one on a fact
// the project contradicts.
[[nodiscard]] std::string describeUnplayed(const std::vector<UnplayedParameter>& unplayed);

} // namespace daw::domain::copilot
