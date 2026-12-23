// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "ChantProcess.h"
#include "SampleLibrary.h"
#include "StemSeparation.h"
#include "daw/domain/Value.h"
#include "daw/domain/command/BusObserver.h"
#include "daw/domain/command/CommandBus.h"
#include "daw/domain/project/ProjectState.h"
#include "daw/engine/ContentStore.h"
#include "daw/ui/model/StemHost.h"

#include <atomic>
#include <cstdint>
#include <functional>
#include <future>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <thread>

namespace daw::app
{

// The application's answer to StemHost: a separation of an audio clip
// of the project, from its bytes in the content store to its stems laid on
// their tracks.
//
//   1. the clip's sample, copied out of the store under its own extension,
//      is handed to a StemSeparation (another process; cached);
//   2. its four stems enter the store like any sample (by digest, never by
//      value in the journal);
//   3. domain::stems::commandsFor lays them, the clip removed, in one group.
//
// The project can move during the minutes a separation takes: the clip is
// looked for again when the stems arrive, and a clip that is gone leaves the
// stems unlaid, said so.
class StemSession final : public ui::StemHost, private domain::BusObserver
{
public:
    struct Wiring
    {
        domain::CommandBus& bus;
        const domain::ProjectState& state;
        std::function<engine::ContentStore*()> store;
        SampleLibrary& samples;
        juce::File services;         // the folder holding pyproject.toml
        juce::File cache;            // %LOCALAPPDATA%\DAW IA\stems
        std::string fake;            // "fake": the band filters, for a verification without a model
        std::function<bool()> light; // the machine in léger: every separation by the fast model
        std::string singer; // a check's: "fake" the CI's singer, "soulx" the folder's, "distant" the endpoint
        std::function<juce::File()> singerFolder; // the real singer's folder (chant.json), the machine's
        std::function<bool()> sings;              // the machine's setting chant.on
        // The RunPod key held now (RunPodKey), asked on the message thread: one pasted in the
        // séance sings without a relaunch. Empty: every phrase a draft here.
        std::function<juce::String()> remoteKey;
        // The endpoint's identifier of the machine's settings (chant.point), when no chant.json
        // names one.
        std::function<juce::String()> remotePoint;
        // The research models (modeles.recherche): HTDemucs and ADTOF only on the person's yes;
        // empty while never asked. A check answers yes and never asks.
        std::function<std::optional<bool>()> research;
        // The box that asks, its answer kept on the machine, then the call given again.
        std::function<void(std::function<void()> then)> askResearch;
    };

    explicit StemSession(Wiring wiring);
    ~StemSession() override;

    StemSession(const StemSession&) = delete;
    StemSession& operator=(const StemSession&) = delete;
    StemSession(StemSession&&) = delete;
    StemSession& operator=(StemSession&&) = delete;

    [[nodiscard]] Stage stage() const override;
    [[nodiscard]] double progress() const override;
    [[nodiscard]] std::string status() const override;
    void separate(domain::AudioClipId clip, Quality quality) override;
    void transcribe(domain::AudioClipId clip, domain::transcription::Role role) override;
    // Not while another separation runs: its card says its progress.
    [[nodiscard]] bool laidNotes() const override
    {
        return pending_.has_value() && !laidSaid_.empty() && !sung_ && stage() == Stage::idle;
    }
    void sing(domain::ClipId row, double startBeats) override;
    [[nodiscard]] bool sings() const override
    {
        if (!wiring_.singer.empty()) // a check's singer: on until the check turns it off
            return !offForTest_;
        return wiring_.sings && wiring_.sings();
    }
    // --verify-chant plays the setting turned off without writing it (a check may lack --layout).
    void turnOffForTest() { offForTest_ = true; }
    [[nodiscard]] bool laidSong() const override
    {
        return pending_.has_value() && sung_ && stage() == Stage::idle;
    }
    [[nodiscard]] std::string laidGroup() const override { return pending_.value_or(std::string{}); }
    [[nodiscard]] bool singsRemotely() const override;
    // For a check: the CI's singer (--chant-modele fake), a sine in a few seconds.
    [[nodiscard]] bool fakeSinger() const noexcept { return wiring_.singer == "fake"; }
    // For a check: the singer here kept loaded between two phrases.
    [[nodiscard]] bool singerKept() const { return chant_ != nullptr && chant_->running(); }
    // For a check: how many phrases the singer here said it stopped (« cancelled »), not Proof's own release.
    [[nodiscard]] int cancelsHeard() const noexcept { return cancelsHeard_.load(); }
    [[nodiscard]] bool laidRemotely() const override { return laidSong() && laidRemote_; }
    // For a check only: the separation's process killed (StemSeparation).
    void killForTest();
    // For scripts/verify-quit.ps1 only: the next import waits, before its
    // first file, until the session is destroyed or `milliseconds` pass.
    void holdImportForTest(int milliseconds) { importHoldMs_ = milliseconds; }
    void cancel() override;
    // Undone by Ctrl+Z, the stems are no longer there to keep or refuse; a
    // Ctrl+Y brings them back kept.
    [[nodiscard]] bool laid() const override { return pending_.has_value(); }
    // The channels laid and not kept yet: what the arrangement and the key of the song leave out.
    [[nodiscard]] std::vector<domain::TrackId> unkeptTracks() const override
    {
        return pending_.has_value() ? pendingTracks_ : std::vector<domain::TrackId>{};
    }
    void keep() override;
    [[nodiscard]] std::string refuse() override;

