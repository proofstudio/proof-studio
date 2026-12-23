// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include <tracktion_engine/tracktion_engine.h>

#include <atomic>

namespace daw::engine
{

// A sound card that comes and goes, for a verification only.
//
// Windows once put the output on a Bluetooth headset; the
// headset's endpoint went away again as it connected, JUCE closed it on the
// message thread (AudioDeviceManager::audioDeviceListChanged) and that close
// never came back: Proof froze for good. A Bluetooth headset is not on every
// machine, and making one connect would mean touching Windows' settings.
//
// This type plays that part through JUCE's own path: its one output, « Carte
// d'essai (Proof) », appears and disappears when told (appear(), leave()),
// and the device manager hears it as it hears Windows' list change. Its
// device plays for real (a thread calls the engine at the block rate, the
// sound is dropped) and its close can be held, as AudioSes held that
// of a Bluetooth headset: holdClose(ms). Never registered outside a verification.
//
// The message thread for appear(), leave() and the device manager's calls.
class PassingCardType final : public juce::AudioIODeviceType
{
public:
    static constexpr const char* typeName = "Carte d'essai";
    static constexpr const char* outputName = "Carte d'essai (Proof)";

    PassingCardType();

    // The card is plugged in: in the list, as Windows' default of its type.
    void appear();
    // The card goes: out of the list, the device manager told.
    void leave();
    // What a close of its device waits, as a headset's teardown in AudioSes
    // waited; 0, the default, closes at once.
    void holdClose(int ms) noexcept { holdCloseMs_.store(ms); }
    // Listed but refusing to open, as a Bluetooth headset's stereo output while the headset is in hands-free.
    void refuse(bool refusing) noexcept { refusing_.store(refusing); }
    // How many times its device was asked to open and refused.
    [[nodiscard]] int refusals() const noexcept { return refusals_.load(); }

    // Blocks its devices played, all together: sound reached it; and when the
    // last one was played, on the millisecond counter.
    [[nodiscard]] std::int64_t blocks() const noexcept { return blocks_.load(); }
    [[nodiscard]] double lastBlockMs() const noexcept { return lastBlockMs_.load(); }
    // Closes of its devices still waiting in holdClose().
    [[nodiscard]] int closesWaiting() const noexcept { return closesWaiting_.load(); }

    void scanForDevices() override {}
    [[nodiscard]] juce::StringArray getDeviceNames(bool wantInputNames) const override;
    [[nodiscard]] int getDefaultDeviceIndex(bool forInput) const override;
    [[nodiscard]] int getIndexOfDevice(juce::AudioIODevice* device, bool asInput) const override;
    [[nodiscard]] bool hasSeparateInputsAndOutputs() const override { return true; }
    juce::AudioIODevice* createDevice(const juce::String& outputDeviceName,
                                      const juce::String& inputDeviceName) override;

private:
    friend class PassingCardDevice;

    std::atomic<bool> present_{false};
    std::atomic<int> holdCloseMs_{0};
    std::atomic<bool> refusing_{false};
    std::atomic<int> refusals_{0};
    std::atomic<std::int64_t> blocks_{0};
    std::atomic<double> lastBlockMs_{0.0};
    std::atomic<int> closesWaiting_{0};
};

} // namespace daw::engine
