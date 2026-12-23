// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "daw/ui/Tokens.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <functional>

namespace daw::ui
{

// The frozen glass of what floats (the direction « Lentille »): a menu, the
// wheel, a box, a bubble, a card. Computed once, when the piece appears or changes size, from an image of
// what it covers at that moment: that image blurred, its edge bent like a lens by rings a little enlarged, a
// veil under the text, a rim of light. Then laid as it is at each image: it does not follow the canvas that
// moves beneath it (the blur hides it). Kept by the piece, gone with it; no cache of its own.
//
// On the light pace (the software renderer, where a blur costs 300 ms an image), with « Verre » off, or on a
// machine the measure finds too slow, there is no glass: the piece is filled with a plain veil of the same
// shape.
class FrozenGlass
{
public:
    // Computes the glass of `piece` for a rounded rectangle (in the piece's coordinates) from what the window
    // beneath it paints there. Only the shape is kept on the light pace. A piece inside that window is
    // frozen while it is hidden (before it is shown): the window's picture must not hold the piece.
    void freeze(juce::Component& piece, juce::Rectangle<float> bounds, float radius, const Tokens& tokens);
    // The same over a picture its owner paints itself, in the coordinates of `bounds`, at `screenScale`: the
    // band over the ground behind the pages, which a snapshot would take with the band on it.
    void freezeOver(juce::Rectangle<float> bounds,
                    float radius,
                    const Tokens& tokens,
                    float screenScale,
                    const std::function<void(juce::Graphics&)>& under);
    // Lays the glass, or the plain veil of the same shape when there is none, at `opacity` (a fade).
    void paint(juce::Graphics& g, const Tokens& tokens, float opacity = 1.0f) const;
    void forget() { image_ = {}; }
    [[nodiscard]] bool frozen() const noexcept { return image_.isValid(); }

    // The window of the application under `piece`, frontmost first, never `piece` nor a menu; the window the
    // piece is in, for a piece inside one.
    [[nodiscard]] static juce::Component* beneath(const juce::Component& piece);

    // True while a glass takes its picture of the window: a piece shown inside that window paints nothing
    // then, so that no glass holds itself.
    [[nodiscard]] static bool freezing() noexcept;

    // « Verre », a setting of the machine: off, every piece lays the plain veil of its shape, as
    // on the light pace. `active()` is the two together.
    static void setOn(bool on) noexcept;
    [[nodiscard]] static bool active() noexcept;
    // Called once when the measure finds the glass too slow for this machine (model/GlassPace.h): the
    // glass is already off for the session; the owner keeps it off and says so.
    static void onTooSlow(std::function<void(double ms)> said);

private:
    // From the picture of what lies under `area` (the bounds and the lens's margin), taken at `shotScale`.
    void
    build(juce::Image shot, float shotScale, juce::Point<int> shotOrigin, float screen, const Tokens& tokens);

    juce::Image image_;
    juce::Rectangle<float> bounds_;
    float radius_{0.0f};
    float scale_{1.0f};
};

// A glass carried by a window whose own paint lays it (a box: its text is painted by the window, under its
// children): an invisible child, gone with the window, that the look and feel finds by its type.
class GlassHolder final : public juce::Component
{
public:
    GlassHolder() { setInterceptsMouseClicks(false, false); }
    FrozenGlass glass;

    // The holder among `window`'s children, if any.
    [[nodiscard]] static const GlassHolder* of(const juce::Component& window);
};

} // namespace daw::ui
