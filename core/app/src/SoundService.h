// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "ProcessOutput.h"
#include "daw/domain/Value.h"
#include "daw/ui/model/SoundHost.h"

#include <juce_core/juce_core.h>
#include <juce_data_structures/juce_data_structures.h>
#include <juce_events/juce_events.h>

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace daw::engine
{
class ContentStore;
}

namespace daw::app
{

// The service of sounds: `daw-services sons`, one process per « Remplacer ce son » card
// that opens with the row, ended when it closes. The model loads once and stays while the card is open; one
// JSON object a line on a local socket, as the notes (NotesService); the answers come on the message thread.
//
// The real model runs with the Python its folder names (`sons.dossier`, a machine setting, a folder with
// sons.json, never the repository nor the installer); a check runs the fake one with the services' Python.
// Each sound is kept on the machine by the digest of its key: the signature the service gives
// once it has checked the weights (their sha256, the LoRA, its strength, the steps, the guidance, the margin,
// the threads, the code), the phrase, the seed, the seconds. 1 GB at most, the least lately heard goes first;
// never in the project, which keeps its own copy of a sound once it is kept.
class SoundService final : public ui::SoundHost, private juce::Thread, private juce::Timer
{
public:
    struct Wiring
    {
        juce::File services; // the folder holding pyproject.toml
        juce::File cache;    // %LOCALAPPDATA%\DAW IA\sons; a check's, beside its folder
        std::string fake;    // "fake": the CI's model, whatever the setting says; empty: the real one
        double fakeDelaySeconds{0.0};
        juce::File folder; // --sons-dossier: the model's folder, whatever the setting says (a check)
        std::function<juce::PropertiesFile*()> settings; // the machine's
        std::function<bool()> light;                     // the display's mode, léger
        std::function<engine::ContentStore*()> store;
        // The rented GPU: the RunPod key Proof holds (RunPodKey) and
        // the endpoint a pasted line named (the setting sons.point).
        std::function<juce::String()> remoteKey;
        std::function<juce::String()> remotePoint;
    };

    static constexpr std::int64_t cacheBytes = std::int64_t{1} << 30;

    explicit SoundService(Wiring wiring);
    ~SoundService() override;

    [[nodiscard]] static juce::File defaultCache();

    // The real model's folder (sons.json), a setting of this machine: none yet, Fichier > Génération asks for
    // it the first time the setting is turned on.
    [[nodiscard]] bool needsFolder() const { return wiring_.fake.empty() && folder() == juce::File{}; }
    void setFolder(const juce::File& chosen);

    [[nodiscard]] bool enabled() const override;
    void setEnabled(bool on) override;
    // No model here (the installed application): enabled only on the rented GPU, with
    // no fall back to this machine; the setting is left as it is: another Proof of
    // this machine may have the model.
    void withhold() { offered_ = false; }
    [[nodiscard]] std::string refusal() const override;
    void open() override;
    void close() override;
    [[nodiscard]] Stage stage() const override { return stage_.load(); }
    [[nodiscard]] std::string status() const override;
    std::uint64_t ask(const std::string& phrase, int seconds, int seed, Arrived arrived) override;
    void cancel(std::uint64_t asked) override;
    [[nodiscard]] std::optional<double> doneOf(std::uint64_t asked) const override;
    [[nodiscard]] int firstSeed(const std::string& phrase) const override;
    void setFirstSeed(const std::string& phrase, int seed) override;
    [[nodiscard]] std::optional<domain::BlobRef> provenance(const Sound& sound) override;

    // The rented GPU: offered when a key and an endpoint are there; chosen by the person once (sons.distant,
    // a setting of the machine), none before the first-send box answered; this card on it until it falls
    // back.
    [[nodiscard]] bool remoteOffered() const override;
    [[nodiscard]] std::optional<bool> remoteChosen() const override;
    void chooseRemote(bool remote) override;
    [[nodiscard]] bool remoteNow() const override;
    [[nodiscard]] bool remoteOnly() const override { return !offered_; }
    // The jobs sent to the rented GPU this month (sons.distant.mois, a setting of the machine), 200 at most.
    [[nodiscard]] int remoteUsed() const;
    // Why this card went back to the CPU, in French; empty while it is on the GPU or never was.
    [[nodiscard]] std::string fellBack() const;
    // A check only (--verify-sons): the fake endpoint of this machine (daw_services.sons.faux_point) in place
    // of RunPod, with its own dummy key and endpoint, never a real key; empty: RunPod again.
    void checkWith(const juce::String& base) { checkBase_ = base; }
    // A check only: this month's jobs, as if sent (the cap of 200).
    void checkUsed(int jobs);

