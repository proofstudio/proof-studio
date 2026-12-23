// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "daw/domain/Tr.h"
#include "daw/domain/mix/Echo.h"

#include <tracktion_engine/tracktion_engine.h>

#include <atomic>

namespace daw::engine
{

// The echo of the DAW (`daw.delay`): the domain's kernel on the audio thread, the repeats
// alone, made for a bus strips send to. Its two values live in its tree (a render copies the tree) and
// in atomics the audio thread reads: no lock, no allocation after initialise().
//
// shortcut: stereo only, a mono buffer passes untouched; a bus is stereo.
class EchoPlugin final : public tracktion::Plugin
{
public:
    static const char* xmlTypeName;

    explicit EchoPlugin(tracktion::PluginCreationInfo info);
    ~EchoPlugin() override;

    EchoPlugin(const EchoPlugin&) = delete;
    EchoPlugin& operator=(const EchoPlugin&) = delete;
    EchoPlugin(EchoPlugin&&) = delete;
    EchoPlugin& operator=(EchoPlugin&&) = delete;

    // Message thread: the values of the domain, in its units.
    void setValues(double timeMs, double feedbackDb);

    juce::String getName() const override { return tr("Écho"); }
    juce::String getPluginType() override { return xmlTypeName; }
    juce::String getShortName(int) override { return "Echo"; }
    juce::String getSelectableDescription() override { return getName(); }
    bool canBeAddedToClip() override { return false; }
    bool canBeAddedToRack() override { return false; }
    int getNumOutputChannelsGivenInputs(int numInputChannels) override { return numInputChannels; }
    BusLayout getBusses() const override { return BusLayout::singleStereoInOut(); }
    double getTailLength() const override { return domain::mix::Echo::maxSeconds; }

    void initialise(const tracktion::PluginInitialisationInfo& info) override;
    void deinitialise() override {}
    void reset() override;
    void applyToBuffer(const tracktion::PluginRenderContext& context) override;

private:
    domain::mix::Echo kernel_;
    std::atomic<float> timeMs_{375.0f};
    std::atomic<float> feedbackDb_{-9.0f};
    std::atomic<bool> changed_{true};
};

} // namespace daw::engine
