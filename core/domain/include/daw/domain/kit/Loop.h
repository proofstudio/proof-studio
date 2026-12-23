// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "daw/domain/generation/Constraints.h"
#include "daw/domain/kit/Features.h"

#include <cstddef>
#include <optional>
#include <string_view>

namespace daw::domain::kit
{

// What the browser reads of a loop, by rules alone: is it a loop,
// at what tempo, in what key. The name first, where a sample pack says it,
// then the measure. What neither says stays unsaid, never guessed.

// The key said in a name: « Keys 140 Am », « Pad_F#min », « Bass Eb minor »,
// « la mineur ». A bare natural letter only right after a number (« 140 A »):
// anywhere else it is a word. Nothing when the name says none.
[[nodiscard]] std::optional<generation::Key> keyInName(std::string_view name);

// Under this, a sound is a one-shot whatever its name says.
inline constexpr double shortestLoopSeconds = 1.5;

// How close to a whole number of bars of four beats a measured tempo must fall
// for a sound without a word for it to be called a loop.
inline constexpr double wholeBarsTolerance = 0.02;

struct LoopReading
{
    bool loop{false};
    std::optional<double> bpm;
    std::optional<generation::Key> key;
};

// `seconds` is the whole file; `left` and `right` hold what was read of it
// (`right` may be `left`), `count` samples at `rate`. The measured tempo and key
// are asked only of a sound long enough to be a loop.
[[nodiscard]] LoopReading readLoop(std::string_view path,
                                   const Features& features,
                                   const float* left,
                                   const float* right,
                                   std::size_t count,
                                   double rate,
                                   double seconds);

} // namespace daw::domain::kit
