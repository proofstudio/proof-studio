// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "CopilotBridge.h"
#include "MixComparison.h"
#include "daw/domain/command/CommandBus.h"
#include "daw/domain/copilot/Usage.h"
#include "daw/domain/mix/Decision.h"
#include "daw/domain/project/ProjectState.h"
#include "daw/engine/ContentStore.h"
#include "daw/engine/MixRender.h"
#include "daw/engine/PluginCatalogue.h"
#include "daw/engine/RenderCopy.h"
#include "daw/ui/model/DirectionHost.h"
#include "daw/ui/model/MixHost.h"
#include "daw/ui/model/TransportClock.h"

#include <tracktion_engine/tracktion_engine.h>

#include <atomic>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <tuple>
#include <vector>

namespace daw::app
{

// The mix by the AI, in the application: measure, decide, guard,
// verify, show; nothing written until accepted, then one group by the copilot.
//
//   measure   MixRender on a copy of the Edit, on a thread of its own; reused
//             while nothing that sounds has changed (the project without its
//             transport: a view gesture or a play never measures again)
//   decide    the model through the copilot when its process is there; the
//             rules otherwise, or when the model fails — said in the status
//   guard     mix::check; a model is shown what was refused, once; what is
//             still refused is left out
//   verify    the proposal rendered on another copy: the master's true peak,
//             trimmed under -1 dBTP if needed, and the « after » to listen to
//
// Every step after the copy runs off the message thread; the interface stays
// usable, playback included.
class MixSession final : public ui::MixHost, private juce::Timer
{
public:
    struct Wiring
    {
        domain::CommandBus& bus;
        const domain::ProjectState& state;
        tracktion::Edit& edit;
        engine::PluginCatalogue* catalogue{nullptr};
        engine::ContentStore* store{nullptr};
        CopilotBridge* copilot{nullptr};
        const ui::TransportClock* clock{nullptr};
        juce::AudioDeviceManager* device{nullptr};

        // The direction by references: the mix's target comes from the
        // project's direction, and « Référence… » adds to it. Asked for when
        // needed, built after this session.
        std::function<ui::DirectionHost*()> direction;
    };

    explicit MixSession(Wiring wiring);
    ~MixSession() override;

    MixSession(const MixSession&) = delete;
    MixSession& operator=(const MixSession&) = delete;
    MixSession(MixSession&&) = delete;
    MixSession& operator=(MixSession&&) = delete;

    // --- ui::MixHost
    [[nodiscard]] Stage stage() const override { return stage_; }
    [[nodiscard]] double progress() const override { return progress_.load(); }
    [[nodiscard]] std::string status() const override { return status_; }
    void start() override;
    [[nodiscard]] bool remote() const override;
    void cancel() override;
    [[nodiscard]] const domain::mix::Proposal* proposal() const override;
    [[nodiscard]] const domain::mix::Brief* brief() const override;
    [[nodiscard]] const domain::ProjectState* proposedState() const override { return proposedState_.get(); }
    [[nodiscard]] std::vector<float> proposedSound(const ui::FluxHost::Place& place) const override;
    [[nodiscard]] std::string masterSentence() const override { return masterSentence_; }
    [[nodiscard]] std::vector<std::string> sentencesOf(const domain::BlobRef& context) const override;
    void refuseTrack(domain::TrackId track, bool refused) override;
    [[nodiscard]] bool isRefused(domain::TrackId track) const override;
    [[nodiscard]] int decisions() const override { return decisions_; }
    void accept() override;
    void reject() override;
    void listen(bool after) override;
    void stopListening() override;
    [[nodiscard]] bool listening() const override { return comparison_ != nullptr && comparison_->playing(); }
    [[nodiscard]] bool listeningAfter() const override;
    [[nodiscard]] domain::mix::Axes axes() const override { return axes_; }
    void setAxes(domain::mix::Axes axes) override;
    // The direction changed: a proposal on screen is decided again, towards it.
    void directionChanged();

    void setReference(const std::string& path) override;
    void clearReference() override;
    [[nodiscard]] std::string reference() const override;
    void setReferenceAmount(double amount) override;
    [[nodiscard]] double referenceAmount() const override { return wiring_.state.direction().amount; }

