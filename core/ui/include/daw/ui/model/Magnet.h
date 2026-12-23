// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "daw/domain/Tr.h"

#include <array>
#include <cmath>
#include <string>
#include <string_view>

namespace daw::ui::magnet
{

// The resolutions of the magnet.
// The roll's and the canvas's are two settings of this machine, never in the project. Pure, so that each
// is tested without a screen.
//
// A step in beats: 0 is no magnet, a position stays where the hand is; `bar` is the bar of the project,
// whatever its length, the canvas's alone.
inline constexpr double none = 0.0;
inline constexpr double bar = -1.0;

// The shortest a note gets without a magnet: a sixty-fourth note.
inline constexpr double shortestNote = 0.0625;

inline constexpr const char* barKey = "Mesure";
inline constexpr const char* noneKey = "Aucun";

struct Choice
{
    std::string_view key; // what is kept, in French whatever the language; `saidOf` is what the button says
    const char* label;    // what the menu says, through `tr`
    double beats;
    bool separatorBefore;
};

inline constexpr std::array<Choice, 10> choices{{
    {barKey, trKey("Mesure"), bar, false},
    {noneKey, trKey("Aucun (Alt tenu)"), none, false},
    {"1/4", trKey("le temps · 1/4"), 1.0, true},
    {"1/8", "1/8", 0.5, false},
    {"1/16", "1/16", 0.25, false},
    {"1/32", "1/32", 0.125, false},
    {"1/64", "1/64", 0.0625, false},
    {"1/8 T", trKey("triolets · 1/8 T"), 1.0 / 3.0, true},
    {"1/16 T", "1/16 T", 1.0 / 6.0, false},
    {"1/32 T", "1/32 T", 1.0 / 12.0, false},
}};

// What the button says of a key.
[[nodiscard]] inline std::string saidOf(std::string_view key)
{
    return key == barKey ? tr("Mesure") : key == noneKey ? tr("Aucun##aimant") : std::string{key};
}

// The roll's first choice is « Aucun »: a bar is the canvas's alone.
inline constexpr std::size_t firstOfRoll = 1;

inline constexpr std::string_view rollDefault = "1/16";
inline constexpr std::string_view canvasDefault = barKey;

// The choice kept, or the default when what was kept is not one (nothing kept, an older word).
[[nodiscard]] inline constexpr const Choice& choiceOf(std::string_view key,
                                                      std::string_view fallback) noexcept
{
    const Choice* other = &choices[0];
    for (const auto& choice : choices)
    {
        if (choice.key == key)
            return choice;
        if (choice.key == fallback)
            other = &choice;
    }
    return *other;
}

// Where a position lands under a step: the line at or before it, the nearest line, or itself without a
// magnet.
[[nodiscard]] inline double floorTo(double beats, double step) noexcept
{
    return step > 0.0 ? std::floor(beats / step) * step : beats;
}
// The same under the hand: a pixel covers half a pixel on either side of what beatAtX reads, and a line
// drawn on that pixel is the hand's (a point dragged straight along its beat stays on it).
[[nodiscard]] inline double floorAtPixel(double beats, double step, double beatsPerPixel) noexcept
{
    return step > 0.0 ? floorTo(beats + beatsPerPixel / 2.0, step) : beats;
}
[[nodiscard]] inline double nearestTo(double beats, double step) noexcept
{
    return step > 0.0 ? std::round(beats / step) * step : beats;
}

// Under this, two positions are the same: half a step, so that a click that trembles leaves a played note
// where it is, or next to nothing without a magnet.
[[nodiscard]] inline double sameWithin(double step) noexcept
{
    return step > 0.0 ? step / 2.0 : 1e-9;
}

} // namespace daw::ui::magnet
