// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/engine/PassingCard.h"

#include <utility>

namespace daw::engine
{
namespace
{

constexpr double rate = 48000.0;
constexpr int block = 480; // 10 ms, a shared card

} // namespace

// Its own thread calls the engine every block, as a card's driver does; the
// callback is set before the thread starts and cleared after it stopped, so
// the thread reads it without a lock.
class PassingCardDevice final : public juce::AudioIODevice, private juce::Thread
{
public:
    explicit PassingCardDevice(PassingCardType& type)
        : juce::AudioIODevice(PassingCardType::outputName, PassingCardType::typeName)
        , juce::Thread("DAW IA carte d'essai")
        , type_(type)
    {
    }

    ~PassingCardDevice() override { close(); }

    // Named as WASAPI names them: Tracktion plays an Edit on « Output channel 1 + 2 ».
    juce::StringArray getOutputChannelNames() override { return {"Output channel 1", "Output channel 2"}; }
    juce::StringArray getInputChannelNames() override { return {}; }
    juce::Array<double> getAvailableSampleRates() override { return {rate}; }
    juce::Array<int> getAvailableBufferSizes() override { return {block}; }
    int getDefaultBufferSize() override { return block; }

    juce::String open(const juce::BigInteger&, const juce::BigInteger& outputs, double, int) override
    {
        if (type_.refusing_.load())
        {
            type_.refusals_.fetch_add(1);
            // What WASAPI said on the CI.
            return "Couldn't open the output device!";
        }
        // As a driver does: only its own two channels can be active, and the callback gets one buffer per
        // active channel (JUCE's size enforcer reads that many pointers).
        outputs_ = outputs;
        for (int bit = 2; bit <= outputs_.getHighestBit(); ++bit)
            outputs_.clearBit(bit);
        channels_ = outputs_.countNumberOfSetBits();
        buffer_.setSize(juce::jmax(1, channels_), block);
        open_ = true;
        return {};
    }

    void close() override
    {
        if (!open_)
            return;
        stop();
        open_ = false;
        // What a Bluetooth headset's teardown did in AudioSes.
        if (const auto held = type_.holdCloseMs_.load(); held > 0)
        {
            type_.closesWaiting_.fetch_add(1);
            juce::Thread::sleep(held);
            type_.closesWaiting_.fetch_sub(1);
        }
    }

    bool isOpen() override { return open_; }

    void start(juce::AudioIODeviceCallback* callback) override
    {
        if (!open_ || callback == nullptr || isThreadRunning())
            return;
        callback_ = callback;
        callback_->audioDeviceAboutToStart(this);
        startThread(juce::Thread::Priority::highest);
    }

    void stop() override
    {
        if (!isThreadRunning())
            return;
        stopThread(2000);
        if (auto* callback = std::exchange(callback_, nullptr))
            callback->audioDeviceStopped();
    }

    bool isPlaying() override { return isThreadRunning(); }
    juce::String getLastError() override { return {}; }
    int getCurrentBufferSizeSamples() override { return block; }
    double getCurrentSampleRate() override { return rate; }
    int getCurrentBitDepth() override { return 32; }
    juce::BigInteger getActiveOutputChannels() const override { return outputs_; }
    juce::BigInteger getActiveInputChannels() const override { return {}; }
    int getOutputLatencyInSamples() override { return block; }
    int getInputLatencyInSamples() override { return 0; }

private:
    void run() override
    {
        const auto period = 1000.0 * block / rate;
        auto next = juce::Time::getMillisecondCounterHiRes();
        while (!threadShouldExit())
        {
            buffer_.clear();
            callback_->audioDeviceIOCallbackWithContext(
                nullptr, 0, buffer_.getArrayOfWritePointers(), channels_, block, {});
            type_.blocks_.fetch_add(1);
            type_.lastBlockMs_.store(juce::Time::getMillisecondCounterHiRes());
            next += period;
            const auto wait = next - juce::Time::getMillisecondCounterHiRes();
            if (wait > 0.0)
                juce::Thread::wait(static_cast<int>(wait));
            else
                next = juce::Time::getMillisecondCounterHiRes();
        }
    }

    PassingCardType& type_;
    juce::AudioBuffer<float> buffer_;
    juce::BigInteger outputs_;
    int channels_{0};
    juce::AudioIODeviceCallback* callback_{nullptr};
    bool open_{false};
};

PassingCardType::PassingCardType()
    : juce::AudioIODeviceType(typeName)
{
}

void PassingCardType::appear()
{
    present_.store(true);
    callDeviceChangeListeners();
}

void PassingCardType::leave()
{
    present_.store(false);
    callDeviceChangeListeners();
}

juce::StringArray PassingCardType::getDeviceNames(bool wantInputNames) const
{
    if (wantInputNames || !present_.load())
        return {};
    return {outputName};
}

int PassingCardType::getDefaultDeviceIndex(bool forInput) const
{
    return !forInput && present_.load() ? 0 : -1;
}

int PassingCardType::getIndexOfDevice(juce::AudioIODevice* device, bool asInput) const
{
    return !asInput && device != nullptr && device->getName() == outputName && present_.load() ? 0 : -1;
}

juce::AudioIODevice* PassingCardType::createDevice(const juce::String& outputDeviceName, const juce::String&)
{
    if (!present_.load() || outputDeviceName != outputName)
        return nullptr;
    return new PassingCardDevice(*this);
}

} // namespace daw::engine