    // --- what the verification and the copilot read
    [[nodiscard]] const engine::MixRender::Measured* before() const { return before_.get(); }
    [[nodiscard]] const engine::MixRender::Measured* after() const { return after_.get(); }
    [[nodiscard]] std::optional<double> masterTrimDb() const { return masterTrim_; }
    [[nodiscard]] const std::optional<domain::mix::Mastering>& mastering() const { return mastering_; }
    // The loudness of the proposed mix before the master's limiter, LUFS.
    [[nodiscard]] double mixedLufs() const { return mixedLufs_; }

    [[nodiscard]] double measureSeconds() const { return measureSeconds_; }
    [[nodiscard]] double prepareMs() const { return prepareMs_; }
    [[nodiscard]] bool measureReused() const { return measureReused_; }
    [[nodiscard]] const std::vector<domain::mix::Refusal>& refused() const { return refusals_; }
    [[nodiscard]] const domain::copilot::Usage& usage() const { return usage_; }
    [[nodiscard]] MixComparison* comparison() { return comparison_.get(); }

    // The rules only, never the model: what --verify-mix runs, without a key.
    void setUseModel(bool use) { useModel_ = use; }

    // For the mix's bench (--mix-file): the inserts measured too,
    // what the model refused at the first round, and the masters rendered.
    void setMeasureInserts(bool measure) { measureInserts_ = measure; }
    [[nodiscard]] const std::vector<domain::mix::Refusal>& firstRefused() const { return firstRefusals_; }
    [[nodiscard]] const juce::File& beforeFile() const { return beforeFile_; }
    [[nodiscard]] const juce::File& afterFile() const { return afterFile_; }

    // For the copilot's mix.start: starts, and says what it does.
    [[nodiscard]] domain::Value startFromCopilot(const domain::Value& arguments);

    // The mix decided by the AI of the terminal, through the MCP door. Measuring is still not
    // deciding: the AI reads the brief, numbers only, and its settings pass the same guards, the same trial
    // and the same « Garder » as any proposal. Each answers at once; the server asks again until it is done.
    //   mix.measure  {punch, focus, width}: {"ready": true, "brief"}, or false while it is measured. Past
    //                modelStripLimit the rules mix, and the answer says so ("byRules").
    //   mix.propose  {who, changes}: what the guards refuse comes back once, nothing tried; the second
    //                proposal is tried without what they still refuse.
    //   mix.progress {}: where the measure or the trial stands.
    [[nodiscard]] domain::Result<domain::Value> fromDoor(const std::string& method,
                                                         const domain::Value& arguments);

    // « Lire le morceau »: the song measured in the background, on a thread of its own
    // below normal and with no worker of the audio's pool (tracktion-rendu-fils.patch); never while a mix is
    // under way, and « Mixer » reuses what it measured. `measured` is told on the message thread once
    // before() is this project's. The person's plugins are measured too, their hosts started first.
    // True when nothing is left to do for the song as it is: measured,
    // started, or a render that failed for this very state.
    bool measureQuietly(std::function<void()> measured);
    void stopQuietMeasure();
    [[nodiscard]] bool measuringQuietly() const noexcept
    {
        return quiet_ != nullptr || quietHosts_ != nullptr;
    }
    // The measure of the song as it is now, for song.read; nothing when it changed since.
    [[nodiscard]] std::optional<domain::copilot::SongSound> songSound() const;
    // Whether before() was measured on the song as it is now.
    [[nodiscard]] bool measuredNow() const { return before_ != nullptr && measuredKey_ == keyOf(); }
    [[nodiscard]] bool busy() const noexcept
    {
        return stage_ == Stage::measuring || stage_ == Stage::deciding || stage_ == Stage::verifying;
    }

private:
    void timerCallback() override;
    void setStage(Stage stage, std::string status);
    [[nodiscard]] std::string keyOf() const;

    void measure();
    void decide();
    void decideWithModel(int round, domain::Value previous, domain::Value refusals);
    void decided(domain::mix::Proposal proposal);
    void verify();
    void clearProposal();

