// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/engine/PluginProbe.h"

#include "HostedParameters.h"
#include "daw/engine/PluginCatalogue.h"

namespace daw::engine
{

PluginProbe::PluginProbe(tracktion::Edit& edit, const PluginCatalogue& catalogue)
    : edit_{edit}
    , catalogue_{catalogue}
{
}

std::optional<std::vector<PluginProbe::Parameter>> PluginProbe::parametersOf(const domain::PluginRef& ref)
{
    if (ref.format == domain::PluginRef::internalFormat)
        return std::nullopt;

    const auto key = ref.format + ":" + ref.identifier;
    if (const auto known = read_.find(key); known != read_.end())
        return known->second;

    std::optional<std::vector<Parameter>> found;
    if (const auto description = catalogue_.find(ref); description.has_value())
    {
        // Created in the Edit's cache, never put in a list: nothing plays it,
        // and it goes when the last reference does, at the end of this block.
        auto plugin =
            edit_.getPluginCache().createNewPlugin(tracktion::ExternalPlugin::xmlTypeName, *description);
        if (plugin != nullptr)
        {
            std::vector<Parameter> parameters;
            for (const auto& [id, parameter] : hostedParameters(*plugin))
            {
                auto name = parameter->getParameterName().trim().toStdString();
                parameters.push_back(Parameter{id, name.empty() ? id : std::move(name)});
            }
            // A plugin that loaded nothing tells nothing: an empty list would
            // refuse every parameter of a plugin that merely failed to load.
            if (!parameters.empty())
                found = std::move(parameters);
        }
    }

    // Only what was read is kept: a plugin installed or repaired during the
    // session is asked again.
    if (found.has_value())
        read_[key] = *found;
    return found;
}

} // namespace daw::engine
