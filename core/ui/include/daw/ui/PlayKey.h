// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "daw/ui/Tokens.h"
#include "daw/ui/model/Motion.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <vector>

namespace daw::ui
{

// The play button: a piece of ink, the square of the logo. At
// rest, ▶ alone. Playing, the stroke of the logo is drawn from left to right, its point shows, and a
// light goes through it, once a bar, as bright as the Master is loud: the only thing in Proof that
// moves on its own for as long as the music plays, and it stops with the music.
//
// It has no clock: the transport hands it the time of the song at each image, and it repaints only
// its own square, only while something on it moves. The square and the glyphs are drawn once, in
// images; the light is a few short lines.
class PlayKey final : public juce::Button
{
public:
    PlayKey(const Tokens& tokens, const juce::String& name);

    // Called at each image: whether the music plays (from the clock, never from the project), how far
    // through its pass the light is, from 0 to 1, and the Master's level, from 0 to 1.
    void advance(bool playing, double passPhase, float level);

    void paintButton(juce::Graphics& g, bool highlighted, bool down) override;
    void resized() override;

    // For the checks: the light is being drawn, and how many times advance() asked for a repaint.
    [[nodiscard]] bool lightShown() const noexcept;
    [[nodiscard]] int repaintsAsked() const noexcept { return repaintsAsked_; }

private:
    void buildImages(float scale);
    void paintLight(juce::Graphics& g) const;

    const Tokens& tokens_;
    const PlayLight light_;
    bool playing_{false};
    double changedAtMs_{-1.0e9};
    double phase_{0.0};
    float level_{0.0f};
    int repaintsAsked_{0};

    // The square at rest and under the pointer, ▶, the stroke: drawn once per size and scale.
    float builtScale_{0.0f};
    juce::Image square_;
    juce::Image squareHover_;
    juce::Image glyph_;
    juce::Image trace_;
    // The stroke, cut into equal lengths, in this component's units: where the light goes.
    std::vector<juce::Point<float>> along_;
    juce::Point<float> dot_;
    float dotRadius_{0.0f};
    float glowRadius_{0.0f};
    float stroke_{0.0f};

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(PlayKey)
};

} // namespace daw::ui
