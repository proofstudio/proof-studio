// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

namespace daw::ui::toolRow
{

// The arithmetic of the canvas's row of tools when an unfolded roll puts its
// bar there: « <channel> ▾ » and « Gamme ». Pure,
// so that a narrow row is tested without a screen.
//
// The order of what gives way, the last to go first: the channel's name cut, then the bar withdrawn.
// What keeps its place at the right end for a decision (« Garder », « Refuser »,
// « Annuler ») comes before the bar.
struct Row
{
    int width{0};     // the panel's
    int left{0};      // where the first tool begins
    int toolWidth{0}; // a tool: its icon and its letter
    int toolCount{0};
    int right{0}; // room kept free at the right end
    int gap{0};
    int kept{0};   // width of what keeps its place at the right end, 0 when nothing does
    int minBar{0}; // the narrowest bar: the chevron, « Gamme », « Suite » and « Détacher »
};

// Where the tools end.
[[nodiscard]] int toolsRight(const Row& row) noexcept;
// Where the bar ends: the right end, less what keeps its place.
[[nodiscard]] int barRight(const Row& row) noexcept;
// The room the bar has beside the tools.
[[nodiscard]] int roomFor(const Row& row) noexcept;
// The bar has its minimum.
[[nodiscard]] bool barShown(const Row& row) noexcept;

} // namespace daw::ui::toolRow
