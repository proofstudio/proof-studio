// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/engine/LimiterPlugin.h"

namespace daw::engine
{
namespace
{

const juce::Identifier gainProperty{"dawLimiterGain"};
const juce::Identifier ceilingProperty{"dawLimiterCeiling"};
const juce::Identifier releaseProperty{"dawLimiterRelease"};

} // namespace

const char* LimiterPlugin::xmlTypeName = "dawLimiter";

LimiterPlugin::LimiterPlugin(tracktion::PluginCreationInfo info)
    : tracktion::Plugin(info)
{
    gainDb_ = static_cast<float>(static_cast<double>(state.getProperty(gainProperty, 0.0)));
    ceilingDb_ = static_cast<float>(static_cast<double>(state.getProperty(ceilingProperty, -1.0)));
    releaseMs_ = static_cast<float>(static_cast<double>(state.getProperty(releaseProperty, 80.0)));
}

LimiterPlugin::~LimiterPlugin()
{
    notifyListenersOfDeletion();
}

void LimiterPlugin::setValues(double gainDb, double ceilingDb, double releaseMs)
{
    state.setProperty(gainProperty, gainDb, nullptr);
    state.setProperty(ceilingProperty, ceilingDb, nullptr);
    state.setProperty(releaseProperty, releaseMs, nullptr);
    gainDb_ = static_cast<float>(gainDb);
    ceilingDb_ = static_cast<float>(ceilingDb);
    releaseMs_ = static_cast<float>(releaseMs);
    changed_ = true;
}

void LimiterPlugin::initialise(const tracktion::PluginInitialisationInfo& info)
{
    kernel_.prepare(info.sampleRate);
    changed_ = true;
}

void LimiterPlugin::reset()
{
    kernel_.reset();
}

void LimiterPlugin::applyToBuffer(const tracktion::PluginRenderContext& context)
{
    const juce::ScopedNoDenormals noDenormals; // a tail that dies must not slow the audio thread
    if (context.destBuffer == nullptr || context.bufferNumSamples <= 0 ||
        context.destBuffer->getNumChannels() < 2)
        return;
    if (changed_.exchange(false))
        kernel_.set(gainDb_.load(), ceilingDb_.load(), releaseMs_.load());
    kernel_.process(context.destBuffer->getWritePointer(0, context.bufferStartSample),
                    context.destBuffer->getWritePointer(1, context.bufferStartSample),
                    static_cast<std::size_t>(context.bufferNumSamples));
}

} // namespace daw::engine
