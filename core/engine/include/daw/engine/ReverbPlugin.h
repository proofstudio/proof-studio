// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "daw/domain/Tr.h"
#include "daw/domain/mix/Reverb.h"

#include <tracktion_engine/tracktion_engine.h>

#include <atomic>

namespace daw::engine
{

// The reverb of the DAW (`daw.reverb`): the domain's kernel on the audio thread, the wet
// sound alone, made for a bus strips send to. Its three values live in its tree (a render copies the
// tree) and in atomics the audio thread reads: no lock, no allocation after initialise().
//
// shortcut: stereo only, a mono buffer passes untouched; a bus is stereo.
class ReverbPlugin final : public tracktion::Plugin
{
public:
    static const char* xmlTypeName;

    explicit ReverbPlugin(tracktion::PluginCreationInfo info);
    ~ReverbPlugin() override;

    ReverbPlugin(const ReverbPlugin&) = delete;
    ReverbPlugin& operator=(const ReverbPlugin&) = delete;
    ReverbPlugin(ReverbPlugin&&) = delete;
    ReverbPlugin& operator=(ReverbPlugin&&) = delete;

    // Message thread: the values of the domain, in its units.
    void setValues(double decaySeconds, double damping, double preDelayMs);

    juce::String getName() const override { return tr("Réverbération"); }
    juce::String getPluginType() override { return xmlTypeName; }
    juce::String getShortName(int) override { return "Rev"; }
    juce::String getSelectableDescription() override { return getName(); }
    bool canBeAddedToClip() override { return false; }
    bool canBeAddedToRack() override { return false; }
    int getNumOutputChannelsGivenInputs(int numInputChannels) override { return numInputChannels; }
    BusLayout getBusses() const override { return BusLayout::singleStereoInOut(); }
    double getTailLength() const override { return static_cast<double>(decaySeconds_.load()); }

    void initialise(const tracktion::PluginInitialisationInfo& info) override;
    void deinitialise() override {}
    void reset() override;
    void applyToBuffer(const tracktion::PluginRenderContext& context) override;

private:
    domain::mix::Reverb kernel_;
    std::atomic<float> decaySeconds_{1.2f};
    std::atomic<float> damping_{0.3f};
    std::atomic<float> preDelayMs_{12.0f};
    std::atomic<bool> changed_{true};
};

} // namespace daw::engine
