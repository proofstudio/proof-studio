// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "MixComparison.h"

#include "daw/domain/commands/TransportCommands.h"
#include "daw/domain/mix/Measurement.h"

#include <algorithm>
#include <cmath>
#include <vector>

namespace daw::app
{
namespace
{

constexpr int readAheadSamples = 24000;
constexpr int stereo = 2;
constexpr int smallestScratch = 4096;    // samples: larger than any device block seen so far
constexpr double fadeSeconds = 0.015;    // a switch crosses over this long: no click, no jump
constexpr double searchedSeconds = 0.25; // the latency an effect may add, at most, either way
constexpr double alignedSeconds = 20.0;  // the stretch of the song the lag is read on

struct Read
{
    juce::AudioBuffer<float> audio;
    double rate{0.0};
};

std::optional<Read> readAll(juce::AudioFormatManager& formats, const juce::File& file)
{
    const std::unique_ptr<juce::AudioFormatReader> reader{formats.createReaderFor(file)};
    if (reader == nullptr || reader->lengthInSamples <= 0)
        return std::nullopt;
    Read read;
    read.rate = reader->sampleRate;
    read.audio.setSize(static_cast<int>(reader->numChannels), static_cast<int>(reader->lengthInSamples));
    if (!reader->read(&read.audio, 0, read.audio.getNumSamples(), 0, true, true))
        return std::nullopt;
    return read;
}

std::vector<float> mono(const juce::AudioBuffer<float>& audio, int count)
{
    std::vector<float> sum(static_cast<std::size_t>(count), 0.0f);
    for (int channel = 0; channel < audio.getNumChannels(); ++channel)
        for (int index = 0; index < count; ++index)
            sum[static_cast<std::size_t>(index)] += audio.getSample(channel, index);
    return sum;
}

double loudness(const Read& read)
{
    daw::domain::mix::StreamAnalyser analyser{read.rate};
    const auto* left = read.audio.getReadPointer(0);
    const auto* right = read.audio.getReadPointer(read.audio.getNumChannels() > 1 ? 1 : 0);
    analyser.process(left, right, static_cast<std::size_t>(read.audio.getNumSamples()));
    return analyser.finish().integratedLufs;
}

} // namespace

MixComparison::MixComparison(juce::AudioDeviceManager& device,
                             domain::CommandBus* bus,
                             const ui::TransportClock* clock,
                             const domain::ProjectState* state)
    : device_(device)
    , bus_(bus)
    , clock_(clock)
    , state_(state)
{
    live().push_back(this);
    if (bus_ != nullptr)
        token_ = bus_->addObserver(*this);
    formats_.registerBasicFormats();
    readAhead_.startThread();
    device_.addAudioCallback(this);
}

MixComparison::~MixComparison()
{
    std::erase(live(), this);
    if (bus_ != nullptr)
        bus_->removeObserver(token_);
    device_.removeAudioCallback(this);
    unload();
    readAhead_.stopThread(2000);
}

std::optional<MixComparison::Alignment> MixComparison::align(const juce::File& before,
                                                             const juce::File& after)
{
    juce::AudioFormatManager formats;
    formats.registerBasicFormats();
    const auto first = readAll(formats, before);
    const auto second = readAll(formats, after);
    if (!first.has_value() || !second.has_value())
        return std::nullopt;

    Alignment alignment;
    const auto count = std::min({first->audio.getNumSamples(),
                                 second->audio.getNumSamples(),
                                 static_cast<int>(alignedSeconds * first->rate)});
    if (count > 0 && first->rate == second->rate)
    {
        const auto early = mono(first->audio, count);
        const auto late = mono(second->audio, count);
        alignment.afterLag = daw::domain::mix::lagOf(early.data(),
                                                     late.data(),
                                                     static_cast<std::size_t>(count),
                                                     static_cast<int>(searchedSeconds * first->rate));
    }
    // The louder one comes down to the other, on what each file holds.
    const auto difference = loudness(*second) - loudness(*first);
    if (std::isfinite(difference))
    {
        alignment.beforeGainDb = difference < 0.0 ? difference : 0.0;
        alignment.afterGainDb = difference > 0.0 ? -difference : 0.0;
    }
    return alignment;
}

bool MixComparison::load(const juce::File& before,
                         double beforeLufs,
                         const juce::File& after,
                         double afterLufs)
{
    const auto difference = afterLufs - beforeLufs;
    return load(before,
                after,
                Alignment{0, difference < 0.0 ? difference : 0.0, difference > 0.0 ? -difference : 0.0});
}

bool MixComparison::load(const juce::File& before, const juce::File& after, const Alignment& alignment)
{
    unload();
    auto* first = formats_.createReaderFor(before);
    auto* second = formats_.createReaderFor(after);
    if (first == nullptr || second == nullptr)
    {
        delete first;
        delete second;
        return false;
    }
    const auto rateBefore = first->sampleRate;
    const auto rateAfter = second->sampleRate;
    // The one that comes later starts later in its file: both play the same bar at the same time.
    const auto skip = [](juce::AudioFormatReader* reader, juce::int64 samples) -> juce::AudioFormatReader*
    {
        if (samples <= 0 || samples >= reader->lengthInSamples)
            return reader;
        return new juce::AudioSubsectionReader(reader, samples, reader->lengthInSamples - samples, true);
    };
    first = skip(first, -alignment.afterLag);
    second = skip(second, alignment.afterLag);
    before_.source = std::make_unique<juce::AudioFormatReaderSource>(first, true);
    afterSide_.source = std::make_unique<juce::AudioFormatReaderSource>(second, true);
    before_.transport.setSource(before_.source.get(), readAheadSamples, &readAhead_, rateBefore);
    afterSide_.transport.setSource(afterSide_.source.get(), readAheadSamples, &readAhead_, rateAfter);

    afterLag_ = alignment.afterLag;
    beforeGainDb_ = alignment.beforeGainDb;
    afterGainDb_ = alignment.afterGainDb;
    beforeGain_.store(static_cast<float>(juce::Decibels::decibelsToGain(beforeGainDb_)));
    afterGain_.store(static_cast<float>(juce::Decibels::decibelsToGain(afterGainDb_)));
    return true;
}

void MixComparison::unload()
{
    stop();
    before_.transport.setSource(nullptr);
    afterSide_.transport.setSource(nullptr);
    before_.source.reset();
    afterSide_.source.reset();
}

void MixComparison::play(double seconds, bool after)
{
    if (before_.source == nullptr || afterSide_.source == nullptr)
        return;
    // The song playing would be heard with its own render, the same sound twice.
    const auto songPlays =
        (clock_ != nullptr && clock_->isPlaying()) || (state_ != nullptr && state_->transport().playing);
    if (bus_ != nullptr && songPlays)
        static_cast<void>(bus_->execute(std::make_unique<domain::TransportStop>()));
    select(after);
    heardAfter_.store(after ? 1.0f : 0.0f,
                      std::memory_order_relaxed); // a start is heard at once, not faded in
    for (int side = 0; side < 2; ++side)
    {
        heardSum_[side].store(0.0);
        heardCount_[side].store(0);
    }
    before_.transport.setPosition(seconds);
    afterSide_.transport.setPosition(seconds);
    before_.transport.start();
    afterSide_.transport.start();
}

void MixComparison::stop()
{
    before_.transport.stop();
    afterSide_.transport.stop();
}

void MixComparison::onExecuted(const domain::Receipt& receipt)
{
    if (receipt.type == domain::TransportPlay::commandType)
        silencedBySong();
}

void MixComparison::silencedBySong()
{
    if (!playing())
        return;
    stop();
    if (onStoppedBySong)
        onStoppedBySong();
}

void MixComparison::silenceAll()
{
    for (auto* comparison : live())
        comparison->silencedBySong();
}

std::vector<MixComparison*>& MixComparison::live()
{
    static std::vector<MixComparison*> all;
    return all;
}

bool MixComparison::playing() const
{
    return before_.transport.isPlaying();
}

double MixComparison::heardRmsDb(bool after) const noexcept
{
    const auto side = after ? 1 : 0;
    const auto count = heardCount_[side].load();
    if (count == 0)
        return -100.0;
    const auto meanSquare = heardSum_[side].load() / static_cast<double>(count);
    return meanSquare > 0.0 ? 10.0 * std::log10(meanSquare) : -100.0;
}

void MixComparison::audioDeviceIOCallbackWithContext(const float* const* inputs,
                                                     int inputCount,
                                                     float* const* outputs,
                                                     int outputCount,
                                                     int samples,
                                                     const juce::AudioIODeviceCallbackContext& context)
{
    juce::ignoreUnused(inputs, inputCount, context);
    juce::AudioBuffer<float> view{outputs, outputCount, samples};
    view.clear();
    // Read on after a stop: AudioTransportSource::stop waits, up to 1 s each, for the block that sees it
    // stopped, and that block fades it out. Returning here when stopped made « Garder » hold the message
    // thread 2.5 s. A stopped source gives silence and costs nothing.
    const bool playing = before_.transport.isPlaying();

    // Both advance together, whichever is heard: switching never jumps.
    const bool after = after_.load(std::memory_order_relaxed);
    // The renders are stereo, and go to the first two outputs, where the song
    // goes (Tracktion's default « Output channel 1 + 2 »). A card with more
    // outputs — the speakers of the reference laptop declare eight — used to
    // be skipped whole, block after block: the comparison was silent there.
    // The others stay silent.
    const auto heard = std::min(outputCount, stereo);
    const auto current = heardAfter_.load(std::memory_order_relaxed);
    const auto target = after ? 1.0f : 0.0f;
    const auto reach = fadeStep_ * static_cast<float>(samples);
    const auto moved =
        target > current ? std::min(target, current + reach) : std::max(target, current - reach);
    for (auto* side : {&before_, &afterSide_})
    {
        if (side->scratch.getNumSamples() < samples)
            continue; // sized in audioDeviceAboutToStart; a larger block is skipped, never allocated here
        juce::AudioBuffer<float> into{side->scratch.getArrayOfWritePointers(), stereo, samples};
        side->transport.getNextAudioBlock(juce::AudioSourceChannelInfo{&into, 0, samples});
        // A switch crosses over fadeSeconds: the share of the after moves to the side chosen, both mixed.
        const auto index = side == &afterSide_ ? 1 : 0;
        const auto gain = index == 1 ? afterGain_.load() : beforeGain_.load();
        const auto from = index == 1 ? current : 1.0f - current;
        const auto to = index == 1 ? moved : 1.0f - moved;
        for (int channel = 0; channel < heard; ++channel)
            view.addFromWithRamp(channel, 0, into.getReadPointer(channel), samples, gain * from, gain * to);
    }
    heardAfter_.store(moved, std::memory_order_relaxed);
    if (!playing)
        return;
    double sum = 0.0;
    for (int channel = 0; channel < heard; ++channel)
    {
        const auto rms = view.getRMSLevel(channel, 0, samples);
        sum += static_cast<double>(rms) * rms * samples;
    }
    const auto index = after ? 1 : 0;
    heardSum_[index].store(heardSum_[index].load() + sum / std::max(1, heard));
    heardCount_[index].store(heardCount_[index].load() + samples);
}

void MixComparison::audioDeviceAboutToStart(juce::AudioIODevice* device)
{
    const auto block = device->getCurrentBufferSizeSamples();
    const auto rate = device->getCurrentSampleRate();
    for (auto* side : {&before_, &afterSide_})
    {
        side->scratch.setSize(stereo, std::max(block, smallestScratch));
        side->transport.prepareToPlay(block, rate);
    }
    fadeStep_ = static_cast<float>(1.0 / std::max(1.0, fadeSeconds * rate));
}

void MixComparison::audioDeviceStopped()
{
    before_.transport.releaseResources();
    afterSide_.transport.releaseResources();
}

} // namespace daw::app
