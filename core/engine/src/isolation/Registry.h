// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include <cstdint>

namespace daw::engine::isolation::registry
{

// What the instances share with daw/engine/Isolation.h (Isolation.cpp).

// Microseconds, from the high-resolution counter: comparable across threads.
[[nodiscard]] double now() noexcept;

// When a plugin asked to process `frames` at `callStart` must have answered:
// half the card's period after the card's block began,
// or, outside a card's block, half of its own length
// after it was asked.
[[nodiscard]] double deadline(double callStart, int frames, double sampleRate) noexcept;

void addHost(std::uint32_t processId) noexcept;
void removeHost(std::uint32_t processId) noexcept;
void countLost() noexcept;
void countWake() noexcept;

// A plugin's health changed: the screen is told, on the message thread.
void healthChanged();

// A shortcut typed in a plugin's window, handed to Proof (message thread).
void shortcut(int virtualKey, bool ctrl, bool shift, bool alt);

// The switch in the bar of a plugin's window clicked, in the host of that process.
void bypassAsked(std::uint32_t processId);

} // namespace daw::engine::isolation::registry
