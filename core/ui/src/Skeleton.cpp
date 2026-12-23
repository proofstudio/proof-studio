// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/ui/Skeleton.h"

#include "daw/ui/FrameTicker.h"
#include "daw/ui/Tokens.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace daw::ui
{

Skeleton::Skeleton(juce::Component& owner, const Tokens& tokens)
    : owner_(owner)
    , tokens_(tokens)
{
}

Skeleton::~Skeleton()
{
    stopTimer();
}

void Skeleton::paint(juce::Graphics& g, juce::Rectangle<int> area, int rows)
{
    if (rows <= 0 || area.isEmpty())
        return;
    // Lengths that read as lines of text, not as a grid; the last one shorter.
    constexpr std::array<float, 4> lengths{1.0f, 0.82f, 0.9f, 0.7f};
    constexpr auto last = 0.55f;
    const auto row = area.getHeight() / rows;
    const auto height =
        std::min(static_cast<float>(row - tokens_.integer("space.xs")), tokens_.number("font.size.caption"));
    if (height <= 0.0f)
        return;
    g.setColour(tokens_.colour("color.skeleton").withMultipliedAlpha(breath()));
    for (int index = 0; index < rows; ++index)
    {
        const auto line = area.withY(area.getY() + index * row).withHeight(row).toFloat();
        const auto length =
            index == rows - 1 && rows > 1 ? last : lengths[static_cast<std::size_t>(index) % 4];
        g.fillRoundedRectangle(
            {line.getX(), line.getCentreY() - height / 2.0f, line.getWidth() * length, height},
            tokens_.number("radius.sm"));
    }
    painted(area);
}

void Skeleton::paintBar(juce::Graphics& g, juce::Rectangle<int> area)
{
    if (area.isEmpty())
        return;
    g.setColour(tokens_.colour("color.skeleton").withMultipliedAlpha(breath()));
    g.fillRoundedRectangle(area.toFloat(), tokens_.number("radius.sm"));
    painted(area);
}

void Skeleton::paintAtRest(juce::Graphics& g, const Tokens& tokens, juce::Rectangle<float> bar)
{
    g.setColour(tokens.colour("color.skeleton"));
    g.fillRoundedRectangle(bar, tokens.number("radius.sm"));
}

void Skeleton::painted(juce::Rectangle<int> area)
{
    painted_ = painted_.isEmpty() ? area : painted_.getUnion(area);
    if (FrameTicker::animates() && !isTimerRunning())
        startTimerHz(tokens_.integer("motion.light.framesPerSecond"));
}

void Skeleton::timerCallback()
{
    // Nothing painted since the last tick: the wait is over, or out of sight.
    if (painted_.isEmpty() || !FrameTicker::animates())
    {
        stopTimer();
        return;
    }
    const auto area = painted_;
    painted_ = {};
    owner_.repaint(area);
}

float Skeleton::breath() const
{
    if (!FrameTicker::animates())
        return 1.0f;
    // From full to a little more than half, and back, once per period.
    const auto period = tokens_.number("motion.duration.skeleton");
    const auto phase = std::fmod(FrameTicker::nowMs(), static_cast<double>(period)) / period;
    return 0.6f + 0.4f * static_cast<float>(0.5 + 0.5 * std::cos(juce::MathConstants<double>::twoPi * phase));
}

} // namespace daw::ui
