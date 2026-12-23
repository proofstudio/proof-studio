// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/engine/RenderCopy.h"

#include "daw/domain/project/InternalEffects.h"
#include "daw/engine/Isolation.h"
#include "daw/engine/ProjectProjector.h"
#include "daw/engine/SampledInstrument.h"

#include <algorithm>

namespace daw::engine
{
namespace
{

// The isolated plugins' descriptions, one per instance in the Edit: what a copy of it creates.
std::vector<juce::PluginDescription> hostedIn(tracktion::Edit& live)
{
    std::vector<juce::PluginDescription> hosted;
    for (auto* plugin : tracktion::getAllPlugins(live, false))
        if (auto* external = dynamic_cast<tracktion::ExternalPlugin*>(plugin); external != nullptr)
            if (auto* instance = external->getAudioPluginInstance(); instance != nullptr)
                hosted.push_back(instance->getPluginDescription());
    return hosted;
}

} // namespace

bool pluginsStarting(const domain::ProjectState& state)
{
    const auto starting = [](const domain::Track& strip)
    {
        return std::any_of(strip.plugins.begin(),
                           strip.plugins.end(),
                           [](const domain::PluginInstance& plugin)
                           {
                               // An instrument of Proof whose samples still load is not
                               // there either: a copy rendered now would be silent where it plays.
                               const auto* instrument =
                                   domain::isInternalInstrument(plugin)
                                       ? domain::findInternalInstrument(plugin.ref.identifier)
                                       : nullptr;
                               if (instrument != nullptr)
                                   return instruments::state(juce::String{std::string{instrument->folder}}) ==
                                          instruments::State::loading;
                               return isolation::startingAlone(juce::String(plugin.id.toString()));
                           });
    };
    return std::any_of(state.tracks().begin(), state.tracks().end(), starting) ||
           std::any_of(state.buses().begin(), state.buses().end(), starting) || starting(state.master());
}

CopyHosts::CopyHosts(tracktion::Edit& live, std::function<void()> ready)
    : ready_{std::move(ready)}
{
    const auto prefix = "copie:" + juce::Uuid{}.toString() + ":";
    for (const auto& description : hostedIn(live))
    {
        const auto token = prefix + juce::String(total_);
        // false: not hosted (internal, not a VST3 or a CLAP, isolation off): the copy makes it as before.
        if (isolation::startAlone(token, description))
        {
            waiting_.emplace_back(token, description);
            ++total_;
        }
    }
    isolation::changes().addChangeListener(this);
    // None to wait for, or all answered before this line: told on the next message, never inside the
    // constructor.
    juce::MessageManager::callAsync(
        [alive = alive_, this]
        {
            if (*alive)
                look();
        });
}

CopyHosts::~CopyHosts()
{
    *alive_ = false;
    isolation::changes().removeChangeListener(this);
    for (const auto& [token, description] : waiting_)
        isolation::dropAlone(token);
}

void CopyHosts::changeListenerCallback(juce::ChangeBroadcaster*)
{
    look();
}

void CopyHosts::look()
{
    if (told_)
        return;
    // A second startAlone on a host that answered puts it where the copy's creation takes it without waiting,
    // and says false; true while it still starts.
    waiting_.erase(std::remove_if(waiting_.begin(),
                                  waiting_.end(),
                                  [](const auto& entry)
                                  { return !isolation::startAlone(entry.first, entry.second); }),
                   waiting_.end());
    if (!waiting_.empty())
        return;
    told_ = true;
    if (ready_)
        ready_();
}

std::unique_ptr<RenderCopy> RenderCopy::make(tracktion::Edit& live,
                                             const domain::ProjectState& state,
                                             PluginCatalogue* catalogue,
                                             ContentStore* store,
                                             bool samplesElsewhere,
                                             bool hostsStarted)
{
    std::unique_ptr<RenderCopy> copy{new RenderCopy};

    // The copy sounds as the session does now: plugin states are flushed into
    // the tree first, including what a plugin holds between two captures.
    live.flushState();

    // Tracktion creates the copy's plugins as it loads it, one host after the
    // other: their hosts are started first, side by side, unless a
    // CopyHosts did it already.
    const auto hosted = hostedIn(live);
    if (hosted.size() > 1 && !hostsStarted)
        isolation::startAhead(hosted);

    tracktion::Edit::Options options{live.engine,
                                     live.state.createCopy(),
                                     tracktion::ProjectItemID::createNewID(tracktion::ProjectID{}),
                                     tracktion::Edit::forRendering};
    options.numUndoLevelsToStore = 0;
    options.numAudioTracks = 0;
    copy->edit_ = tracktion::Edit::createEdit(std::move(options));
    if (copy->edit_ == nullptr)
    {
        isolation::dropAhead();
        return {};
    }

    // Always the song, as it is laid out on the timeline: the beatmaker
    // opens in pattern mode, where the session plays the pattern alone and
    // the Edit is as long as nothing. Stopped, not looping, from the start.
    copy->state_ = std::make_unique<domain::ProjectState>(state);
    auto& copied = *copy->state_;
    static_cast<void>(copied.setPlaying(false));
    static_cast<void>(copied.setPlayMode(domain::PlayMode::song, domain::PatternId{}));
    if (copied.transport().looping)
        static_cast<void>(
            copied.setLoop(false, copied.transport().loopStartBeats, copied.transport().loopEndBeats));
    static_cast<void>(copied.setPositionBeats(0.0));
    copy->projector_ = std::make_unique<ProjectProjector>(*copy->edit_, copied, catalogue, store);
    if (samplesElsewhere)
        copy->projector_->renderSamplesElsewhere(false);
    copy->projector_->reconcile();
    return copy;
}

bool RenderCopy::samplesRendering() const
{
    return projector_->samplesRendering();
}

void RenderCopy::reconcile()
{
    projector_->reconcile();
}

RenderCopy::~RenderCopy()
{
    projector_.reset();
    edit_.reset();
}

} // namespace daw::engine
