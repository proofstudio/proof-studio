// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

#include <functional>

namespace daw::ui::dialogs
{

// Every box of Proof goes through here: centred on the window
// it belongs to, over a light veil of that window, the button Entrée presses
// filled, and the keyboard given back where it was when the box closes.
// `over` is any component of that window; none, the application's window in
// front. The box is deleted once `answered` has its result: 0 for Échap, else
// the value of the button pressed.
void show(juce::AlertWindow* box, juce::Component* over, std::function<void(int)> answered = {});

// The window a box belongs to: the one `over` is in, else the application's window in front, never a box.
// Also the owner of Windows' file dialog: owned, it stays above Proof.
[[nodiscard]] juce::Component* windowOf(juce::Component* over);

// A box that only tells: one button, which Entrée and Échap press too.
void tell(const juce::String& title, const juce::String& message, juce::Component* over = nullptr);

} // namespace daw::ui::dialogs
