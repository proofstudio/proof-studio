// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "daw/ui/Tokens.h"

#include <juce_gui_basics/juce_gui_basics.h>

namespace daw::ui
{

// Lays a frozen glass behind the items of a menu window as JUCE has just built it, placed and sized, not yet
// shown: a child at the back that takes no click, computed once, gone with the window. A submenu's
// glass shows the window beneath it, not the menu it comes from.
void attachMenuGlass(juce::Component& window, const Tokens& tokens);

// A click in a menu's shadow closes the menus, as a click outside them does. The shadow is the
// menu window's own margin (DawLookAndFeel draws the island inside it): JUCE took a click there as one inside
// the menu, on no item, and the menu stayed. Listens to every mouse down of the application (a global
// listener).
class MenuShadowClicks final : public juce::MouseListener
{
public:
    explicit MenuShadowClicks(int margin);
    ~MenuShadowClicks() override;
    MenuShadowClicks(const MenuShadowClicks&) = delete;
    MenuShadowClicks& operator=(const MenuShadowClicks&) = delete;
    MenuShadowClicks(MenuShadowClicks&&) = delete;
    MenuShadowClicks& operator=(MenuShadowClicks&&) = delete;

    void mouseDown(const juce::MouseEvent& event) override;

private:
    int margin_;
};

} // namespace daw::ui
