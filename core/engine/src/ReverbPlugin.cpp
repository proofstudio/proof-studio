// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/engine/ReverbPlugin.h"

namespace daw::engine
{
namespace
{

const juce::Identifier decayProperty{"dawReverbDecay"};
const juce::Identifier dampingProperty{"dawReverbDamping"};
const juce::Identifier preDelayProperty{"dawReverbPreDelay"};

} // namespace

const char* ReverbPlugin::xmlTypeName = "dawReverb";

ReverbPlugin::ReverbPlugin(tracktion::PluginCreationInfo info)
    : tracktion::Plugin(info)
{
    decaySeconds_ = static_cast<float>(static_cast<double>(state.getProperty(decayProperty, 1.2)));
    damping_ = static_cast<float>(static_cast<double>(state.getProperty(dampingProperty, 0.3)));
    preDelayMs_ = static_cast<float>(static_cast<double>(state.getProperty(preDelayProperty, 12.0)));
}

ReverbPlugin::~ReverbPlugin()
{
    notifyListenersOfDeletion();
}

void ReverbPlugin::setValues(double decaySeconds, double damping, double preDelayMs)
{
    state.setProperty(decayProperty, decaySeconds, nullptr);
    state.setProperty(dampingProperty, damping, nullptr);
    state.setProperty(preDelayProperty, preDelayMs, nullptr);
    decaySeconds_ = static_cast<float>(decaySeconds);
    damping_ = static_cast<float>(damping);
    preDelayMs_ = static_cast<float>(preDelayMs);
    changed_ = true;
}

void ReverbPlugin::initialise(const tracktion::PluginInitialisationInfo& info)
{
    kernel_.prepare(info.sampleRate);
    changed_ = true;
}

void ReverbPlugin::reset()
{
    kernel_.reset();
}

void ReverbPlugin::applyToBuffer(const tracktion::PluginRenderContext& context)
{
    const juce::ScopedNoDenormals noDenormals; // a tail that dies must not slow the audio thread
    if (context.destBuffer == nullptr || context.bufferNumSamples <= 0 ||
        context.destBuffer->getNumChannels() < 2)
        return;
    if (changed_.exchange(false))
        kernel_.set(decaySeconds_.load(), damping_.load(), preDelayMs_.load());
    kernel_.process(context.destBuffer->getWritePointer(0, context.bufferStartSample),
                    context.destBuffer->getWritePointer(1, context.bufferStartSample),
                    static_cast<std::size_t>(context.bufferNumSamples));
}

} // namespace daw::engine
