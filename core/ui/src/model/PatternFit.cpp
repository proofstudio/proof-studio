// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/ui/model/PatternFit.h"

#include "daw/domain/commands/PatternCommands.h"

#include <algorithm>
#include <cmath>

namespace daw::ui::patternFit
{

double fittedLength(const domain::Pattern& pattern, double beatsPerBar)
{
    double end = 0.0;
    for (const auto& clip : pattern.clips)
        for (const auto& note : clip.notes)
            end = std::max(end, note.startBeats + note.lengthBeats);
    return end > 0.0 ? std::max(end, beatsPerBar) : pattern.lengthBeats;
}

void fitLengths(const domain::ProjectState& state, std::vector<std::unique_ptr<domain::Command>>& commands)
{
    auto after = state;
    for (const auto& command : commands)
        if (!command->apply(after))
            return;

    for (const auto& pattern : after.patterns())
    {
        const auto* before = state.findPattern(pattern.id);
        if (before != nullptr && before->clips == pattern.clips)
            continue;
        // A length set by hand is the person's: the notes no longer move it.
        if (pattern.lengthFixed)
            continue;
        const auto fitted = fittedLength(pattern, after.beatsPerBar());
        if (std::abs(fitted - pattern.lengthBeats) > 1e-9)
            commands.push_back(std::make_unique<domain::SetPatternLength>(pattern.id, fitted));
    }
}

} // namespace daw::ui::patternFit
