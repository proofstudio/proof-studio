// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/engine/EchoPlugin.h"

namespace daw::engine
{
namespace
{

const juce::Identifier timeProperty{"dawEchoTime"};
const juce::Identifier feedbackProperty{"dawEchoFeedback"};

} // namespace

const char* EchoPlugin::xmlTypeName = "dawEcho";

EchoPlugin::EchoPlugin(tracktion::PluginCreationInfo info)
    : tracktion::Plugin(info)
{
    timeMs_ = static_cast<float>(static_cast<double>(state.getProperty(timeProperty, 375.0)));
    feedbackDb_ = static_cast<float>(static_cast<double>(state.getProperty(feedbackProperty, -9.0)));
}

EchoPlugin::~EchoPlugin()
{
    notifyListenersOfDeletion();
}

void EchoPlugin::setValues(double timeMs, double feedbackDb)
{
    state.setProperty(timeProperty, timeMs, nullptr);
    state.setProperty(feedbackProperty, feedbackDb, nullptr);
    timeMs_ = static_cast<float>(timeMs);
    feedbackDb_ = static_cast<float>(feedbackDb);
    changed_ = true;
}

void EchoPlugin::initialise(const tracktion::PluginInitialisationInfo& info)
{
    kernel_.prepare(info.sampleRate);
    changed_ = true;
}

void EchoPlugin::reset()
{
    kernel_.reset();
}

void EchoPlugin::applyToBuffer(const tracktion::PluginRenderContext& context)
{
    const juce::ScopedNoDenormals noDenormals; // a tail that dies must not slow the audio thread
    if (context.destBuffer == nullptr || context.bufferNumSamples <= 0 ||
        context.destBuffer->getNumChannels() < 2)
        return;
    if (changed_.exchange(false))
        kernel_.set(timeMs_.load(), feedbackDb_.load());
    kernel_.process(context.destBuffer->getWritePointer(0, context.bufferStartSample),
                    context.destBuffer->getWritePointer(1, context.bufferStartSample),
                    static_cast<std::size_t>(context.bufferNumSamples));
}

} // namespace daw::engine
