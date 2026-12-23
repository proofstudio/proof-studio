// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "SamplePreview.h"
#include "daw/engine/ContentStore.h"
#include "daw/engine/SampleIndex.h"
#include "daw/ui/model/SampleHost.h"

#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_data_structures/juce_data_structures.h>

#include <atomic>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>

namespace daw::app
{

// The application's answer to SampleHost: the project's content store for the
// bytes, the audio formats JUCE reads for the length, and the application's
// settings for the folders.
class SampleLibrary final : public ui::SampleHost
{
public:
    // The store is asked for at each import rather than held: the project, and
    // with it the store, can change while the application runs.
    SampleLibrary(std::function<engine::ContentStore*()> store, juce::PropertySet* settings);
    ~SampleLibrary() override;

    SampleLibrary(const SampleLibrary&) = delete;
    SampleLibrary& operator=(const SampleLibrary&) = delete;
    SampleLibrary(SampleLibrary&&) = delete;
    SampleLibrary& operator=(SampleLibrary&&) = delete;

    [[nodiscard]] domain::Result<domain::SampleRef> import(const juce::File& file) override;
    [[nodiscard]] juce::File fileOf(const domain::SampleRef& sample) override;
    [[nodiscard]] std::optional<double> secondsOf(const juce::File& file) override;

    // The application opens the page; nothing until it says how.
    void openPage(const Page& page) override
    {
        if (onOpenPage)
            onOpenPage(page);
    }
    std::function<void(const Page&)> onOpenPage;
    [[nodiscard]] juce::File playedFileOf(const domain::SampleRef& sample, double bpm) override;
    [[nodiscard]] juce::File engineRenderOf(const domain::SampleRef& sample, double bpm) const override;
    [[nodiscard]] std::optional<Measure> measureKept(const domain::SampleRef& sample) override;
    [[nodiscard]] std::optional<domain::kit::Features> measurePlayed(const domain::SampleRef& sample,
                                                                     double bpm) override;

    // The same, into a given store, from any thread: the stems enter
    // the store off the message thread.
    [[nodiscard]] static domain::Result<domain::SampleRef> importInto(engine::ContentStore& store,
                                                                      const juce::File& file);

    [[nodiscard]] std::vector<juce::File> folders() const override;
    void addFolder(const juce::File& folder) override;
    void removeFolder(const juce::File& folder) override;

    [[nodiscard]] std::shared_ptr<const ui::WaveformPeaks> waveform(const domain::SampleRef& sample) override;
    [[nodiscard]] std::size_t waveformsMeasured() const override { return measured_.load(); }

    // The browser's preview, on the engine's audio device. Without one,
    // auditions are silently refused.
    void attachPreview(juce::AudioDeviceManager& device)
    {
        preview_ = std::make_unique<SamplePreview>(device);
    }

    void audition(const juce::File& file) override;
    void audition(const juce::File& file, const Hearing& hearing) override;
    [[nodiscard]] double auditionFraction() const override;
    [[nodiscard]] double auditionStartMilliseconds() const override
    {
        return preview_ != nullptr ? preview_->startMilliseconds() : -1.0;
    }
    void editOnImport(const juce::File& file, const domain::sample::SampleEdit& edit) override;
    [[nodiscard]] std::shared_ptr<const ui::WaveformPeaks> waveformOf(const juce::File& file) override;
    [[nodiscard]] std::set<std::string> favourites() const override;
    void setFavourite(const juce::File& file, bool favourite) override;
    [[nodiscard]] juce::File proofSounds() const override { return proofSounds_; }

    // Where the index keeps its measures, and Proof's own sounds: both known only
    // once the application has its folders.
    void setIndexStore(juce::File store);
    void setProofSounds(juce::File folder);

    // A folder was given: the application measures what is new.
    std::function<void()> onFoldersChanged;

    // Where the projects are, and how one opens: the application's.
    juce::File projectsFolder;
    std::function<void(const juce::File&)> onOpenProject;
    [[nodiscard]] std::vector<juce::File> projects() const override;
    void openProject(const juce::File& project) override;

    [[nodiscard]] std::shared_ptr<const std::map<std::string, int>> searchFolders() const override
    {
        return folderCounts_;
    }
    void stopAudition() override;
    [[nodiscard]] juce::File auditioned() const override;
    [[nodiscard]] float auditionPeakDb() const override;

    [[nodiscard]] std::shared_ptr<const std::vector<ui::SearchEntry>> searchIndex() const override
    {
        return index_;
    }
    void indexSamples() override;

private:
    void writeFolders(const std::vector<juce::File>& folders);

    std::function<engine::ContentStore*()> store_;
    juce::PropertySet* settings_{nullptr};
    juce::File indexStore_;
    juce::File proofSounds_;
    std::optional<std::pair<std::string, domain::sample::SampleEdit>> importEdit_;
    std::map<std::string, engine::SampleIndex::Entry> known_; // the listing thread's
    juce::Time knownStamp_;                                   // the listing thread's
    std::atomic<std::uint64_t> fileShapeAsked_{0};
    std::map<std::string, std::shared_ptr<const ui::WaveformPeaks>> fileWaveforms_;
    std::set<std::string> measuringFiles_;
    std::shared_ptr<const std::map<std::string, int>> folderCounts_;
    juce::AudioFormatManager formats_;

    // The waveforms, by digest, and the ones being measured. Both touched on
    // the message thread only: the measuring thread hands its result back
    // through callAsync, and the flag tells it whether anyone is still there.
    std::map<std::string, std::shared_ptr<const ui::WaveformPeaks>> waveforms_;
    std::set<std::string> measuring_;
    // The parts kept, measured, by digest and part (message thread only).
    std::map<std::string, std::optional<Measure>> kept_;
    std::atomic<std::size_t> measured_{0};
    std::shared_ptr<std::atomic<bool>> alive_{std::make_shared<std::atomic<bool>>(true)};

    // One thread: measuring waits on the disk, and two samples measured at
    // once would only take turns on it.
    juce::ThreadPool pool_{1};

    std::unique_ptr<SamplePreview> preview_;

    // The search's list, replaced whole when a listing comes back. Listings
    // run on a thread of their own, so a big library never holds up the
    // waveforms; one asked while another runs makes the older one's result
    // stale, and it is dropped.
    std::shared_ptr<const std::vector<ui::SearchEntry>> index_;
    std::atomic<std::uint64_t> indexAsked_{0};
    juce::ThreadPool indexPool_{1};
};

} // namespace daw::app
