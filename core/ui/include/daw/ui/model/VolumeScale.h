// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "daw/domain/project/ProjectState.h"

#include <algorithm>
#include <cmath>

namespace daw::ui::volumeScale
{

// A fader's travel: -12 dB at half way, as the mixer's slider skews it.
inline double skew()
{
    const auto range = domain::ProjectState::maxVolumeDb - domain::ProjectState::minVolumeDb;
    return std::log(0.5) / std::log((-12.0 - domain::ProjectState::minVolumeDb) / range);
}

inline double proportion(double db)
{
    const auto range = domain::ProjectState::maxVolumeDb - domain::ProjectState::minVolumeDb;
    return std::pow(std::clamp((db - domain::ProjectState::minVolumeDb) / range, 0.0, 1.0), skew());
}

inline double dbAt(double proportion)
{
    const auto range = domain::ProjectState::maxVolumeDb - domain::ProjectState::minVolumeDb;
    return domain::ProjectState::minVolumeDb +
           range * std::pow(std::clamp(proportion, 0.0, 1.0), 1.0 / skew());
}

} // namespace daw::ui::volumeScale
