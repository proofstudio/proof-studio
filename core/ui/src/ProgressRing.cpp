// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/ui/ProgressRing.h"

#include "daw/ui/FrameTicker.h"
#include "daw/ui/Tokens.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace daw::ui
{
namespace
{

// The part of the circle a turning ring shows.
constexpr float turningPart = 0.25f;

// How often the time is looked at while nothing turns: a second is never shown late by more than this.
constexpr int clockLookMs = 250;

} // namespace

ProgressRing::ProgressRing(juce::Component& owner, const Tokens& tokens)
    : owner_(owner)
    , tokens_(tokens)
{
}

ProgressRing::~ProgressRing()
{
    stopTimer();
}

void ProgressRing::start()
{
    startedMs_ = juce::Time::getMillisecondCounterHiRes();
    lastSecond_ = -1;
}

void ProgressRing::stop()
{
    startedMs_ = -1.0;
    turning_ = {};
    clock_ = {};
    stopTimer();
}

double ProgressRing::elapsedSeconds() const
{
    return running() ? (juce::Time::getMillisecondCounterHiRes() - startedMs_) / 1000.0 : 0.0;
}

bool ProgressRing::longEnough() const
{
    return running() && elapsedSeconds() * 1000.0 >= tokens_.number("motion.duration.waitShown");
}

void ProgressRing::paint(juce::Graphics& g, juce::Rectangle<int> area, std::optional<double> done)
{
    const auto side = static_cast<float>(std::min(area.getWidth(), area.getHeight()));
    const auto stroke = tokens_.number("stroke.ring");
    if (side <= stroke * 2.0f)
        return;
    const auto square = area.toFloat().withSizeKeepingCentre(side, side).reduced(stroke * 0.5f);
    const auto centre = square.getCentre();
    const auto radius = square.getWidth() * 0.5f;
    const auto twoPi = juce::MathConstants<float>::twoPi;

    juce::Path track;
    track.addCentredArc(centre.x, centre.y, radius, radius, 0.0f, 0.0f, twoPi, true);
    g.setColour(tokens_.colour("color.skeleton"));
    g.strokePath(track, juce::PathStrokeType{stroke});

    juce::Path arc;
    const juce::PathStrokeType trait{stroke, juce::PathStrokeType::curved, juce::PathStrokeType::rounded};
    g.setColour(tokens_.colour("color.accent.primary"));
    if (done.has_value())
    {
        const auto part = static_cast<float>(std::clamp(*done, 0.0, 1.0));
        if (part > 0.0f)
        {
            arc.addCentredArc(centre.x, centre.y, radius, radius, 0.0f, 0.0f, twoPi * part, true);
            g.strokePath(arc, trait);
        }
        painted(area, false);
        return;
    }

    if (!FrameTicker::animates())
    {
        // At rest: a dotted quarter, still.
        arc.addCentredArc(centre.x, centre.y, radius, radius, 0.0f, 0.0f, twoPi * turningPart, true);
        juce::Path dotted;
        const float dashes[] = {stroke, stroke * 1.5f};
        juce::PathStrokeType{stroke}.createDashedStroke(dotted, arc, dashes, 2);
        g.fillPath(dotted);
        painted(area, false);
        return;
    }

    const auto turn = tokens_.number("motion.duration.ringTurn");
    const auto from =
        twoPi * static_cast<float>(std::fmod(FrameTicker::nowMs(), static_cast<double>(turn)) / turn);
    arc.addCentredArc(centre.x, centre.y, radius, radius, 0.0f, from, from + twoPi * turningPart, true);
    g.strokePath(arc, trait);
    painted(area, true);
}

void ProgressRing::paintElapsed(juce::Graphics& g,
                                juce::Rectangle<int> area,
                                const juce::Font& font,
                                juce::Justification justification)
{
    if (!running())
        return;
    clock_ = clock_.isEmpty() ? area : clock_.getUnion(area);
    if (!isTimerRunning())
        startTimer(clockLookMs);
    const auto said = elapsedText(elapsedSeconds());
    if (said.isEmpty())
        return;
    g.setColour(tokens_.colour("color.text.tertiary"));
    g.setFont(font);
    g.drawText(said, area, justification, false);
}

juce::String ProgressRing::elapsedText(double seconds)
{
    if (seconds < 1.0)
        return {};
    const auto whole = static_cast<int>(seconds);
    if (whole < 60)
        return juce::String(whole) + " s";
    return juce::String(whole / 60) + " min " + juce::String(whole % 60) + " s";
}

void ProgressRing::painted(juce::Rectangle<int> area, bool turning)
{
    if (turning)
    {
        turning_ = turning_.isEmpty() ? area : turning_.getUnion(area);
        const auto light = 1000 / std::max(1, tokens_.integer("motion.light.framesPerSecond"));
        if (!isTimerRunning() || getTimerInterval() != light)
            startTimer(light);
    }
    else if (running() && !isTimerRunning())
        startTimer(clockLookMs);
}

void ProgressRing::timerCallback()
{
    // Nothing painted since the last tick: the wait is over, or out of sight.
    if ((turning_.isEmpty() && clock_.isEmpty()) || !running())
    {
        stopTimer();
        return;
    }
    if (!turning_.isEmpty())
    {
        owner_.repaint(std::exchange(turning_, {}));
        if (!FrameTicker::animates())
            startTimer(clockLookMs);
    }
    if (const auto second = static_cast<int>(elapsedSeconds()); second != lastSecond_ && !clock_.isEmpty())
    {
        lastSecond_ = second;
        owner_.repaint(std::exchange(clock_, {}));
    }
}

} // namespace daw::ui
