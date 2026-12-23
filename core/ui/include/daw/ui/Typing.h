// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

namespace daw::ui
{

// The property a component that types sets on itself (the terminal): its keys write, the
// computer's keyboard plays no note and Tab opens no wheel, as in a text field.
inline constexpr const char* typingProperty = "daw.typing";

// True for a text field or a component that types: the keys go to it, never to Proof's shortcuts.
[[nodiscard]] inline bool typesText(const juce::Component* focused)
{
    return dynamic_cast<const juce::TextEditor*>(focused) != nullptr ||
           (focused != nullptr && static_cast<bool>(focused->getProperties()[typingProperty]));
}

} // namespace daw::ui
