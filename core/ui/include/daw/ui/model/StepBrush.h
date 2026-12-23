// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include <vector>

namespace daw::ui::stepBrush
{

// The brush of a sampler's band: a drag along the row of a
// channel that plays one pitch writes a step at each sixteenth it crosses, or,
// with the right button, takes them away — FL's paint, on the canvas.
//
// The steps a stroke crosses between two readings of the hand, from the step
// under `fromBeats` to the one under `toBeats`, both included and in the order
// crossed. A quick drag skips none, since the mouse reports a point now and
// then, not each pixel. Only steps inside the pattern [0, lengthBeats).
[[nodiscard]] std::vector<int>
crossed(double fromBeats, double toBeats, double stepBeats, double lengthBeats);

// The same brush on a line of the canvas: a click lays the pattern, a drag
// on to the right lays it again, end to end, up to the block under the hand.
// The starts of the blocks, the first at `firstBeats`; dragging left of it
// lays the first alone.
[[nodiscard]] std::vector<double> blockStarts(double firstBeats, double lengthBeats, double pointerBeats);

} // namespace daw::ui::stepBrush
