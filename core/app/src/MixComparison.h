// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "daw/domain/command/BusObserver.h"
#include "daw/domain/command/CommandBus.h"
#include "daw/domain/project/ProjectState.h"
#include "daw/ui/model/TransportClock.h"

#include <juce_audio_devices/juce_audio_devices.h>
#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_audio_utils/juce_audio_utils.h>

#include <atomic>
#include <functional>
#include <memory>
#include <optional>
#include <vector>

namespace daw::app
{

// Before and after the mix by the AI, at equal loudness.
//
// Both are renders already made — the session measured, the proposal
// verified — so nothing here touches the project or the Edit that plays: the
// two files run side by side, in step, as a second callback of the audio
// device (like SamplePreview), and a switch picks which one is heard. Switching
// keeps the position: the ear compares the same bar.
//
// The louder one is turned down by what the measure says separates them:
// otherwise the louder always wins, and the comparison lies.
//
// The song and a render of it never sound together: a
// second callback of the card is summed with the Edit's, so play() stops the song first, and the song
// started (Espace) stops the comparison.
class MixComparison final : private juce::AudioIODeviceCallback, private domain::BusObserver
{
public:
    // Without a bus (a test of the files alone), the song is not looked at. The song plays when the
    // engine does or when the domain says so (the card reopening: the engine starts again by itself).
    explicit MixComparison(juce::AudioDeviceManager& device,
                           domain::CommandBus* bus = nullptr,
                           const ui::TransportClock* clock = nullptr,
                           const domain::ProjectState* state = nullptr);

    // Every comparison that sounds is silenced: what starts the engine without a transport.play (a
    // proposal listened to through the projector, Listening.cpp) calls it first. Message thread.
    static void silenceAll();
    ~MixComparison() override;

    MixComparison(const MixComparison&) = delete;
    MixComparison& operator=(const MixComparison&) = delete;
    MixComparison(MixComparison&&) = delete;
    MixComparison& operator=(MixComparison&&) = delete;

    // How the two renders are heard side by side (an « Après » 4 dB lower would sound worse for that
    // alone): the after's lag behind the before, from their cross-correlation (the latency of the effects a
    // proposal adds), and the gains that bring both to the same loudness, measured on the files themselves.
    struct Alignment
    {
        juce::int64 afterLag{0}; // samples; negative when the after comes first
        double beforeGainDb{0.0};
        double afterGainDb{0.0};
    };
    // Any thread but the audio one: reads both files whole. None when one cannot be read.
    [[nodiscard]] static std::optional<Alignment> align(const juce::File& before, const juce::File& after);

    // The two renders, as aligned. Stops what was playing. False when a file cannot be read.
    bool load(const juce::File& before, const juce::File& after, const Alignment& alignment);
    [[nodiscard]] juce::int64 afterLag() const noexcept { return afterLag_; }
    // Their integrated loudness (LUFS) given, no lag: the smart buses' trial.
    bool load(const juce::File& before, double beforeLufs, const juce::File& after, double afterLufs);
    void unload();

    // Plays from `seconds`, the one asked for audible.
    void play(double seconds, bool after);
    void select(bool after) noexcept { after_.store(after, std::memory_order_relaxed); }
    void stop();

    [[nodiscard]] bool playing() const;
    [[nodiscard]] bool loaded() const noexcept { return before_.source != nullptr; }
    [[nodiscard]] bool afterSelected() const noexcept { return after_.load(std::memory_order_relaxed); }

    // The gains applied, dB: one of them is 0.
    [[nodiscard]] double beforeGainDb() const noexcept { return beforeGainDb_; }
    [[nodiscard]] double afterGainDb() const noexcept { return afterGainDb_; }

    // What reached the speakers since play(), RMS dBFS, per side: the
    // verification compares them, since it cannot listen.
    [[nodiscard]] double heardRmsDb(bool after) const noexcept;

    // Called when the song started and stopped the comparison: the buttons show it.
    std::function<void()> onStoppedBySong;

private:
    void onExecuted(const domain::Receipt& receipt) override;
    void silencedBySong();
    static std::vector<MixComparison*>& live();

    void audioDeviceIOCallbackWithContext(const float* const* inputs,
                                          int inputCount,
                                          float* const* outputs,
                                          int outputCount,
                                          int samples,
                                          const juce::AudioIODeviceCallbackContext& context) override;
    void audioDeviceAboutToStart(juce::AudioIODevice* device) override;
    void audioDeviceStopped() override;

    struct Side
    {
        std::unique_ptr<juce::AudioFormatReaderSource> source;
        juce::AudioTransportSource transport;
        juce::AudioBuffer<float> scratch;
    };

    juce::AudioDeviceManager& device_;
    domain::CommandBus* bus_;
    const ui::TransportClock* clock_;
    const domain::ProjectState* state_;
    domain::ObserverToken token_{};
    juce::AudioFormatManager formats_;
    juce::TimeSliceThread readAhead_{"mix comparison"};
    Side before_;
    Side afterSide_;
    std::atomic<bool> after_{false};
    double beforeGainDb_{0.0};
    double afterGainDb_{0.0};
    std::atomic<float> beforeGain_{1.0f};
    std::atomic<float> afterGain_{1.0f};
    juce::int64 afterLag_{0};
    // The audio thread's: how much of the after is heard, 0 to 1, moving to the side chosen in fadeSamples_.
    std::atomic<float> heardAfter_{0.0f};
    float fadeStep_{1.0f};
    std::atomic<double> heardSum_[2]{0.0, 0.0};
    std::atomic<std::int64_t> heardCount_[2]{0, 0};
};

} // namespace daw::app
