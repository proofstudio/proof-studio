// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "SongMeasure.h"

#include <string_view>

namespace daw::app
{

SongMeasure::SongMeasure(Wiring wiring)
    : wiring_{std::move(wiring)}
{
    token_ = wiring_.bus.addObserver(*this);
    changedAtMs_ = juce::Time::getMillisecondCounterHiRes();
    startTimer(pollMs);
}

SongMeasure::~SongMeasure()
{
    stopTimer();
    wiring_.mix.stopQuietMeasure(); // its callback holds this
    wiring_.bus.removeObserver(token_);
}

void SongMeasure::changed(const domain::Receipt& receipt)
{
    if (std::string_view{receipt.type}.substr(0, 10) == "transport.")
        return;
    wanted_ = true;
    started_ = false;
    remarkDue_ = false;
    changedAtMs_ = juce::Time::getMillisecondCounterHiRes();
    wiring_.mix.stopQuietMeasure();
}

void SongMeasure::timerCallback()
{
    const auto now = juce::Time::getMillisecondCounterHiRes();
    const bool may = wiring_.mayMeasure();
    if (!may && wiring_.mix.measuringQuietly())
        wiring_.mix.stopQuietMeasure();

    // The remark, remarkQuietMs after the measure with no change; never two within remarkGapMs, never more
    // than remarkMostPerLaunch, a song without a finding costing neither. Not settled (the copilot not ready,
    // a request running): asked again at the next tick.
    if (remarkDue_ && may && now - measuredAtMs_ >= remarkQuietMs && remarksAsked_ < remarkMostPerLaunch &&
        (lastRemarkMs_ == 0.0 || now - lastRemarkMs_ >= remarkGapMs) && wiring_.remark)
        if (const auto asked = wiring_.remark(); asked.has_value())
        {
            remarkDue_ = false;
            if (*asked)
            {
                lastRemarkMs_ = now;
                ++remarksAsked_;
            }
        }

    // Stopped before its end (the song played, a mix began): asked again.
    if (started_ && !wiring_.mix.measuringQuietly())
    {
        started_ = false;
        wanted_ = true;
    }
    if (!wanted_ || !may || wiring_.mix.measuringQuietly() || now - changedAtMs_ < quietMs)
        return;
    // Started, or measured already: nothing more for this state until it changes.
    if (wiring_.mix.measureQuietly(
            [this]
            {
                started_ = false;
                remarkDue_ = true;
                measuredAtMs_ = juce::Time::getMillisecondCounterHiRes();
            }))
    {
        wanted_ = false;
        started_ = wiring_.mix.measuringQuietly();
    }
}

} // namespace daw::app
