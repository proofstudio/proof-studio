// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include <cstdint>
#include <vector>

namespace daw::ui::glassveil
{

// The veil under the text of a glass: as light as the
// direction wants, raised only as far as what lies beneath the piece asks, so that every text colour keeps
// its ratio on the worst pixel. Pure: the pixels are handed in. Colours are 0xAARRGGBB, opaque.

// The WCAG 2.x ratio between two opaque colours.
[[nodiscard]] double contrast(std::uint32_t a, std::uint32_t b) noexcept;

// `veil` laid at `alpha` (0 to 1) over `under`.
[[nodiscard]] std::uint32_t over(std::uint32_t veil, double alpha, std::uint32_t under) noexcept;

// The lightest alpha from `least` to `most`, by steps of `step`, at which every one of `inks` keeps `ratio`
// over every one of `beneath`; `most` when none does.
[[nodiscard]] double alphaFor(std::uint32_t veil,
                              const std::vector<std::uint32_t>& inks,
                              const std::vector<std::uint32_t>& beneath,
                              double least,
                              double most,
                              double ratio,
                              double step = 0.05) noexcept;

} // namespace daw::ui::glassveil
