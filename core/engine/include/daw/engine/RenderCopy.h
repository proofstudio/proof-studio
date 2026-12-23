// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "daw/domain/project/ProjectState.h"

#include <tracktion_engine/tracktion_engine.h>

#include <functional>
#include <memory>
#include <utility>
#include <vector>

namespace daw::engine
{

class PluginCatalogue;
class ContentStore;
class ProjectProjector;

// A copy of the Edit that plays, to render without touching it (the mix's measure, the
// export): its tree, the plugins' states flushed into it first, so the copy sounds as the session does now,
// and a projector of its own over a copy of the state — the proposed one when given —, as the song plays from
// its start, stopped, without its loop. The person keeps playing and editing the project: what was copied
// stays as it was.
//
// Built and destroyed on the message thread (Tracktion loads and unloads plugins there); its isolated
// plugins' hosts are started side by side first. A render task made from it runs on any other thread.
class RenderCopy
{
public:
    // `hostsStarted`: a CopyHosts has already started the hosts of `live`'s plugins; they are
    // taken as they are, none is started again.
    [[nodiscard]] static std::unique_ptr<RenderCopy> make(tracktion::Edit& live,
                                                          const domain::ProjectState& state,
                                                          PluginCatalogue* catalogue,
                                                          ContentStore* store,
                                                          bool samplesElsewhere = false,
                                                          bool hostsStarted = false);
    ~RenderCopy();

    // With `samplesElsewhere` (the export), a sample edit not rendered yet renders off the message thread
    // (ProjectProjector::renderSamplesElsewhere); whoever renders the copy waits for them, then reconciles it
    // (message thread). Without (the mix's measure), they render in place, while the copy is made.
    [[nodiscard]] bool samplesRendering() const;
    void reconcile();

    RenderCopy(const RenderCopy&) = delete;
    RenderCopy& operator=(const RenderCopy&) = delete;

    [[nodiscard]] tracktion::Edit& edit() noexcept { return *edit_; }
    [[nodiscard]] const domain::ProjectState& state() const noexcept { return *state_; }

private:
    RenderCopy() = default;

    std::unique_ptr<tracktion::Edit> edit_;
    std::unique_ptr<domain::ProjectState> state_;
    std::unique_ptr<ProjectProjector> projector_;
};

// A plugin of the project whose host still starts alone (the opening): not in the Edit
// yet, so a copy made now would be rendered without it, and say nothing.
[[nodiscard]] bool pluginsStarting(const domain::ProjectState& state);

// The hosts of the isolated plugins a render copy of `live` will hold, started before it:
// each alone, on a thread of its own, the message thread never waiting. `ready`
// is called on the message thread once every host answered or failed; a copy made then with `hostsStarted`
// takes them at once (thirty plugins held the screen 11.3 s while RenderCopy::make waited for them).
// Destroyed before `ready`, the hosts not answered yet are let go. Message thread.
class CopyHosts final : private juce::ChangeListener
{
public:
    CopyHosts(tracktion::Edit& live, std::function<void()> ready);
    ~CopyHosts() override;

    [[nodiscard]] int total() const noexcept { return total_; }
    [[nodiscard]] int answered() const noexcept { return total_ - static_cast<int>(waiting_.size()); }

    CopyHosts(const CopyHosts&) = delete;
    CopyHosts& operator=(const CopyHosts&) = delete;

private:
    void changeListenerCallback(juce::ChangeBroadcaster*) override;
    void look();

    std::vector<std::pair<juce::String, juce::PluginDescription>> waiting_; // token, plugin
    int total_{0};
    std::function<void()> ready_;
    bool told_{false};
    std::shared_ptr<bool> alive_{std::make_shared<bool>(true)};
};

} // namespace daw::engine
