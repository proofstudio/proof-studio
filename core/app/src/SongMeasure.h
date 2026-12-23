// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "MixSession.h"
#include "daw/domain/command/BusObserver.h"
#include "daw/domain/command/CommandBus.h"

#include <juce_events/juce_events.h>

#include <functional>
#include <optional>

namespace daw::app
{

// « Lire le morceau »: the song measured in the
// background once it has stopped changing, so that song.read and « Mixer » find its sound ready. Quietly: 5 s
// after the last change; never while the song plays, a take or an export runs, or the display is light
// (`mayMeasure` says so, and a measure under way stops the moment it says no, to start again later). The
// transport's own commands are not a change: what sounds is the project without its transport
// (MixSession::keyOf).
class SongMeasure final : private domain::BusObserver, private juce::Timer
{
public:
    struct Wiring
    {
        domain::CommandBus& bus;
        MixSession& mix;
        std::function<bool()> mayMeasure;
        // Asked on the message thread once the song is measured and left alone remarkQuietMs; nothing to be
        // asked again at the next tick, else settled: whether a model was asked, which alone counts.
        std::function<std::optional<bool>()> remark;
    };

    static constexpr int quietMs = 5000;
    static constexpr int pollMs = 1000;
    static constexpr double remarkQuietMs = 10000.0;
    static constexpr double remarkGapMs = 120000.0;
    static constexpr int remarkMostPerLaunch = 3; // the model may choose none each time: its cost bounded

    explicit SongMeasure(Wiring wiring);
    ~SongMeasure() override;

    SongMeasure(const SongMeasure&) = delete;
    SongMeasure& operator=(const SongMeasure&) = delete;
    SongMeasure(SongMeasure&&) = delete;
    SongMeasure& operator=(SongMeasure&&) = delete;

    // Whether the song as it is now still waits for its measure.
    [[nodiscard]] bool waiting() const noexcept { return wanted_ || started_; }

private:
    void onExecuted(const domain::Receipt& receipt) override { changed(receipt); }
    void onCoalesced(const domain::Receipt& receipt) override { changed(receipt); }
    void onUndone(const domain::Receipt& receipt) override { changed(receipt); }
    void onRedone(const domain::Receipt& receipt) override { changed(receipt); }
    void changed(const domain::Receipt& receipt);
    void timerCallback() override;

    Wiring wiring_;
    domain::ObserverToken token_;
    bool wanted_{true}; // a project opened was never measured here
    bool started_{false};
    bool remarkDue_{false};
    double changedAtMs_{0.0};
    double lastRemarkMs_{0.0};
    double measuredAtMs_{0.0};
    int remarksAsked_{0};
};

} // namespace daw::app
