// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/domain/project/PatternNames.h"

#include "daw/domain/Tr.h"

#include <algorithm>

namespace daw::domain
{

std::string shownName(const ProjectState& state, const Pattern& pattern)
{
    if (!pattern.name.empty())
        return pattern.name;

    const auto index = state.patternIndex(pattern.id);
    return tr("Pattern {1}", index.ok() ? index.value() + 1 : 1);
}

std::vector<std::string> shownNames(const ProjectState& state)
{
    std::vector<std::string> names;
    for (const auto& pattern : state.patterns())
        names.push_back(shownName(state, pattern));
    return names;
}

std::string freePatternName(const std::vector<std::string>& taken)
{
    const auto held = [&taken](const std::string& name)
    {
        return std::any_of(taken.begin(),
                           taken.end(),
                           [&name](const std::string& other)
                           { return other == name || other.starts_with(name + " "); });
    };
    for (std::size_t number = 1;; ++number)
        if (std::string name = tr("Pattern {1}", number); !held(name))
            return name;
}

} // namespace daw::domain
