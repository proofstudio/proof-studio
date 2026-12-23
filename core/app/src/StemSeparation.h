// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "daw/domain/Result.h"
#include "daw/domain/transcription/Laying.h"

#include <juce_core/juce_core.h>

#include <atomic>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace daw::app
{

// One separation of an audio file into its four stems, off the message
// thread and off the audio thread.
//
// The work is done by another process, `daw-services separate`, run with the
// Python of the services' own environment; this class reads its progress line
// by line on a thread of its own. Cancelling ends that process: cancel()
// returns at once, whatever the model is doing, and the application never
// waits for a computation to finish.
//
// The first separation installs the models' environment (`uv sync --extra
// stems`, PyTorch for the CPU, a few hundred megabytes), and the first run of
// a model downloads its weights: each says so, the weights with their size,
// and is cancellable like the rest.
//
// A separation is kept, under the source's content digest and the model's
// signature: separating the same file with the same model again is
// immediate, and a new version of the weights is a new signature.
class StemSeparation final : private juce::Thread
{
public:
    enum class Model
    {
        best,
        fast
    };

    enum class Stage
    {
        idle,
        installing, // the models' environment, the first time
        separating,
        done,
        failed,
        cancelled
    };

    // What `daw-services transcrire` heard in the stems of a role.
    struct Notes
    {
        std::vector<domain::transcription::Heard> heard;
        int left{0};           // too faint to be written
        std::string signature; // "basic-pitch-0.4.0"
    };

    struct Separated
    {
        std::map<std::string, juce::File> stems; // "vocals", "drums", "bass", "other"; empty for a stem
        std::string signature;                   // "htdemucs-955717e8"
        bool fromCache{false};
        double seconds{0.0};
        std::optional<Notes> notes; // asked by start()'s `notesOf`
    };

    using Finished = std::function<void(domain::Result<Separated>)>;

    // `services`: the folder holding pyproject.toml. `cache`: where the stems
    // are kept between separations (%LOCALAPPDATA%\DAW IA\stems). The third
    // constructor runs another separator than the one a Model names — "fake",
    // the band filters of the CI —, whatever start() is asked for.
    StemSeparation(juce::File services, juce::File cache);
    StemSeparation(juce::File services, juce::File cache, std::string fakeModel);
    ~StemSeparation() override;

    StemSeparation(const StemSeparation&) = delete;
    StemSeparation& operator=(const StemSeparation&) = delete;
    StemSeparation(StemSeparation&&) = delete;
    StemSeparation& operator=(StemSeparation&&) = delete;

    // Starts separating `source`, whose content digest is `digest`. Returns
    // at once. `finished` is called once on the message thread — never after
    // cancel(), never after this object is gone. A start while running is
    // refused.
    // `notesOf`: once separated, the stems of that role transcribed, the notes in Separated;
    // `stem`: the source is a stem Proof laid, transcribed as it is, never separated.
    [[nodiscard]] domain::Result<void> start(const juce::File& source,
                                             const std::string& digest,
                                             Model model,
                                             Finished finished,
                                             std::optional<domain::transcription::Role> notesOf = {},
                                             bool stem = false);

    // Ends the separation in flight. Returns at once.
    // For a check only: the process killed from outside, as a crash of
    // it would end it.
    void killForTest();
    void cancel();

    [[nodiscard]] Stage stage() const noexcept { return stage_.load(); }
    [[nodiscard]] double progress() const noexcept { return progress_.load(); } // 0 to 1
    // Whether the model has started counting: before, the
    // environment installs or the model loads, and a bar at 0 % says it is
    // stuck when it is not. The screen shows a bar that moves without a number.
    [[nodiscard]] bool measured() const noexcept
    {
        return stage_.load() == Stage::separating && measured_.load();
    }
    [[nodiscard]] bool running() const noexcept;

    // One sentence for the screen: "Séparation : 42 %", "Installation du
    // séparateur…", or what failed.
    [[nodiscard]] std::string status() const;

    // The stems' folder for this source and model, filled or not.
    [[nodiscard]] juce::File cacheFolder(const std::string& digest, const std::string& signature) const;

    // The four stems kept for this source and signature, if they all are.
    [[nodiscard]] std::optional<std::map<std::string, juce::File>> cached(const std::string& digest,
                                                                          const std::string& signature) const;

private:
    void run() override;

    // Runs `command`, hands every line of its output to `line`, and returns
    // its exit code; -1 when it could not start or was cancelled.
    int runProcess(const juce::StringArray& command, const std::function<void(const juce::String&)>& line);

    [[nodiscard]] juce::File python() const;
    // The notes of `inputs`, summed, heard as notesOf_; nothing after fail() or a cancel.
    [[nodiscard]] std::optional<Notes> transcribe(const std::vector<juce::File>& inputs);
    [[nodiscard]] juce::String modelName() const;
    [[nodiscard]] std::string elapsed() const;
    void finish(domain::Result<Separated> result);
    void fail(const std::string& message);

    juce::File services_;
    juce::File cache_;
    std::string fake_;

    // What the thread works on, set by start() before it runs.
    juce::File source_;
    std::string digest_;
    Model model_{Model::best};
    Finished finished_;
    std::optional<domain::transcription::Role> notesOf_;
    bool stem_{false};
    std::atomic<bool> transcribing_{false};

    std::atomic<Stage> stage_{Stage::idle};
    std::atomic<double> progress_{0.0};
    std::atomic<bool> measured_{false};
    std::atomic<int> downloading_{0}; // megabytes of weights coming, the first time a model runs
    std::atomic<double> startedMs_{0.0};
    std::atomic<bool> cancelled_{false};

    mutable std::mutex mutex_; // guards process_ and message_
    std::unique_ptr<juce::ChildProcess> process_;
    std::uint32_t processId_{0}; // found at start (ProcessTree.h)
    std::string message_;

    // Shared with the callbacks posted to the message thread: false once
    // this object is gone or the separation cancelled.
    std::shared_ptr<std::atomic<bool>> alive_;
    // The same, for the separation in flight: cancel() turns it off.
    std::shared_ptr<std::atomic<bool>> current_;
};

} // namespace daw::app
