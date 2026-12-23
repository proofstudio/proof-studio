// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "Microphone.h"
#include "daw/domain/Tr.h"

#include <juce_audio_devices/juce_audio_devices.h>
#include <juce_audio_formats/juce_audio_formats.h>

#include <atomic>
#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

namespace daw::app
{

// An audio take: what a microphone hears while the song
// plays, written to a WAV file, to become a clip of the armed track.
//
// Never the engine's device: it opens the card's output only, so that the exclusive and low-latency modes
// keep working. The input is a capture device of its own, WASAPI in shared mode, opened when the take starts
// and closed when it ends — the push-to-talk's way (Microphone). An exception all the same: an input is
// opened.
//
// Where a sample sits in time: the first block's arrival is read on the live
// clock (domain::live::now(), the clock the engine stamps its playhead with),
// less the block and the input latency the device reports. The take recorder
// lines that instant up with the beat that was heard then.
//
// Monitoring (« Retour »), off by default: the same device opened with the
// engine's output in shared mode, the input copied to it. An output held in
// exclusive mode refuses it, and the take goes on without it, saying so.
//
// Threads: the capture thread hands its blocks to a ThreadedWriter (a FIFO,
// no lock, no allocation) and keeps the peak; the writer's own thread writes
// the disk; the message thread opens, closes and reads.
//
// For the checks without a microphone: injectForTest() makes open() play
// samples block by block at the speed of a real device, through the same
// path.
class AudioTake final : private juce::AudioIODeviceCallback, private juce::HighResolutionTimer
{
public:
    AudioTake();
    ~AudioTake() override;

    AudioTake(const AudioTake&) = delete;
    AudioTake& operator=(const AudioTake&) = delete;
    AudioTake(AudioTake&&) = delete;
    AudioTake& operator=(AudioTake&&) = delete;

    // The microphones of this machine, and the one a take uses when the
    // person chose none: Windows' default unless it is a Bluetooth headset's.
    [[nodiscard]] std::vector<Microphone::Input> inputs() const;

    // Opens `input` and starts writing into `file`. With `monitorOutput`, the
    // input is heard there too. False, and `error` in French, when the input
    // does not open; true with `notice` set when it opened without the
    // monitoring that was asked.
    bool open(const juce::String& input,
              const juce::String& monitorOutput,
              const juce::File& file,
              juce::String& error,
              juce::String& notice);

    struct Recorded
    {
        juce::File file;
        double rate{0.0};
        std::int64_t samples{0};
        // The live clock's instant the first sample was heard at the
        // microphone; nothing when no block came.
        std::optional<double> firstClock;
        // A take damaged: samples the disk was
        // too late for, written as silence so that what follows stays in
        // place; and samples the file lacks, a write that failed.
        std::int64_t lostSamples{0};
        std::int64_t missingSamples{0};
    };

    // Stops, closes the file and says what it holds.
    [[nodiscard]] Recorded close();

    [[nodiscard]] bool isOpen() const noexcept { return open_.load(); }
    [[nodiscard]] double seconds() const noexcept;
    [[nodiscard]] const juce::String& openedName() const noexcept { return openedName_; }
    // The loudest sample since the last call, in dBFS. Message thread.
    [[nodiscard]] float takePeakDb() noexcept;

    // « Retour » through the engine's card: given it, a take with
    // monitoring opens its input in the engine's own device for its length, and the voice is mixed into the
    // song in the same block, without a second device nor Windows' mixer in between; the input is closed
    // again at close. When the engine's driver refuses the input (the exclusive mode, another rate), the take
    // keeps a device of its own.
    void throughEngine(juce::AudioDeviceManager* devices) noexcept { engine_ = devices; }
    [[nodiscard]] bool isThroughEngine() const noexcept { return throughEngine_; }

    // The next opens play `samples` (mono, at `rate`) instead of a device,
    // with no input latency.
    void injectForTest(std::vector<float> samples, double rate);
    // The next open's disk thread does nothing for `milliseconds`, as a disk
    // that sleeps or an antivirus would hold it: the FIFO fills.
    void stallWriterForTest(int milliseconds) { stallMs_ = milliseconds; }

private:
    void audioDeviceIOCallbackWithContext(const float* const* inputs,
                                          int numInputs,
                                          float* const* outputs,
                                          int numOutputs,
                                          int numSamples,
                                          const juce::AudioIODeviceCallbackContext& context) override;
    void audioDeviceAboutToStart(juce::AudioIODevice* device) override;
    void audioDeviceStopped() override;
    void hiResTimerCallback() override;

    void write(const float* const* channels, int numChannels, int numSamples, double latencySeconds) noexcept;
    bool startWriter(const juce::File& file, double rate, int channels);
    bool openThroughEngine(const juce::String& input, const juce::File& file);
    // Writes the silence owed for lost blocks; false while some is still owed.
    bool payOwedSilence() noexcept;

    std::unique_ptr<juce::AudioIODeviceType> type_;
    std::unique_ptr<juce::AudioIODevice> device_;
    juce::AudioDeviceManager* engine_{nullptr};
    bool throughEngine_{false};
    juce::AudioDeviceManager::AudioDeviceSetup before_; // the engine's setup before a take through it
    juce::String openedName_;
    juce::File file_;
    int channels_{1};
    int inputLatency_{0};

    juce::TimeSliceThread writerThread_{tr("prise audio")};
    std::unique_ptr<juce::AudioFormatWriter::ThreadedWriter> writer_;

    std::atomic<bool> open_{false};
    std::atomic<double> rate_{48000.0};
    std::atomic<std::int64_t> written_{0};
    std::atomic<double> firstClock_{-1.0};
    std::atomic<float> peak_{0.0f};
    std::atomic<std::int64_t> owed_{0}; // silence to write before the next block
    std::atomic<std::int64_t> lost_{0};
    std::vector<float> silence_ = std::vector<float>(1024, 0.0f);

    struct Stall final : juce::TimeSliceClient
    {
        std::atomic<int> ms{0};
        int useTimeSlice() override
        {
            if (const auto held = ms.exchange(0); held > 0)
                juce::Thread::sleep(held);
            return 1000;
        }
    };
    Stall stall_;
    int stallMs_{0};

    std::vector<float> injected_;
    double injectedRate_{48000.0};
    std::size_t injectedAt_{0};
};

} // namespace daw::app
