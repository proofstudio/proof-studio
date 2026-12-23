// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "daw/domain/project/ProjectState.h"

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace daw::ui::effectChoices
{

// What the effect picker shows: the effects of Proof Studio, the ones used last, then the
// person's plugins by family, all filtered by what is typed. The same list
// behind the « ＋ » of a strip, of a link of the flux, and the browser.

// The families the person's plugins are shown in, in this order.
enum class Family
{
    equaliser,
    dynamics,
    reverb,
    delay,
    distortion,
    modulation,
    other
};

[[nodiscard]] std::string_view nameOf(Family family) noexcept; // French, for the screen

// The family of a plugin, read from what it says of itself (its category,
// « Fx|Reverb », « EQ », « Dynamics »…), then from its name when the category
// says nothing ; `answered` is what the person said it is, for a reverb or a
// delay (the page « Bus »), and wins.
[[nodiscard]] Family
familyOf(std::string_view category, std::string_view name, std::optional<Family> answered);

struct Installed
{
    domain::PluginRef ref;
    Family family{Family::other};
};

struct Row
{
    // A heading names a section and cannot be chosen.
    bool heading{false};
    std::string text;
    domain::PluginRef ref;
};

// The rows, in order: « Effets de Proof Studio », « Derniers utilisés » (at
// most `recentCount`), then one section per family that has a plugin. With a
// query, only what matches it, every word of it, case and accents aside; an
// empty section is left out.
inline constexpr std::size_t recentCount = 5;
[[nodiscard]] std::vector<Row> rows(const std::vector<domain::PluginRef>& internal,
                                    const std::vector<domain::PluginRef>& recent,
                                    const std::vector<Installed>& installed,
                                    std::string_view query);

// The first row that can be chosen, what Enter takes; none when there is none.
[[nodiscard]] std::optional<std::size_t> firstChoice(const std::vector<Row>& shown);

// The recent list after `used`: in front, once, never longer than recentCount.
[[nodiscard]] std::vector<domain::PluginRef> afterUse(std::vector<domain::PluginRef> recent,
                                                      const domain::PluginRef& used);

} // namespace daw::ui::effectChoices
