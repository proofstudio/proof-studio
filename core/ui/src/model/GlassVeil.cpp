// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/ui/model/GlassVeil.h"

#include <algorithm>
#include <cmath>

namespace daw::ui::glassveil
{

namespace
{

double luminance(std::uint32_t argb) noexcept
{
    const auto channel = [](std::uint32_t value)
    {
        const auto c = static_cast<double>(value) / 255.0;
        return c <= 0.03928 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4);
    };
    return 0.2126 * channel((argb >> 16) & 0xffU) + 0.7152 * channel((argb >> 8) & 0xffU) +
           0.0722 * channel(argb & 0xffU);
}

} // namespace

double contrast(std::uint32_t a, std::uint32_t b) noexcept
{
    const auto la = luminance(a), lb = luminance(b);
    return (std::max(la, lb) + 0.05) / (std::min(la, lb) + 0.05);
}

std::uint32_t over(std::uint32_t veil, double alpha, std::uint32_t under) noexcept
{
    const auto mix = [&](int shift)
    {
        const auto a = static_cast<double>((veil >> shift) & 0xffU);
        const auto b = static_cast<double>((under >> shift) & 0xffU);
        return static_cast<std::uint32_t>(std::lround(a * alpha + b * (1.0 - alpha)));
    };
    return 0xff000000U | (mix(16) << 16) | (mix(8) << 8) | mix(0);
}

double alphaFor(std::uint32_t veil,
                const std::vector<std::uint32_t>& inks,
                const std::vector<std::uint32_t>& beneath,
                double least,
                double most,
                double ratio,
                double step) noexcept
{
    // Every pixel handed in: two grounds of the same luminance blend to different ones under a coloured veil.
    for (auto alpha = least; alpha < most; alpha += std::max(step, 0.001))
    {
        const auto holds = [&](std::uint32_t ground)
        {
            const auto laid = over(veil, alpha, ground);
            return std::all_of(
                inks.begin(), inks.end(), [&](auto ink) { return contrast(ink, laid) >= ratio; });
        };
        if (std::all_of(beneath.begin(), beneath.end(), holds))
            return alpha;
    }
    return most;
}

} // namespace daw::ui::glassveil
