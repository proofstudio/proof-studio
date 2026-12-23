// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "AudioTake.h"

#include "daw/domain/Tr.h"
#include "daw/domain/live/Router.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace daw::app
{
namespace
{

constexpr double highestRate = 192000.0;
constexpr int injectedEveryMs = 10;

// The FIFO between the capture thread and the disk: two seconds at 48 kHz, so
// that a disk that stalls for a moment loses nothing.
constexpr int fifoSamples = 1 << 17;

// No input left, and none counted: JUCE keeps two input channels counted otherwise, and the next change of
// driver would open Windows' default microphone in the engine for good (a Bluetooth headset in call quality).
juce::AudioDeviceManager::AudioDeviceSetup withoutInput(juce::AudioDeviceManager::AudioDeviceSetup setup)
{
    setup.inputDeviceName = {};
    setup.inputChannels.clear();
    setup.useDefaultInputChannels = false;
    return setup;
}

} // namespace

AudioTake::AudioTake()
{
#if JUCE_WINDOWS
    type_.reset(juce::AudioIODeviceType::createAudioIODeviceType_WASAPI(juce::WASAPIDeviceMode::shared));
#endif
}

AudioTake::~AudioTake()
{
    static_cast<void>(close());
}

std::vector<Microphone::Input> AudioTake::inputs() const
{
    // The same list, the same Bluetooth reading as the push-to-talk's.
    return Microphone{}.inputs();
}

bool AudioTake::startWriter(const juce::File& file, double rate, int channels)
{
    static_cast<void>(file.deleteFile());
    std::unique_ptr<juce::OutputStream> stream = file.createOutputStream();
    if (stream == nullptr)
        return false;

    juce::WavAudioFormat wav;
    // 32-bit float: a take that peaks past full scale is kept, not clipped.
    auto writer = wav.createWriterFor(
        stream,
        juce::AudioFormatWriterOptions{}
            .withSampleRate(rate)
            .withNumChannels(channels)
            .withBitsPerSample(32)
            .withSampleFormat(juce::AudioFormatWriterOptions::SampleFormat::floatingPoint));
    if (writer == nullptr)
        return false;

    writerThread_.startThread();
    writer_ = std::make_unique<juce::AudioFormatWriter::ThreadedWriter>(
        writer.release(), writerThread_, fifoSamples);
    if (const auto held = std::exchange(stallMs_, 0); held > 0)
    {
        stall_.ms = held;
        writerThread_.addTimeSliceClient(&stall_);
    }
    file_ = file;
    channels_ = channels;
    return true;
}

bool AudioTake::open(const juce::String& input,
                     const juce::String& monitorOutput,
                     const juce::File& file,
                     juce::String& error,
                     juce::String& notice)
{
    static_cast<void>(close());
    written_.store(0);
    owed_.store(0);
    lost_.store(0);
    firstClock_.store(-1.0);
    peak_.store(0.0f);
    notice.clear();

    if (!injected_.empty())
    {
        rate_.store(injectedRate_);
        inputLatency_ = 0;
        if (!startWriter(file, injectedRate_, 1))
        {
            error = tr("le fichier de la prise ne s'écrit pas");
            return false;
        }
        injectedAt_ = 0;
        openedName_ = tr("fichier injecté");
        open_.store(true);
        startTimer(injectedEveryMs);
        return true;
    }

    if (type_ == nullptr)
    {
        error = tr("pas de micro sur ce système");
        return false;
    }
    if (input.isEmpty())
    {
        error = tr("aucun micro");
        return false;
    }

    if (monitorOutput.isNotEmpty() && openThroughEngine(input, file))
        return true;

    type_->scanForDevices();
    const auto openWith = [this, &input](const juce::String& output) -> juce::String
    {
        device_.reset(type_->createDevice(output, input));
        if (device_ == nullptr)
            return tr("« {1} » n'est plus là", input);
        juce::BigInteger ins;
        ins.setRange(0, std::clamp(device_->getInputChannelNames().size(), 1, 2), true);
        juce::BigInteger outs;
        if (output.isNotEmpty())
            outs.setRange(0, std::clamp(device_->getOutputChannelNames().size(), 1, 2), true);
        const auto opened =
            device_->open(ins, outs, device_->getCurrentSampleRate(), device_->getDefaultBufferSize());
        if (opened.isNotEmpty())
            device_.reset();
        return opened;
    };

    auto opened = openWith(monitorOutput);
    if (opened.isNotEmpty() && monitorOutput.isNotEmpty())
    {
        // The engine holds the output alone (exclusive mode): the take goes
        // on, unheard.
        notice = tr("le retour demande la sortie en mode partagé : prise sans retour");
        opened = openWith({});
    }
    if (opened.isNotEmpty() || device_ == nullptr)
    {
        error =
            tr("« {1} » ne s'ouvre pas ({2}) — l'accès au micro est-il permis dans les réglages de Windows ?",
               input,
               opened);
        return false;
    }

    const auto rate = std::min(device_->getCurrentSampleRate(), highestRate);
    const auto channels = std::clamp(device_->getActiveInputChannels().countNumberOfSetBits(), 1, 2);
    rate_.store(rate);
    inputLatency_ = device_->getInputLatencyInSamples();
    if (!startWriter(file, rate, channels))
    {
        device_->close();
        device_.reset();
        error = tr("le fichier de la prise ne s'écrit pas");
        return false;
    }

    openedName_ = input;
    open_.store(true);
    device_->start(this);
    return true;
}

bool AudioTake::openThroughEngine(const juce::String& input, const juce::File& file)
{
    auto* type = engine_ != nullptr ? engine_->getCurrentDeviceTypeObject() : nullptr;
    // Not in exclusive mode (another device would take the output from the engine), nor without an output
    // open (the microphone would become the engine's device).
    if (type == nullptr || type->getTypeName().containsIgnoreCase("exclusive") ||
        engine_->getCurrentAudioDevice() == nullptr || !type->getDeviceNames(true).contains(input))
        return false;

    before_ = engine_->getAudioDeviceSetup();
    if (before_.outputDeviceName.isEmpty())
        return false;
    auto setup = before_;
    setup.inputDeviceName = input;
    // Asked by number: the engine's manager was made with no input, and its default is then none.
    setup.useDefaultInputChannels = false;
    setup.inputChannels.clear();
    setup.inputChannels.setRange(0, 2, true);
    const auto from = juce::Time::getMillisecondCounterHiRes();
    const auto error = engine_->setAudioDeviceSetup(setup, true);
    auto* device = engine_->getCurrentAudioDevice();
    if (error.isNotEmpty() || device == nullptr || device->getActiveInputChannels().isZero())
    {
        juce::Logger::writeToLog(juce::String::fromUTF8("jeu: le retour par le moteur refusé (« ") + input +
                                 juce::String::fromUTF8(" » : ") + error +
                                 juce::String::fromUTF8(") : un appareil à part"));
        // From the setup kept before: a refusal has already closed the engine's device and emptied its
        // output.
        static_cast<void>(engine_->setAudioDeviceSetup(withoutInput(before_), true));
        return false;
    }

    const auto rate = std::min(device->getCurrentSampleRate(), highestRate);
    const auto channels = std::clamp(device->getActiveInputChannels().countNumberOfSetBits(), 1, 2);
    rate_.store(rate);
    inputLatency_ = device->getInputLatencyInSamples();
    if (!startWriter(file, rate, channels))
    {
        static_cast<void>(engine_->setAudioDeviceSetup(withoutInput(before_), true));
        return false;
    }
    juce::Logger::writeToLog(juce::String::fromUTF8("jeu: le retour par le moteur : « ") + input +
                             juce::String::fromUTF8(" » ouverte dans sa carte en ") +
                             juce::String(juce::Time::getMillisecondCounterHiRes() - from, 0) +
                             juce::String::fromUTF8(" ms, entrée annoncée ") +
                             juce::String(1000.0 * inputLatency_ / rate, 1) + " ms");
    openedName_ = input;
    throughEngine_ = true;
    open_.store(true);
    engine_->addAudioCallback(this);
    return true;
}

AudioTake::Recorded AudioTake::close()
{
    stopTimer();
    if (std::exchange(throughEngine_, false) && engine_ != nullptr)
    {
        // The setup from before the take (its rate and buffer: a coupled device takes the larger of the two),
        // unless the keeper moved the output during the take: that output stays where it went.
        engine_->removeAudioCallback(this);
        const auto now = engine_->getAudioDeviceSetup();
        const auto back = now.outputDeviceName == before_.outputDeviceName ? before_ : now;
        static_cast<void>(engine_->setAudioDeviceSetup(withoutInput(back), true));
    }
    if (device_ != nullptr)
    {
        device_->stop();
        device_->close();
        device_.reset();
    }
    open_.store(false);

    // The silence still owed, written as the FIFO empties: the file is as
    // long as the take was.
    for (int tries = 0; writer_ != nullptr && !payOwedSilence() && tries < 500; ++tries)
        juce::Thread::sleep(10);

    // The writer flushes what its FIFO still holds and closes the file.
    writer_.reset();
    writerThread_.removeTimeSliceClient(&stall_);
    writerThread_.stopThread(2000);

    Recorded recorded;
    recorded.file = std::exchange(file_, juce::File{});
    recorded.rate = rate_.load();
    recorded.samples = written_.exchange(0);
    recorded.lostSamples = lost_.exchange(0);
    recorded.missingSamples = owed_.exchange(0);

    // What the disk holds, read back: a write that failed (a full disk) is
    // a file shorter than the take, never silent.
    if (recorded.file != juce::File{} && recorded.samples > 0)
    {
        juce::WavAudioFormat wav;
        if (const std::unique_ptr<juce::AudioFormatReader> reader{
                wav.createReaderFor(recorded.file.createInputStream().release(), true)};
            reader != nullptr)
            recorded.missingSamples = std::max<std::int64_t>(
                0, recorded.samples - static_cast<std::int64_t>(reader->lengthInSamples));
        else
            recorded.missingSamples = recorded.samples;
    }
    if (const auto first = firstClock_.exchange(-1.0); first >= 0.0)
        recorded.firstClock = first;
    return recorded;
}

double AudioTake::seconds() const noexcept
{
    return static_cast<double>(written_.load()) / rate_.load();
}

float AudioTake::takePeakDb() noexcept
{
    const auto peak = peak_.exchange(0.0f);
    return peak > 0.0f ? 20.0f * std::log10(peak) : -100.0f;
}

void AudioTake::injectForTest(std::vector<float> samples, double rate)
{
    injected_ = std::move(samples);
    injectedRate_ = rate;
}

void AudioTake::write(const float* const* channels,
                      int numChannels,
                      int numSamples,
                      double latencySeconds) noexcept
{
    if (!open_.load(std::memory_order_relaxed) || numChannels <= 0 || numSamples <= 0 || writer_ == nullptr)
        return;

    // The first block: when its first sample reached the microphone.
    if (firstClock_.load(std::memory_order_relaxed) < 0.0)
    {
        const auto rate = rate_.load(std::memory_order_relaxed);
        firstClock_.store(domain::live::now() - static_cast<double>(numSamples) / rate - latencySeconds,
                          std::memory_order_relaxed);
    }

    // A mono microphone opened as two channels writes its one channel twice;
    // the file has as many channels as the device gave.
    // The FIFO full (the disk is late): the block is lost, and as much
    // silence is owed in its place, written before the next block that fits,
    // so that what follows is not moved forward in time.
    const float* kept[2]{channels[0], numChannels > 1 ? channels[1] : channels[0]};
    if (!payOwedSilence() || !writer_->write(kept, numSamples))
    {
        owed_.fetch_add(numSamples, std::memory_order_relaxed);
        lost_.fetch_add(numSamples, std::memory_order_relaxed);
    }
    written_.fetch_add(numSamples, std::memory_order_relaxed);

    float peak = peak_.load(std::memory_order_relaxed);
    for (int channel = 0; channel < std::min(numChannels, 2); ++channel)
        if (channels[channel] != nullptr)
        {
            const auto range = juce::FloatVectorOperations::findMinAndMax(channels[channel], numSamples);
            peak = std::max({peak, -range.getStart(), range.getEnd()});
        }
    peak_.store(peak, std::memory_order_relaxed);
}

bool AudioTake::payOwedSilence() noexcept
{
    auto owed = owed_.load(std::memory_order_relaxed);
    const float* zeros[2]{silence_.data(), silence_.data()};
    while (owed > 0)
    {
        const auto count =
            static_cast<int>(std::min<std::int64_t>(owed, static_cast<std::int64_t>(silence_.size())));
        if (!writer_->write(zeros, count))
            break;
        owed -= count;
    }
    owed_.store(owed, std::memory_order_relaxed);
    return owed == 0;
}

void AudioTake::audioDeviceIOCallbackWithContext(const float* const* inputs,
                                                 int numInputs,
                                                 float* const* outputs,
                                                 int numOutputs,
                                                 int numSamples,
                                                 const juce::AudioIODeviceCallbackContext&)
{
    write(inputs,
          numInputs,
          numSamples,
          static_cast<double>(inputLatency_) / rate_.load(std::memory_order_relaxed));

    // « Retour »: what the microphone hears, in the output it was opened
    // with; nothing else is ever written there.
    for (int channel = 0; channel < numOutputs; ++channel)
    {
        if (outputs[channel] == nullptr)
            continue;
        const auto* source = numInputs > 0 ? inputs[std::min(channel, numInputs - 1)] : nullptr;
        if (source != nullptr)
            juce::FloatVectorOperations::copy(outputs[channel], source, numSamples);
        else
            juce::FloatVectorOperations::clear(outputs[channel], numSamples);
    }
}

void AudioTake::audioDeviceAboutToStart(juce::AudioIODevice* device)
{
    if (device != nullptr && device->getCurrentSampleRate() > 0.0)
        rate_.store(std::min(device->getCurrentSampleRate(), highestRate));
}

void AudioTake::audioDeviceStopped() {}

void AudioTake::hiResTimerCallback()
{
    // The injected samples, 10 ms at a time, the way a device hands its blocks.
    if (injectedAt_ >= injected_.size())
        return;
    const auto block = static_cast<std::size_t>(injectedRate_ * injectedEveryMs / 1000.0);
    const auto count = std::min(block, injected_.size() - injectedAt_);
    const float* channel = injected_.data() + injectedAt_;
    write(&channel, 1, static_cast<int>(count), 0.0);
    injectedAt_ += count;
}

} // namespace daw::app
