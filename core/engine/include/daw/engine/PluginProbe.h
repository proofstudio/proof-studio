// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "daw/domain/project/ProjectState.h"

#include <tracktion_engine/tracktion_engine.h>

#include <map>
#include <optional>
#include <string>
#include <vector>

namespace daw::engine
{

class PluginCatalogue;

// The parameters a plugin of this machine declares, by its reference alone.
// A plugin of the person is opaque to the domain, which
// therefore accepts any parameter identifier; whoever writes one on the
// person's behalf — the copilot — must be checked against this list, or a
// guessed name is kept in the project and played by nothing.
//
// The list is read from an instance created for the purpose and never
// inserted anywhere, once per plugin per session: a plugin's parameters do not
// change while it is installed. The identifiers are those the projection
// writes to (HostedParameters.h), so a name accepted here is a name played.
//
// Message thread only: creating an instance is.
class PluginProbe
{
public:
    struct Parameter
    {
        std::string id;
        std::string name;
    };

    PluginProbe(tracktion::Edit& edit, const PluginCatalogue& catalogue);

    // Empty for an internal effect (the domain checks its own), a plugin not
    // installed here, or one that would not load: nothing is known then, and
    // the caller must not pretend otherwise.
    [[nodiscard]] std::optional<std::vector<Parameter>> parametersOf(const domain::PluginRef& ref);

private:
    tracktion::Edit& edit_;
    const PluginCatalogue& catalogue_;
    std::map<std::string, std::vector<Parameter>> read_;
};

} // namespace daw::engine
