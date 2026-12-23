// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "daw/engine/Export.h"
#include "daw/engine/RenderCopy.h"

#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <vector>

namespace daw::engine
{

// An export off the message thread. Made at the click, on a render
// copy of the project as it is then: the person keeps playing and editing, what is exported does not move.
// The song, then each strip (StemTrack), rendered one after the other on a thread of its own, under
// the normal priority. Only what Tracktion wants there runs on the message thread, in short turns: a piece's
// render task made and let go, a strip heard alone and given back.
//
// Every file is written beside its target and put in place only when all of them are written: an export
// cancelled or failed leaves no half-written file and nothing new, the old files stay.
class ExportJob
{
public:
    struct Progress
    {
        int done{0};      // pieces written
        int total{0};     // the song and its strips
        juce::String now; // the piece being rendered: « » for the song, else the strip's name
        double part{0.0}; // how far into it, 0 to 1
    };

    // The error in French (empty when it went through), the files written, the song first, and the plugins
    // whose host was stopped or never started in the copy: bypassed, their sound is not in the files.
    // Called on the message thread, once, unless
    // the job is destroyed first.
    using Finished = std::function<void(
        const juce::String& error, const std::vector<juce::File>& written, const juce::StringArray& silent)>;

    // Message thread. `strips` empty: the song alone.
    [[nodiscard]] static std::unique_ptr<ExportJob> start(std::unique_ptr<RenderCopy> copy,
                                                          const juce::File& song,
                                                          std::vector<StemTrack> strips,
                                                          const ExportSettings& settings,
                                                          Finished finished);

    // Message thread: cancels, waits for the thread, lets go of the copy. Nothing new is left on the disk.
    ~ExportJob();

    ExportJob(const ExportJob&) = delete;
    ExportJob& operator=(const ExportJob&) = delete;

    // Any thread. The job ends soon after, its `finished` saying it was cancelled.
    void cancel() noexcept { cancelled_ = true; }
    [[nodiscard]] Progress progress() const;

    // What `finished` says when the job was cancelled.
    static juce::String cancelledError();

private:
    ExportJob() = default;
    class Worker;
    struct Piece;
    void run();
    [[nodiscard]] bool onMessageThread(const std::function<void()>& work);
    [[nodiscard]] juce::String renderPiece(int index, const juce::File& into);

    std::unique_ptr<RenderCopy> copy_;
    juce::File song_;
    std::vector<StemTrack> strips_;
    ExportSettings settings_;
    Finished finished_;

    std::atomic<bool> cancelled_{false};
    std::shared_ptr<std::atomic<bool>> alive_{std::make_shared<std::atomic<bool>>(true)};
    std::atomic<float> part_{0.0f};
    std::atomic<int> done_{0};
    mutable std::mutex nowLock_;
    juce::String now_;
    juce::StringArray silent_; // the worker's, filled on the message thread while it waits
    std::unique_ptr<Piece> piece_;
    std::unique_ptr<Worker> worker_;
};

} // namespace daw::engine
