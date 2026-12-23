// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "daw/ui/Glass.h"
#include "daw/ui/Tokens.h"

#include <juce_gui_basics/juce_gui_basics.h>

namespace daw::ui
{

// The bubbles of a window, in frozen glass: the glass taken each time a bubble is placed, its text
// laid by the look and feel over it.
class GlassTooltipWindow final : public juce::TooltipWindow
{
public:
    GlassTooltipWindow(juce::Component* parent, const Tokens& tokens);

    juce::String getTipFor(juce::Component& component) override;

private:
    void paint(juce::Graphics& g) override;
    void moved() override;
    void resized() override;
    void freeze();

    const Tokens& tokens_;
    FrozenGlass glass_;
    juce::String text_;
};

} // namespace daw::ui
