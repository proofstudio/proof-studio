// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "daw/domain/Tr.h"
#include "daw/domain/command/CommandBus.h"
#include "daw/domain/direction/Direction.h"
#include "daw/domain/project/ProjectState.h"
#include "daw/engine/SampleIndex.h"
#include "daw/ui/model/KitHost.h"
#include "daw/ui/model/SampleHost.h"

#include <juce_events/juce_events.h>

#include <atomic>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace daw::app
{

// The kit in the application: the index built on a thread of its own
// from the browser's folders, the kit chosen on the message thread (rules,
// in microseconds), the preview mixed in memory and played by the browser's
// preview, the kit laid down in one group.
class KitSession final : public ui::KitHost, private juce::Timer
{
public:
    KitSession(domain::CommandBus& bus,
               const domain::ProjectState& state,
               ui::SampleHost& samples,
               juce::File indexStore);
    ~KitSession() override;

    KitSession(const KitSession&) = delete;
    KitSession& operator=(const KitSession&) = delete;
    KitSession(KitSession&&) = delete;
    KitSession& operator=(KitSession&&) = delete;

    [[nodiscard]] Stage stage() const override { return stage_; }
    [[nodiscard]] double progress() const override { return progress_.load(); }
    [[nodiscard]] std::string status() const override { return status_; }

    [[nodiscard]] std::pair<std::size_t, std::size_t> indexCount() const override
    {
        return {indexDone_.load(), indexTotal_.load()};
    }

    void index() override;
    void cancel() override;

    // The same, unasked and behind the work: half the threads, below the
    // normal priority. `afterMs` lets the window settle first; nothing without a folder.
    void indexInBackground(int afterMs = 0);
    [[nodiscard]] std::size_t librarySize() const override { return library_.size(); }
    // The samples indexed, as the kit chooses from them (the front door's base).
    [[nodiscard]] const std::vector<domain::kit::Sample>& library() const override { return library_; }

    [[nodiscard]] domain::kit::Axes directionAxes() const override;
    // The axes a direction asks of a kit; directionAxes() is the project's.
    [[nodiscard]] static domain::kit::Axes axesOf(const domain::direction::Combined& combined);
    void choose(const domain::kit::Axes& axes) override;
    [[nodiscard]] const domain::kit::Kit* kit() const override { return kit_ ? &*kit_ : nullptr; }

    void preview() override;
    void listenTo(std::size_t pick) override;
    void stop() override;
    bool pose() override;
    void startFromKit(bool on) override;
    [[nodiscard]] bool startsFromKit() const override { return fromKit_; }

    // What the last index cost, for the verification.
    [[nodiscard]] const engine::SampleIndex::Built* lastBuild() const { return built_.get(); }
    // The file the preview plays, mixed.
    [[nodiscard]] const juce::File& previewFile() const noexcept { return previewFile_; }

private:
    void timerCallback() override;
    void setStage(Stage stage, std::string status);
    void join();

    domain::CommandBus& bus_;
    const domain::ProjectState& state_;
    ui::SampleHost& samples_;
    engine::SampleIndex index_;

    Stage stage_{Stage::idle};
    std::string status_{tr("Aucun index de tes samples.")};
    std::atomic<double> progress_{0.0};
    std::atomic<std::size_t> indexDone_{0};
    std::atomic<std::size_t> indexTotal_{0};
    bool background_{false};
    int ticksSinceListing_{0};
    std::atomic<bool> cancelled_{false};
    std::thread worker_;
    std::shared_ptr<std::atomic<bool>> alive_ = std::make_shared<std::atomic<bool>>(true);

    std::unique_ptr<engine::SampleIndex::Built> built_;
    std::vector<domain::kit::Sample> library_;
    std::optional<domain::kit::Kit> kit_;
    bool fromKit_{false};
    juce::File previewFile_;
};

} // namespace daw::app
