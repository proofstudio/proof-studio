// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "daw/domain/Tr.h"

#include <juce_audio_devices/juce_audio_devices.h>
#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_audio_utils/juce_audio_utils.h>

#include <atomic>
#include <cstdint>
#include <memory>

namespace daw::app
{

// Listening to a sample of the machine before dropping it: FL's browser does
// it on a click, and a beatmaker picks a kick by ear, not by name.
//
// Outside the project on purpose. Nothing is imported, nothing is journalled,
// nothing sounds in a render: the sample goes straight to the speakers, as a
// second callback of the audio device the engine already opened. JUCE sums
// the callbacks of one device, so the song and the preview are heard together.
//
// The file is read ahead on a thread of its own, so the audio callback never
// touches the disk. It does take the lock JUCE's AudioTransportSource holds
// while a source is swapped — a few instructions, on a click, never during a
// steady play — which is said here rather than hidden.
//
// Everything that touches a file or waits for the callback happens on one
// worker: play() and stop() cost the message thread nothing, however
// slow the disk, and what was replaced before its turn is never opened. A loop
// at the project's tempo goes through a stretcher in the callback, set up once:
// it starts at once, with nothing rendered and nothing written.
class SamplePreview final : private juce::AudioIODeviceCallback
{
public:
    explicit SamplePreview(juce::AudioDeviceManager& device);
    ~SamplePreview() override;

    SamplePreview(const SamplePreview&) = delete;
    SamplePreview& operator=(const SamplePreview&) = delete;
    SamplePreview(SamplePreview&&) = delete;
    SamplePreview& operator=(SamplePreview&&) = delete;

    // Plays the file from its start, stopping whatever was playing. `speed` keeps
    // the pitch; `cents` resamples, as a tuned sample plays; `afterSeconds` waits,
    // in the callback, for the song's next beat.
    void play(const juce::File& file, double speed = 1.0, double cents = 0.0, double afterSeconds = 0.0);
    void stop();

    // How far it is, from 0 to 1; nothing playing, below 0.
    [[nodiscard]] double fraction() const;

    // From play() to the first block that left with sound in it, in milliseconds;
    // below 0 until then. What a person waits for, the card's own latency aside.
    [[nodiscard]] double startMilliseconds() const noexcept
    {
        return startMs_.load(std::memory_order_relaxed);
    }

    [[nodiscard]] juce::File current() const { return current_; }

    // The loudest sample sent to the speakers since the sample started, in
    // dBFS: what the verification measures, since it cannot listen.
    [[nodiscard]] float peakDb() const noexcept;

private:
    void audioDeviceIOCallbackWithContext(const float* const* inputs,
                                          int inputCount,
                                          float* const* outputs,
                                          int outputCount,
                                          int samples,
                                          const juce::AudioIODeviceCallbackContext& context) override;
    void audioDeviceAboutToStart(juce::AudioIODevice* device) override;
    void audioDeviceStopped() override;
    void open(const juce::File& file, double speed, double cents, double afterSeconds);
    void close();

    juce::AudioDeviceManager& device_;
    juce::AudioFormatManager formats_;
    juce::TimeSliceThread readAhead_{"sample preview"};
    juce::ThreadPool worker_{1};
    juce::AudioTransportSource transport_;
    std::unique_ptr<juce::AudioFormatReaderSource> source_; // the worker's
    juce::File current_;                                    // the message thread's
    std::atomic<float> peak_{0.0f};
    std::atomic<double> askedAtMs_{0.0};
    std::atomic<double> startMs_{-1.0};
    std::atomic<bool> startArmed_{false}; // the new file is in place: its first sound is timed
    std::atomic<std::uint64_t> asked_{0};
    std::atomic<bool> opened_{false};

    // The stretcher and its buffers: set up when the device starts, read by the
    // callback alone but for these atomics.
    struct Stretcher;
    std::unique_ptr<Stretcher> stretcher_;
    std::atomic<double> speed_{1.0};
    std::atomic<bool> restart_{false};
    std::atomic<int> waitSamples_{0};
    double deviceRate_{48000.0};
};

} // namespace daw::app
