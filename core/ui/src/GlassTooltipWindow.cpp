// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/ui/GlassTooltipWindow.h"

namespace daw::ui
{

GlassTooltipWindow::GlassTooltipWindow(juce::Component* parent, const Tokens& tokens)
    : juce::TooltipWindow(parent)
    , tokens_{tokens}
{
    setOpaque(false);
    // The look and feel lays only the text: the glass is the bubble.
    setColour(backgroundColourId, juce::Colour{});
    setColour(outlineColourId, juce::Colour{});
}

void GlassTooltipWindow::paint(juce::Graphics& g)
{
    if (FrozenGlass::freezing())
        return;
    glass_.paint(g, tokens_);
    getLookAndFeel().drawTooltip(g, text_, getWidth(), getHeight());
}

// JUCE keeps the tip it shows to itself: it is the last one asked for, under the pointer.
juce::String GlassTooltipWindow::getTipFor(juce::Component& component)
{
    text_ = juce::TooltipWindow::getTipFor(component);
    return text_;
}

void GlassTooltipWindow::moved()
{
    freeze();
}

void GlassTooltipWindow::resized()
{
    freeze();
}

void GlassTooltipWindow::freeze()
{
    if (getWidth() > 0 && getHeight() > 0)
        glass_.freeze(*this, getLocalBounds().toFloat(), tokens_.number("radius.md"), tokens_);
}

} // namespace daw::ui