    // What the copilot asks (`stems.separate`, {clipId, quality}): started or
    // not, and why.
    [[nodiscard]] domain::Value startFromCopilot(const domain::Value& arguments);

    // The last separation laid, for a verification: its tracks, the model
    // that made it, whether it came from the cache, and the time it took.
    struct Laid
    {
        std::vector<domain::TrackId> tracks;
        std::map<std::string, juce::File> files;
        std::string signature; // "htdemucs-955717e8"
        bool fromCache{false};
        double seconds{0.0};
    };
    [[nodiscard]] const std::optional<Laid>& lastLaid() const noexcept { return laid_; }

    // The default cache folder: %LOCALAPPDATA%\DAW IA\stems.
    [[nodiscard]] static juce::File defaultCache();

private:
    void finished(domain::AudioClipId clip, domain::Result<StemSeparation::Separated> result);
    // The clip's sound as it plays, out of the store, and its cache key; nothing, said, when it cannot be
    // read.
    [[nodiscard]] std::optional<std::pair<juce::File, std::string>> heardOf(domain::AudioClipId clip);
    void layNotes(domain::AudioClipId clip, domain::transcription::Role role, StemSeparation::Notes notes);
    void lay(engine::ContentStore* store,
             domain::AudioClipId clip,
             StemSeparation::Separated separated,
             std::map<std::string, domain::Result<domain::SampleRef>> imported);
    void setFailure(std::string message);
    // The research models allowed: empty while never asked and a box can ask.
    [[nodiscard]] std::optional<bool> research() const;
    // The panel told ten times a second that something moves, until nothing runs (Poll).
    void startPolling();
    // The phrase sung, out of its file: a track of its own and its clip, in one group.
    void laySung(
        double startBeats, const std::string& name, const juce::File& file, std::size_t notes, bool remote);
    // The phrase asked of the endpoint as a job (`body`), followed on singer_; a draft here when RunPod has
    // no machine for it or the network went, if the folder names a singer here (`canDraft`).
    void singRemotely(domain::ClipId row,
                      double startBeats,
                      juce::String body,
                      juce::File output,
                      std::string name,
                      std::size_t count,
                      bool canDraft);
    // The endpoint the singer's folder names (chant.json, distant.point).
    [[nodiscard]] juce::String pointOf() const;
    // The singer folder's chant.json, read once per folder on a thread of its own, from the opening on: D: is
    // a USB disk, its first read held the message thread 529 ms. Waits only for a folder just
    // chosen. shortcut: a chant.json edited while Proof runs is read again at the next launch, or with
    // another folder.
    [[nodiscard]] juce::var described() const;
    void readDescribed() const; // starts the read, if this folder's is not there or under way

    void onUndone(const domain::Receipt& receipt) override;
    // Lyrics kept (note.set_lyrics): the remote singer woken, so that « Chanter » finds it loaded.
    void onExecuted(const domain::Receipt& receipt) override;

    Wiring wiring_;
    std::unique_ptr<StemSeparation> separation_;
    std::string failure_;
    std::optional<Laid> laid_;
    std::optional<std::string> pending_;         // the group of stems not yet kept or refused
    std::vector<domain::TrackId> pendingTracks_; // its channels
    std::string laidSaid_; // « 84 notes · 8 mesures · 12 douteuses laissées », the card of laid notes
    domain::ObserverToken token_{}; // the bus tells of an undo
    bool importing_{false};         // the stems entering the store, off the message thread
    std::uint64_t generation_{0};   // cancel() moves it: a late import is dropped

    // False once this session is gone: the import's answer is then dropped.
    std::shared_ptr<std::atomic<bool>> alive_;
    // The import into the store, joined before the store can go
    // (detached, it wrote into a store destroyed at quit).
    std::thread importer_;
    int importHoldMs_{0};

    // The singer here: one service kept loaded, its phrases told apart by their id (the
    // generation they were asked at, singingId_); cancel() asks it to stop, a late answer is dropped.
    std::unique_ptr<ChantProcess> chant_;
    std::uint64_t singingId_{0};
    bool offForTest_{false};
    std::thread singer_; // the remote one's job, followed
    std::atomic<bool> singingNow_{false};
    std::atomic<int> cancelsHeard_{0};
    bool sung_{false}; // what is laid and pending is a song, not notes nor stems

    // The remote singer: a job on the endpoint, asked and followed on singer_; stopSinging_ tells
    // it to cancel the job. The phase says what the card says: 0 a draft here, 1 the machine waking, 2 sung.
    std::shared_ptr<std::atomic<bool>> stopSinging_;
    std::atomic<int> singingPhase_{0};
    std::atomic<double> singStarted_{0.0};  // juce::Time::getMillisecondCounterHiRes()
    std::atomic<double> singExpected_{0.0}; // seconds, what the ring counts towards
    bool draftNext_{false};                 // the endpoint failed or the network went: the next one a draft
    bool laidRemote_{false};
    mutable juce::String describedFolder_;
    mutable std::shared_future<juce::var> described_;
    std::thread waker_;
    std::atomic<bool> waking_{false};
    juce::int64 wokenAt_{0};

    // Polls the separation for the panel: progress is read on a timer of the
    // message thread, never pushed from the separation's thread.
    struct Poll;
    std::unique_ptr<Poll> poll_;
};

} // namespace daw::app
