// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

#include <optional>

namespace daw::ui
{

class Tokens;

// What a wait of more than a second shows: a ring that fills when
// the work is counted — the stems of an export, the eight steps of a sound — and turns when it is not — a
// model that loads —, the time spent beside it. The skeleton stays for what is to come, not for how far a
// wait has gone.
//
// One per owner, painted from the owner's paint like the skeleton: a trait of stroke.ring in accent.primary
// on a track of color.skeleton, metric.wait.ringCard on a card, metric.wait.ringRow in a row. While it turns,
// only the places it painted are repainted, at the light pace; the time is repainted once a second. With «
// Réduire les animations », or the screen held still, it does not turn: a dotted arc at rest; the time still
// goes on.
class ProgressRing final : private juce::Timer
{
public:
    ProgressRing(juce::Component& owner, const Tokens& tokens);
    ~ProgressRing() override;

    // The wait begins now: the time is counted from here. stop() ends it; nothing is repainted after.
    void start();
    void stop();
    [[nodiscard]] bool running() const noexcept { return startedMs_ >= 0.0; }
    [[nodiscard]] double elapsedSeconds() const;
    // Whether a wait that may be short has lasted long enough to be shown (motion.duration.waitShown), so a
    // short one does not blink.
    [[nodiscard]] bool longEnough() const;

    // The ring in the area (a square at its centre). `done` from 0 to 1 fills it; none turns it.
    void paint(juce::Graphics& g, juce::Rectangle<int> area, std::optional<double> done);

    // The time spent, « 12 s », « 1 min 12 s », in the given font and color.text.tertiary; nothing under a
    // second.
    void paintElapsed(juce::Graphics& g,
                      juce::Rectangle<int> area,
                      const juce::Font& font,
                      juce::Justification justification);

    // « » under a second, « 12 s », « 1 min 12 s ».
    [[nodiscard]] static juce::String elapsedText(double seconds);

private:
    void timerCallback() override;
    void painted(juce::Rectangle<int> area, bool turning);

    juce::Component& owner_;
    const Tokens& tokens_;
    double startedMs_{-1.0};
    juce::Rectangle<int> turning_;
    juce::Rectangle<int> clock_;
    int lastSecond_{-1};

    JUCE_DECLARE_NON_COPYABLE(ProgressRing)
};

} // namespace daw::ui
