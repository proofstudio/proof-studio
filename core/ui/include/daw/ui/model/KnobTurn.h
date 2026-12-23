// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include <algorithm>

namespace daw::ui::knobTurn
{

// A level turned by the hand, on the rack and in the flux:
// to the right and upward both turn it up, so a bar drawn across follows the
// hand along it, and a knob follows it upward as in FL. `across` is the drag
// to the right that goes from one end to the other (a bar's width), `upward`
// the drag upward that does; Ctrl turns it ten times finer, as in FL.
//
// Each step of the hand moves the level from where it stands, never from where
// the hand pressed: past an end, the hand turning back moves it at once,
// instead of first travelling back the way it overshot.
[[nodiscard]] inline double
turned(double proportion, double right, double down, double across, double upward, bool fine)
{
    const auto moved = right / std::max(1.0, across) - down / std::max(1.0, upward);
    return std::clamp(proportion + moved * (fine ? 0.1 : 1.0), 0.0, 1.0);
}

} // namespace daw::ui::knobTurn