    // For a check: the sounds rendered by the service (not from the cache), whether a process is there.
    [[nodiscard]] std::size_t rendered() const noexcept { return rendered_.load(); }
    [[nodiscard]] std::size_t renderedRemotely() const noexcept { return renderedRemotely_.load(); }
    [[nodiscard]] bool fake() const noexcept { return !wiring_.fake.empty(); }
    [[nodiscard]] bool processRunning() const;

private:
    struct Request
    {
        std::string phrase;
        int seconds{0};
        int seed{0};
        Arrived arrived;
        bool sent{false};
        double done{-1.0}; // the share of its steps the model said, -1 before the first
    };

    void run() override;
    // The process on this machine; the requests already asked stay, sent again once the weights are checked.
    void openLocal();
    [[nodiscard]] std::string localRefusal() const; // why this machine cannot render a sound itself
    // The rented GPU: a wake (an empty job, whose answer names the recipe), then each sound not cached asked
    // with the next seeds of its phrase, four a job, on a thread of its own. Any failure falls back.
    void openRemote();
    void remoteLoop(const juce::String& key, const juce::String& base);
    void fallBack(std::string why);
    // On the message thread: this machine's model, said after `why`; or, with none, `why` to each sound
    // asked.
    void localAfter(std::string why);
    [[nodiscard]] juce::String pointOf() const;
    [[nodiscard]] juce::String remoteKeyOf() const;
    // The card closed: the model stays loaded keptLoadedMs, or
    // until the machine runs short of memory; closeNow() lets it go.
    void timerCallback() override;
    void closeNow();
    void handleLine(const juce::String& line);
    void send(const std::string& line);
    // A request, from the cache or sent to the service; on disk_, the files read without mutex_.
    void dispatch(std::uint64_t id);
    void arrive(std::uint64_t id, domain::Result<Sound> result);
    void setStage(Stage stage, std::string why);
    [[nodiscard]] std::string keyOf(const std::string& phrase, int seconds, int seed) const;
    [[nodiscard]] std::optional<Sound> cached(const std::string& key) const;
    [[nodiscard]] domain::Result<Sound>
    measured(const std::string& key, const Request& request, double seconds);
    void prune() const;
    [[nodiscard]] juce::File folder() const;
    [[nodiscard]] juce::File python() const;
    void notify();

    const Wiring wiring_;
    juce::String checkBase_; // set on the message thread while no card is open
    std::shared_ptr<std::atomic<bool>> alive_;
    bool offered_{true};
    std::atomic<Stage> stage_{Stage::closed};
    std::atomic<std::size_t> rendered_{0};
    std::atomic<std::size_t> renderedRemotely_{0};
    std::atomic<int> megabytes_{0};

    mutable std::mutex mutex_; // guards everything below
    std::string why_;
    std::string signature_;
    domain::Value recipe_; // what the service says it renders with, for the provenance
    std::uint64_t nextId_{1};
    std::map<std::uint64_t, Request> requests_;
    std::unique_ptr<juce::StreamingSocket> listener_;
    std::unique_ptr<juce::StreamingSocket> connection_;
    std::unique_ptr<juce::ChildProcess> process_;
    std::unique_ptr<ProcessOutput> output_; // what it says: let go of after it is killed
    std::uint32_t processId_{0};
    std::vector<std::string> unsent_;
    double openedMs_{0.0};
    double keptSinceMs_{-1.0};          // the card closed then, the model still loaded
    std::map<std::string, int> suites_; // where each phrase's last batch began, read once from suites.json
    bool remoteNow_{false};             // this card asks the rented GPU
    bool remoteStop_{false};
    std::string fellBack_;
    std::string gpu_;                       // the card the endpoint took, for the provenance
    int used_{0};                           // the jobs of this month, sent
    std::deque<std::uint64_t> remoteQueue_; // requests for the endpoint, oldest first
    std::condition_variable remoteWake_;    // with mutex_
    std::thread remote_;

    // The cache's files read and written off the message thread (one replaceWithText of
    // suites.json held it 1.2 s). Last, so it goes first: its jobs use what is above.
    juce::ThreadPool disk_{1};
};

} // namespace daw::app
