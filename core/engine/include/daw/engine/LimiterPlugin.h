// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "daw/domain/mix/Limiter.h"

#include <tracktion_engine/tracktion_engine.h>

#include <atomic>

namespace daw::engine
{

// The limiter of the DAW (`daw.limiter`): the domain's kernel on the audio thread. Its three
// values live in its tree (a render copies the tree) and in atomics the audio thread reads: no lock,
// no allocation after initialise(). It declares its look-ahead as latency.
//
// shortcut: stereo only, a mono buffer passes untouched; it is made for the master, which is stereo.
class LimiterPlugin final : public tracktion::Plugin
{
public:
    static const char* xmlTypeName;

    explicit LimiterPlugin(tracktion::PluginCreationInfo info);
    ~LimiterPlugin() override;

    LimiterPlugin(const LimiterPlugin&) = delete;
    LimiterPlugin& operator=(const LimiterPlugin&) = delete;
    LimiterPlugin(LimiterPlugin&&) = delete;
    LimiterPlugin& operator=(LimiterPlugin&&) = delete;

    // Message thread: the values of the domain, in its units.
    void setValues(double gainDb, double ceilingDb, double releaseMs);

    juce::String getName() const override { return "Limiteur"; }
    juce::String getPluginType() override { return xmlTypeName; }
    juce::String getShortName(int) override { return "Lim"; }
    juce::String getSelectableDescription() override { return "Limiteur"; }
    bool canBeAddedToClip() override { return false; }
    bool canBeAddedToRack() override { return false; }
    int getNumOutputChannelsGivenInputs(int numInputChannels) override { return numInputChannels; }
    BusLayout getBusses() const override { return BusLayout::singleStereoInOut(); }
    // What the kernel really delays: a whole number of samples (220.5 at 44.1 kHz is 221).
    double getLatencySeconds() override
    {
        return sampleRate > 0.0 ? static_cast<double>(kernel_.latency()) / sampleRate
                                : domain::mix::Limiter::lookAheadSeconds;
    }

    void initialise(const tracktion::PluginInitialisationInfo& info) override;
    void deinitialise() override {}
    void reset() override;
    void applyToBuffer(const tracktion::PluginRenderContext& context) override;

private:
    domain::mix::Limiter kernel_;
    std::atomic<float> gainDb_{0.0f};
    std::atomic<float> ceilingDb_{-1.0f};
    std::atomic<float> releaseMs_{80.0f};
    std::atomic<bool> changed_{true};
};

} // namespace daw::engine
