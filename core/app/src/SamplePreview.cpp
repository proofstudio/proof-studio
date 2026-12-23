// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "SamplePreview.h"

#include <algorithm>
#include <cmath>
#include <vector>

// Signalsmith Stretch (MIT), header only, read with its warnings silenced.
// clang-format off
#include <3rd_party/choc/choc/platform/choc_DisableAllWarnings.h>
#include <tracktion_engine/3rd_party/signalsmith-stretch/signalsmith-stretch.h>
#include <3rd_party/choc/choc/platform/choc_ReenableAllWarnings.h>
// clang-format on

namespace daw::app
{
namespace
{

// Samples read ahead of the playhead: a quarter of a second at 48 kHz.
constexpr int readAheadSamples = 12000;

// How far a preview may be stretched: the panel folds a loop by octaves of
// tempo into this before it asks.
constexpr double widestSpeed = 2.0;

// What counts as the first sound for the verification's clock: 20 dB under full scale.
constexpr float firstSoundLevel = 0.1f;

} // namespace

struct SamplePreview::Stretcher
{
    signalsmith::stretch::SignalsmithStretch<float> stretch;
    juce::AudioBuffer<float> input;
    std::vector<float*> outputs;
    int channels{0};
};

SamplePreview::SamplePreview(juce::AudioDeviceManager& device)
    : device_(device)
{
    formats_.registerBasicFormats();
    readAhead_.startThread();
    device_.addAudioCallback(this);
}

SamplePreview::~SamplePreview()
{
    device_.removeAudioCallback(this);
    worker_.removeAllJobs(true, 10000);
    transport_.setSource(nullptr);
    source_.reset();
    readAhead_.stopThread(2000);
}

void SamplePreview::play(const juce::File& file, double speed, double cents, double afterSeconds)
{
    current_ = file;
    askedAtMs_.store(juce::Time::getMillisecondCounterHiRes(), std::memory_order_relaxed);
    startMs_.store(-1.0, std::memory_order_relaxed);
    const auto asked = ++asked_;
    worker_.addJob(
        [this, asked, file, speed, cents, afterSeconds]
        {
            if (asked == asked_.load())
                open(file, speed, cents, afterSeconds);
        });
}

void SamplePreview::stop()
{
    current_ = juce::File{};
    const auto asked = ++asked_;
    worker_.addJob(
        [this, asked]
        {
            if (asked == asked_.load())
                close();
        });
}

void SamplePreview::open(const juce::File& file, double speed, double cents, double afterSeconds)
{
    std::unique_ptr<juce::AudioFormatReader> reader{formats_.createReaderFor(file)};
    if (reader == nullptr)
    {
        close();
        return;
    }

    const auto rate = reader->sampleRate;
    auto next = std::make_unique<juce::AudioFormatReaderSource>(reader.release(), true);
    transport_.stop();
    peak_.store(0.0f, std::memory_order_relaxed);
    // Told the file runs faster by that interval, the transport resamples it so:
    // the pitch and the length move together, as a sample tuned by resampling plays.
    transport_.setSource(next.get(), readAheadSamples, &readAhead_, rate * std::pow(2.0, cents / 1200.0));
    source_ = std::move(next);
    speed_.store(std::clamp(speed, 1.0 / widestSpeed, widestSpeed));
    restart_.store(true);
    const auto spentSeconds =
        (juce::Time::getMillisecondCounterHiRes() - askedAtMs_.load(std::memory_order_relaxed)) / 1000.0;
    const auto heldSamples = speed_.load() != 1.0 && stretcher_ != nullptr
                                 ? stretcher_->stretch.inputLatency() + stretcher_->stretch.outputLatency()
                                 : 0;
    waitSamples_.store(
        afterSeconds > 0.0
            ? std::max(0, static_cast<int>((afterSeconds - spentSeconds) * deviceRate_) - heldSamples)
            : 0);
    opened_.store(true);
    transport_.setPosition(0.0);
    transport_.start();
    startArmed_.store(true, std::memory_order_relaxed);
}

void SamplePreview::close()
{
    opened_.store(false);
    transport_.stop();
    transport_.setSource(nullptr);
    source_.reset();
}

double SamplePreview::fraction() const
{
    if (!opened_.load() || !transport_.isPlaying())
        return -1.0;
    const auto length = transport_.getLengthInSeconds();
    return length > 0.0 ? std::clamp(transport_.getCurrentPosition() / length, 0.0, 1.0) : -1.0;
}

float SamplePreview::peakDb() const noexcept
{
    const auto peak = peak_.load(std::memory_order_relaxed);
    return peak > 0.0f ? std::max(-100.0f, 20.0f * std::log10(peak)) : -100.0f;
}

void SamplePreview::audioDeviceIOCallbackWithContext(const float* const* inputs,
                                                     int inputCount,
                                                     float* const* outputs,
                                                     int outputCount,
                                                     int samples,
                                                     const juce::AudioIODeviceCallbackContext& context)
{
    juce::ignoreUnused(inputs, inputCount, context);

    // Written, not added: JUCE hands each extra callback a buffer of its own
    // and sums them afterwards. A view over those pointers allocates nothing.
    juce::AudioBuffer<float> view{outputs, outputCount, samples};

    // The song's next beat, when it plays: silence until then.
    auto written = 0;
    if (const auto wait = waitSamples_.load(std::memory_order_relaxed); wait > 0)
    {
        written = std::min(wait, samples);
        view.clear(0, written);
        waitSamples_.store(wait - written, std::memory_order_relaxed);
    }

    const auto speed = speed_.load(std::memory_order_relaxed);
    auto& stretcher = *stretcher_;
    if (written == samples)
        return;
    if (std::abs(speed - 1.0) < 1.0e-6)
    {
        const juce::AudioSourceChannelInfo block{&view, written, samples - written};
        transport_.getNextAudioBlock(block);
    }
    else
    {
        if (restart_.exchange(false, std::memory_order_relaxed))
            stretcher.stretch.reset();
        const auto wanted = samples - written;
        const auto taken = std::min(stretcher.input.getNumSamples(),
                                    static_cast<int>(std::lround(static_cast<double>(wanted) * speed)));
        juce::AudioBuffer<float> in{stretcher.input.getArrayOfWritePointers(), stretcher.channels, taken};
        const juce::AudioSourceChannelInfo block{&in, 0, taken};
        transport_.getNextAudioBlock(block);
        for (int channel = 0; channel < stretcher.channels; ++channel)
            stretcher.outputs[static_cast<std::size_t>(channel)] =
                outputs[std::min(channel, outputCount - 1)] + written;
        for (int channel = stretcher.channels; channel < outputCount; ++channel)
            view.clear(channel, written, wanted);
        stretcher.stretch.process(in.getArrayOfReadPointers(), taken, stretcher.outputs.data(), wanted);
    }
    // The loudest since the sample started: a drum hit lasts a few blocks,
    // and whoever reads the level may look a little later.
    const auto loudest = view.getMagnitude(0, samples);
    peak_.store(std::max(peak_.load(std::memory_order_relaxed), loudest), std::memory_order_relaxed);
    if (loudest > firstSoundLevel && startArmed_.exchange(false, std::memory_order_relaxed))
        startMs_.store(juce::Time::getMillisecondCounterHiRes() - askedAtMs_.load(std::memory_order_relaxed),
                       std::memory_order_relaxed);
}

void SamplePreview::audioDeviceAboutToStart(juce::AudioIODevice* device)
{
    const auto block = device->getCurrentBufferSizeSamples();
    deviceRate_ = device->getCurrentSampleRate();
    transport_.prepareToPlay(block, deviceRate_);

    // Set up here, once per device start: nothing allocates in the callback. The
    // cheaper preset: a preview is judged by its groove, and it runs beside the song.
    if (stretcher_ == nullptr)
        stretcher_ = std::make_unique<Stretcher>();
    stretcher_->channels = std::clamp(device->getActiveOutputChannels().countNumberOfSetBits(), 1, 2);
    stretcher_->stretch.presetCheaper(stretcher_->channels, static_cast<float>(deviceRate_));
    stretcher_->input.setSize(stretcher_->channels, static_cast<int>(std::ceil(block * widestSpeed)) + 1);
    stretcher_->outputs.assign(static_cast<std::size_t>(stretcher_->channels), nullptr);
}

void SamplePreview::audioDeviceStopped()
{
    transport_.releaseResources();
}

} // namespace daw::app
