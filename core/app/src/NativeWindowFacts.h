// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include <juce_core/juce_core.h>

namespace daw::app::windows
{

// What Windows says of a window of Proof outside its main window,
// read from Windows and not from JUCE: a test that
// asks JUCE would say what JUCE asked for, not what the screen shows.
struct NativeFacts
{
    bool exists{false};
    // A button in the taskbar: WS_EX_APPWINDOW, or neither a tool window nor owned.
    bool inTaskbar{false};
    // The system draws something around it: its client area is smaller than
    // the window (JUCE keeps WS_CAPTION for the shadow, so the style says nothing).
    bool systemFrame{false};
    bool ownedByMain{false};
    bool visible{false};
    // A visible window two levels down, below its top edge: a plugin's own,
    // drawn in the child window its frame gave it (CLAP).
    bool holdsPlugin{false};
    juce::String process; // the executable's file name
};

[[nodiscard]] NativeFacts nativeFacts(void* window, void* main);

// The visible window of another process owned by `main`: an isolated plugin's.
[[nodiscard]] void* ownedByAnotherProcess(void* main);

[[nodiscard]] bool isVisible(void* window);
void minimise(void* window);
void restore(void* window);

// Whether Windows knows a battery on this machine, a laptop then: its F keys are said « Fn+F5 ».
// False when Windows does not answer.
[[nodiscard]] bool machineHasBattery();

} // namespace daw::app::windows
