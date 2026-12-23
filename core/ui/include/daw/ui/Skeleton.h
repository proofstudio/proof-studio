// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

namespace daw::ui
{

class Tokens;

// The shape of what a wait will put in its place, in grey bars that breathe,
// instead of an empty place: a mix being measured, samples being
// measured, a reference being read, a plugin that starts.
//
// One per owner. The owner calls paint() from its own paint while it waits;
// while it does, the places painted are repainted at the light pace, and only
// they. Nothing moves while the screen is held still or on the light pace
// (a verification, a machine whose graphics struggle): the bars stay, at rest.
// When the owner no longer paints one, the timer stops at its next tick.
class Skeleton final : private juce::Timer
{
public:
    Skeleton(juce::Component& owner, const Tokens& tokens);
    ~Skeleton() override;

    // Rows of bars in the area, `rows` of them, the last one shorter: a list,
    // a card, a set of values to come.
    void paint(juce::Graphics& g, juce::Rectangle<int> area, int rows);

    // One bar filling the area: a slot, a line.
    void paintBar(juce::Graphics& g, juce::Rectangle<int> area);

    // A bar at rest, for a painter whose wait is short and whose owner is
    // costly to repaint: a waveform still being measured.
    static void paintAtRest(juce::Graphics& g, const Tokens& tokens, juce::Rectangle<float> bar);

private:
    void timerCallback() override;
    void painted(juce::Rectangle<int> area);
    [[nodiscard]] float breath() const;

    juce::Component& owner_;
    const Tokens& tokens_;
    juce::Rectangle<int> painted_;

    JUCE_DECLARE_NON_COPYABLE(Skeleton)
};

} // namespace daw::ui
