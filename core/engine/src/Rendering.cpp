// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/engine/Rendering.h"

namespace daw::engine
{

bool renderAsPlayed(tracktion::Edit& edit, const juce::File& file)
{
    return renderTracks(edit, file, {}, true, std::nullopt, measureRate);
}

std::optional<tracktion::Renderer::Parameters>
renderParameters(tracktion::Edit& edit,
                 const juce::File& file,
                 const std::function<bool(const tracktion::AudioTrack&)>& include,
                 bool masterPlugins,
                 const std::optional<BeatSpan>& loop,
                 double sampleRate)
{
    tracktion::Renderer::Parameters parameters{edit};
    parameters.destFile = file;
    parameters.audioFormat = edit.engine.getAudioFileFormatManager().getWavFormat();
    parameters.bitDepth = 32;
    parameters.sampleRateForAudio =
        sampleRate > 0.0 ? sampleRate : edit.engine.getDeviceManager().getSampleRate();
    parameters.blockSizeForAudio = edit.engine.getDeviceManager().getBlockSize();
    parameters.time = tracktion::TimeRange{tracktion::TimePosition{}, edit.getLength()};
    if (loop.has_value())
    {
        const auto start = edit.tempoSequence.toTime(tracktion::BeatPosition::fromBeats(loop->startBeats));
        const auto end = edit.tempoSequence.toTime(tracktion::BeatPosition::fromBeats(loop->endBeats));
        if (end <= start)
            return std::nullopt;
        parameters.time = tracktion::TimeRange{start, end};
        parameters.endAllowance = tracktion::TimeDuration::fromSeconds(loopTailSeconds);
        parameters.wrapRemainder = true;

        // The song after the loop stays out of its tail. An empty list would
        // mean every clip, so a loop with nothing in it is refused.
        for (auto* track : tracktion::getAudioTracks(edit))
        {
            for (auto* clip : track->getClips())
            {
                const auto position = clip->getPosition();
                if (position.getStart() < end && position.getEnd() > start)
                    parameters.allowedClips.add(clip);
            }
        }
        if (parameters.allowedClips.isEmpty())
            return std::nullopt;
    }
    if (include)
    {
        juce::Array<tracktion::Track*> kept;
        for (auto* track : tracktion::getAudioTracks(edit))
        {
            if (include(*track))
                kept.add(track);
        }
        parameters.tracksToDo = tracktion::toBitSet(kept);
    }
    else
        parameters.tracksToDo = tracktion::toBitSet(tracktion::getAllTracks(edit));
    parameters.usePlugins = true;
    parameters.useMasterPlugins = masterPlugins;
    parameters.canRenderInMono = false;
    return parameters;
}

bool renderTracks(tracktion::Edit& edit,
                  const juce::File& file,
                  const std::function<bool(const tracktion::AudioTrack&)>& include,
                  bool masterPlugins,
                  const std::optional<BeatSpan>& loop,
                  double sampleRate)
{
    static_cast<void>(file.deleteFile());
    const auto parameters = renderParameters(edit, file, include, masterPlugins, loop, sampleRate);
    if (!parameters.has_value())
        return false;

    // The live graph lets go of the plugins for as long as the render holds
    // them, and gets them back after. Left running, the audio device and the
    // render would process the same plugin instances on two threads at once:
    // a voice of a synth, a sampler's position, a meter's totals would each
    // be written by both. The meters showed it, with 20 s of blocks too many
    // over a 100 s render.
    tracktion::TransportControl::stopAllTransports(edit.engine, false, true);
    const tracktion::TransportControl::ScopedContextAllocator restore{edit.getTransport()};
    edit.getTransport().freePlaybackContext();
    tracktion::Renderer::turnOffAllPlugins(edit);

    // The same loop Renderer::renderToFile runs when asked for no thread.
    auto task = tracktion::render_utils::createRenderTask(*parameters, "render", nullptr, nullptr);
    if (task == nullptr)
        return false;

    while (task->runJob() == juce::ThreadPoolJob::jobNeedsRunningAgain)
    {
    }
    task.reset();

    tracktion::Renderer::turnOffAllPlugins(edit);
    return file.existsAsFile() && file.getSize() > 0;
}

} // namespace daw::engine
