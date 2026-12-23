// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace daw::ui::gestures
{

// The gestures of a page, shown over it by F1. Until then
// the grammar of each page lived in the comments of its code and nowhere on
// the screen.
//
// One table, read by the screen and by the tests: a gesture changed in a
// panel is changed here, and the test that pins the table says which pages
// must have one.
struct Gesture
{
    std::string gesture; // what the hand does: "Ctrl + molette"
    std::string effect;  // what happens: "zoome le temps autour du pointeur"
};

// The gestures of a panel, by its identifier in the manifests ("canvas",
// "channel_rack"...). Empty for a panel that has none worth telling.
[[nodiscard]] const std::vector<Gesture>& of(std::string_view panel);

// The panels that have some: what the copilot reads to answer « comment je... ? ».
[[nodiscard]] std::vector<std::string> pages();

} // namespace daw::ui::gestures