    // Runs `work` on a thread; `then` on the message thread if the session is
    // still there and was not cancelled meanwhile.
    //
    // The message thread never waits for a worker that is still running: a
    // render being set up asks the message thread for things, and waiting
    // for it there was a deadlock (found by --verify-mix, at a cancel). A
    // worker is joined once it has said it is done; a cancelled render is
    // kept alive by its worker until then.
    void offThread(std::function<void()> work, std::function<void()> then);
    // The end of the dry run: the master's limiter tried on the file, then the proposal said ready.
    void proposalMeasured(std::shared_ptr<domain::ProjectState> state);
    void proposalReady(std::shared_ptr<domain::ProjectState> state, double mixedLufs);
    [[nodiscard]] std::optional<double> referenceLoudness() const;
    void reap();

    void takeAxes(const domain::Value& arguments);
    [[nodiscard]] domain::Result<domain::Value> measureForDoor(const domain::Value& arguments);
    [[nodiscard]] domain::Result<domain::Value> proposeFromDoor(const domain::Value& arguments);
    [[nodiscard]] std::string othersProposal() const;
    [[nodiscard]] domain::mix::Axes effectiveAxes() const;
    [[nodiscard]] domain::mix::Target target() const;

    Wiring wiring_;
    Stage stage_{Stage::idle};
    std::string status_;
    std::atomic<double> progress_{0.0};
    std::atomic<bool> cancelled_{false};
    std::shared_ptr<std::atomic<bool>> alive_{std::make_shared<std::atomic<bool>>(true)};
    struct Worker
    {
        std::unique_ptr<engine::RenderThread> thread;
        std::shared_ptr<std::atomic<bool>> done;
        std::unique_ptr<engine::MixRender> retired; // a cancelled render, freed once done
    };
    std::vector<Worker> workers_;
    std::uint64_t generation_{0};
    int decisions_{0};

    // The hosts of the copy's plugins, started before it: the copy is made once they answered.
    std::unique_ptr<engine::CopyHosts> hosts_;
    void whenHostsAnswered(std::function<void()> then);
    [[nodiscard]] bool liveStarting() const;
    std::function<void()> afterLive_; // what waits for the project's own plugins to be in the Edit
    void measureCopy();
    void verifyCopy();

    std::unique_ptr<engine::MixRender> render_;
    // The background measure: its render, its own stop and its own count, apart from the
    // mix's stage_ and generation_.
    std::unique_ptr<engine::CopyHosts> quietHosts_;
    std::unique_ptr<engine::MixRender> quiet_;
    std::string quietFailedKey_;
    void quietRender(const std::string& key, std::function<void()> measured);
    std::shared_ptr<std::atomic<bool>> quietStop_;
    std::shared_ptr<std::atomic<bool>> quietDone_;
    std::uint64_t quietGeneration_{0};
    std::unique_ptr<engine::MixRender::Measured> before_;
    std::unique_ptr<engine::MixRender::Measured> after_;
    juce::File beforeFile_;
    juce::File afterFile_;
    std::string measuredKey_;
    double measureSeconds_{0.0};
    double prepareMs_{0.0};
    bool measureReused_{false};

    std::unique_ptr<domain::mix::Brief> brief_;
    std::unique_ptr<domain::mix::Proposal> proposal_;
    // The proposal in the flux: the state it reaches, and its sound per
    // place, captured on the copy.
    std::shared_ptr<domain::ProjectState> proposedState_;
    std::map<std::tuple<std::string, std::string, bool>, std::vector<float>> proposedFlux_;
    std::vector<domain::mix::Refusal> refusals_;
    std::vector<domain::mix::Refusal> firstRefusals_;
    std::set<std::string> refusedTracks_;
    std::optional<double> masterTrim_;
    std::string masterSentence_;
    // The limiter the kept mix puts on the master, tried on the rendered file.
    std::optional<domain::mix::Mastering> mastering_;
    domain::PluginId limiterId_;
    double mixedLufs_{0.0};
    domain::copilot::Usage usage_;
    std::string decisionNote_;

    domain::mix::Axes axes_;
    bool useModel_{true};
    bool measureInserts_{false};
    // The measure under way is the door's: it ends there, nothing is decided until the AI proposes.
    bool doorMeasuring_{false};
    bool doorCorrected_{false}; // the refusals of this brief were already shown to the AI, once
    std::string doorWho_;       // who decided the proposal on the screen; empty: Proof

    std::unique_ptr<MixComparison> comparison_;
    // « Avant » (false) or « Après » (true) asked before the two files were aligned and loaded.
    std::optional<bool> wanted_;
};

} // namespace daw::app
