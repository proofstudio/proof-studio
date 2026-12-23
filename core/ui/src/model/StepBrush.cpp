// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/ui/model/StepBrush.h"

#include <cmath>

namespace daw::ui::stepBrush
{

std::vector<int> crossed(double fromBeats, double toBeats, double stepBeats, double lengthBeats)
{
    std::vector<int> steps;
    if (stepBeats <= 0.0 || lengthBeats <= 0.0)
        return steps;

    const auto last = static_cast<int>(std::ceil(lengthBeats / stepBeats - 1e-9)) - 1;
    const auto from = static_cast<int>(std::floor(fromBeats / stepBeats));
    const auto to = static_cast<int>(std::floor(toBeats / stepBeats));
    const auto direction = to >= from ? 1 : -1;
    for (auto step = from;; step += direction)
    {
        if (step >= 0 && step <= last)
            steps.push_back(step);
        if (step == to)
            break;
    }
    return steps;
}

std::vector<double> blockStarts(double firstBeats, double lengthBeats, double pointerBeats)
{
    std::vector<double> starts{firstBeats};
    if (lengthBeats <= 0.0)
        return starts;
    for (auto start = firstBeats + lengthBeats; start <= pointerBeats + 1e-9; start += lengthBeats)
        starts.push_back(start);
    return starts;
}

} // namespace daw::ui::stepBrush
