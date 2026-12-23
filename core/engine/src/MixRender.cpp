// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/engine/MixRender.h"

#include "daw/engine/FluxTaps.h"
#include "daw/engine/Isolation.h"
#include "daw/engine/MeterTap.h"
#include "daw/engine/MixTap.h"
#include "daw/engine/ProjectProjector.h"

#include <chrono>
#include <utility>

namespace daw::engine
{
namespace
{

const juce::Identifier domainTrackIdProperty{"dawDomainTrackId"};
const juce::Identifier domainRoleProperty{"dawDomainRole"};

double nowMs()
{
    return juce::Time::getMillisecondCounterHiRes();
}

} // namespace

struct MixRender::Slots
{
    // One analyser per tap: a domain track's strip, or the master. Owned here, looked up by the taps through
    // MixTap's registry.
    std::map<juce::String, std::unique_ptr<domain::mix::StreamAnalyser>> analysers;

    // Every key of this render starts with it: two renders alive at once — the
    // project and a proposal — never share a tap's analyser.
    juce::String prefix{juce::Uuid{}.toString() + "/"};
    std::vector<MixTap::Registration> registrations;
    std::unique_ptr<tracktion::Renderer::RenderTask> task;
    juce::File file;
    std::atomic<float> progress{0.0f};
};

std::unique_ptr<MixRender> MixRender::prepare(tracktion::Edit& live,
                                              const domain::ProjectState& state,
                                              const domain::ProjectState* proposed,
                                              PluginCatalogue* catalogue,
                                              ContentStore* store,
                                              bool inserts,
                                              bool hostsStarted,
                                              int threads)
{
    const auto started = nowMs();
    std::unique_ptr<MixRender> render{new MixRender};

    render->copy_ = RenderCopy::make(
        live, proposed != nullptr ? *proposed : state, catalogue, store, false, hostsStarted);
    if (render->copy_ == nullptr)
        return {};
    auto& copy = render->copy_->edit();
    const domain::ProjectState* measured = &render->copy_->state();

    render->slots_ = std::make_unique<Slots>();
    auto& slots = *render->slots_;
    const auto sampleRate = rate;

    const auto tap =
        [&slots, &copy, sampleRate](tracktion::PluginList& list, int index, const juce::String& key)
    {
        slots.analysers[key] = std::make_unique<domain::mix::StreamAnalyser>(sampleRate);
        slots.registrations.push_back(MixTap::enrol(slots.prefix + key, *slots.analysers[key]));
        if (auto plugin = copy.getPluginCache().createNewPlugin(
                MixTap::create(slots.prefix + key, copy.getLength().inSeconds()));
            plugin != nullptr)
            list.insertPlugin(plugin, index, nullptr);
    };

    // Each track after its inserts, before its fader: the plugins the
    // projection leads with and the user's are before the volume plugin,
    // the sends and the meter after it.
    for (auto* track : tracktion::getAudioTracks(copy))
    {
        const auto id = track->state.getProperty(domainTrackIdProperty).toString();
        const auto parsed = domain::TrackId::parse(id.toStdString());
        if (!parsed ||
            (measured->findTrack(parsed.value()) == nullptr && !(inserts && measured->isBus(parsed.value()))))
            continue;
        // The strip only: its notes and its recordings play into it,
        // summed before its inserts, so one tap hears the whole track.
        if (track->state.getProperty(domainRoleProperty).toString().isNotEmpty())
            continue;
        auto* volume = track->getVolumePlugin();
        const auto at = volume != nullptr ? track->pluginList.indexOf(volume) : -1;
        tap(track->pluginList, at, id);
    }
    tap(copy.getMasterPluginList(), -1, "master");

    // The render of the song as it plays, master plugins included; the file
    // is only where the renderer writes, the measure is what the taps heard.
    slots.file = juce::File::createTempFile(".wav");
    tracktion::Renderer::Parameters parameters{copy};
    parameters.destFile = slots.file;
    parameters.audioFormat = live.engine.getAudioFileFormatManager().getWavFormat();
    parameters.bitDepth = 32;
    parameters.sampleRateForAudio = sampleRate;
    // Larger than a device block: offline, fewer blocks are fewer hand-overs
    // between the render threads (34 s down to 30 s on sixteen tracks).
    parameters.blockSizeForAudio = 1024;
    parameters.numThreads = threads; // tracktion-rendu-fils.patch
    parameters.time = tracktion::TimeRange{tracktion::TimePosition{}, copy.getLength()};
    parameters.tracksToDo = tracktion::toBitSet(tracktion::getAllTracks(copy));
    parameters.usePlugins = true;
    parameters.useMasterPlugins = true;
    parameters.canRenderInMono = false;
    slots.task = tracktion::render_utils::createRenderTask(parameters, "mix", &slots.progress, nullptr);
    if (slots.task == nullptr)
        return {};

    render->prepareMs_ = nowMs() - started;
    return render;
}

juce::File MixRender::releaseFile()
{
    if (slots_ == nullptr || !finished_)
        return {};
    return std::exchange(slots_->file, juce::File{});
}

MixRender::~MixRender()
{
    if (slots_ != nullptr)
    {
        slots_->task.reset();
        static_cast<void>(slots_->file.deleteFile());
    }
    copy_.reset();
}

void MixRender::captureFlux(double fromSeconds, double seconds)
{
    if (copy_ == nullptr)
        return;
    fluxRate_ = rate;
    const auto from = static_cast<std::int64_t>(std::llround(std::max(0.0, fromSeconds) * fluxRate_));
    const auto samples = static_cast<int>(std::llround(std::max(0.0, seconds) * fluxRate_));
    for (auto* tap : FluxTaps{copy_->edit()}.all())
        tap->startCapture(samples, from);
}

std::map<std::tuple<std::string, std::string, bool>, std::vector<float>> MixRender::fluxCaptured() const
{
    std::map<std::tuple<std::string, std::string, bool>, std::vector<float>> places;
    if (copy_ == nullptr)
        return places;
    for (const auto* tap : FluxTaps{copy_->edit()}.all())
    {
        const auto& captured = tap->captured();
        if (captured.empty())
            continue;
        auto strip = tap->strip().toStdString();
        if (tap->strip() == MeterTapPlugin::masterStrip)
            strip = domain::ProjectState::masterTrackId().toString();
        auto& samples = places[{strip, tap->slot().toStdString(), tap->companion()}];
        samples.resize(std::max(samples.size(), captured.size()), 0.0f);
        for (std::size_t index = 0; index < captured.size(); ++index)
            samples[index] += captured[index];
    }
    return places;
}

std::unique_ptr<MixRender::Measured> MixRender::run(const std::atomic<bool>& cancelled,
                                                    const std::function<void(double)>& progress)
{
    if (slots_ == nullptr || slots_->task == nullptr)
        return {};

    const auto started = nowMs();
    while (slots_->task->runJob() == juce::ThreadPoolJob::jobNeedsRunningAgain)
    {
        if (cancelled.load(std::memory_order_relaxed))
            return {};
        if (progress)
            progress(static_cast<double>(slots_->progress.load(std::memory_order_relaxed)));
    }
    finished_ = true;

    auto measured = std::make_unique<Measured>();
    for (const auto& [key, analyser] : slots_->analysers)
    {
        auto measure = analyser->finish();
        if (key == "master")
            measured->master = std::move(measure);
        else
            measured->tracks[key.toStdString()] = std::move(measure);
    }
    measured->renderSeconds = (nowMs() - started) / 1000.0;
    return measured;
}

} // namespace daw::engine
