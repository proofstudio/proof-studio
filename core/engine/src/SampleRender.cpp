// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/engine/SampleRender.h"

#include "daw/domain/serialization/Json.h"

#include <juce_events/juce_events.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <optional>
#include <vector>

// Signalsmith Stretch (MIT), header only, read with its warnings silenced.
// clang-format off
#include <3rd_party/choc/choc/platform/choc_DisableAllWarnings.h>
#include <tracktion_engine/3rd_party/signalsmith-stretch/signalsmith-stretch.h>
#include <3rd_party/choc/choc/platform/choc_ReenableAllWarnings.h>
// clang-format on

// libsamplerate is compiled once by Tracktion, inside this namespace
// (tracktion_engine_playback.cpp); only its declarations are read here.
namespace tracktion::src
{
#include <3rd_party/libsamplerate/samplerate.h>
} // namespace tracktion::src

namespace daw::engine
{
namespace
{

namespace sample = domain::sample;

// Changed whenever the same edit would render other samples: the old files
// are then never read again.
constexpr int renderVersion = 1;
constexpr double declickSeconds = 0.001;

bool near(double value, double target)
{
    return std::abs(value - target) < 1.0e-9;
}

int samplesOf(double seconds, double sampleRate)
{
    return static_cast<int>(std::lround(std::max(0.0, seconds) * sampleRate));
}

// The square of a straight line, from silence to the full sound: heard as an
// even fade, where a straight gain seems to jump at the end.
void fade(juce::AudioBuffer<float>& buffer, int from, int length, bool rising)
{
    for (int index = 0; index < length; ++index)
    {
        const auto line =
            static_cast<float>(rising ? index : length - 1 - index) / static_cast<float>(length);
        for (int channel = 0; channel < buffer.getNumChannels(); ++channel)
            buffer.getWritePointer(channel)[from + index] *= line * line;
    }
}

juce::AudioBuffer<float> resampled(const juce::AudioBuffer<float>& kept, double rate)
{
    const auto channels = kept.getNumChannels();
    const auto frames = kept.getNumSamples();
    const auto wanted = std::max(1, static_cast<int>(std::lround(frames / rate)));

    std::vector<float> in(static_cast<std::size_t>(frames * channels));
    for (int frame = 0; frame < frames; ++frame)
        for (int channel = 0; channel < channels; ++channel)
            in[static_cast<std::size_t>(frame * channels + channel)] = kept.getSample(channel, frame);
    std::vector<float> out(static_cast<std::size_t>(wanted * channels), 0.0f);

    tracktion::src::SRC_DATA data{};
    data.data_in = in.data();
    data.data_out = out.data();
    data.input_frames = frames;
    data.output_frames = wanted;
    data.end_of_input = 1;
    data.src_ratio = 1.0 / rate;
    juce::AudioBuffer<float> result(channels, wanted);
    result.clear();
    if (tracktion::src::src_simple(&data, tracktion::src::SRC_SINC_BEST_QUALITY, channels) != 0)
        return result;

    for (int frame = 0; frame < static_cast<int>(data.output_frames_gen); ++frame)
        for (int channel = 0; channel < channels; ++channel)
            result.setSample(channel, frame, out[static_cast<std::size_t>(frame * channels + channel)]);
    return result;
}

// The same sound in `wanted` samples, its pitch kept.
juce::AudioBuffer<float> stretched(const juce::AudioBuffer<float>& kept, double sampleRate, int wanted)
{
    const auto channels = kept.getNumChannels();
    const auto frames = kept.getNumSamples();
    const auto factor = static_cast<double>(wanted) / static_cast<double>(frames);

    signalsmith::stretch::SignalsmithStretch<float> stretcher;
    stretcher.presetDefault(channels, static_cast<float>(sampleRate));

    // The stretcher reads a whole window before it says anything: a sound
    // shorter than that is given silence after it, stretched with it, and the
    // silence is cut off again.
    const auto padded = std::max(frames, stretcher.outputSeekLength(static_cast<float>(1.0 / factor)) + 1);
    const auto paddedOut = std::max(wanted, static_cast<int>(std::lround(padded * factor)));
    juce::AudioBuffer<float> in(channels, padded);
    in.clear();
    for (int channel = 0; channel < channels; ++channel)
        in.copyFrom(channel, 0, kept, channel, 0, frames);
    juce::AudioBuffer<float> out(channels, paddedOut);
    out.clear();

    static_cast<void>(
        stretcher.exact(in.getArrayOfReadPointers(), padded, out.getArrayOfWritePointers(), paddedOut));
    out.setSize(channels, wanted, true);
    return out;
}

} // namespace

juce::AudioBuffer<float> renderSampleEdit(const juce::AudioBuffer<float>& file,
                                          double sampleRate,
                                          const sample::SampleEdit& edit,
                                          double projectBpm)
{
    const auto channels = file.getNumChannels();
    const auto total = file.getNumSamples();
    const auto first = std::clamp(samplesOf(edit.startSeconds, sampleRate), 0, total);
    const auto last =
        edit.endSeconds > 0.0 ? std::clamp(samplesOf(edit.endSeconds, sampleRate), first, total) : total;

    juce::AudioBuffer<float> sound(channels, last - first);
    for (int channel = 0; channel < channels; ++channel)
        sound.copyFrom(channel, 0, file, channel, first, last - first);
    if (edit.reverse)
        sound.reverse(0, sound.getNumSamples());

    // The fades in the order they are heard, so reversed the fade in is what
    // was the end of the part kept; a cut inside the file never clicks.
    const auto length = sound.getNumSamples();
    const auto declick = samplesOf(declickSeconds, sampleRate);
    const auto cutAtFirstHeard = edit.reverse ? last < total : first > 0;
    const auto cutAtLastHeard = edit.reverse ? first > 0 : last < total;
    auto fadeIn = std::max(samplesOf(edit.fadeInSeconds, sampleRate), cutAtFirstHeard ? declick : 0);
    auto fadeOut = std::max(samplesOf(edit.fadeOutSeconds, sampleRate), cutAtLastHeard ? declick : 0);
    fadeIn = std::min(fadeIn, length);
    fadeOut = std::min(fadeOut, length - fadeIn);
    fade(sound, 0, fadeIn, true);
    fade(sound, length - fadeOut, fadeOut, false);

    if (edit.resample)
    {
        if (const auto rate = sample::playbackRate(edit, projectBpm); !near(rate, 1.0))
            sound = resampled(sound, rate);
    }
    else if (const auto factor = sample::timeFactor(edit, projectBpm);
             !near(factor, 1.0) || !near(edit.pitchCents, 0.0))
    {
        // The pitch by resampling, exact to the cent, where the stretcher's own
        // transposition strays by ten (measured on an 808 and a voice); then
        // the stretcher gives the length back, its pitch kept.
        const auto wanted = std::max(1, static_cast<int>(std::lround(sound.getNumSamples() * factor)));
        if (const auto speed = std::pow(2.0, edit.pitchCents / 1200.0); !near(speed, 1.0))
            sound = resampled(sound, speed);
        if (sound.getNumSamples() != wanted)
            sound = stretched(sound, sampleRate, wanted);
    }

    if (edit.normalize)
    {
        if (const auto peak = sound.getMagnitude(0, sound.getNumSamples()); peak > 1.0e-9f)
            sound.applyGain(1.0f / peak);
    }
    return sound;
}

std::string sampleEditKey(const sample::SampleEdit& edit, double projectBpm)
{
    // Only the speed of a stretch comes from the project: two tempos that make
    // no difference to the sound make no difference to its name.
    char factor[32];
    std::snprintf(factor, sizeof(factor), "%.9g", sample::timeFactor(edit, projectBpm));
    const auto text =
        domain::json::write(edit.toValue()) + "|" + factor + "|" + std::to_string(renderVersion);

    std::uint64_t hash = 14695981039346656037ULL; // FNV-1a
    for (const auto c : text)
    {
        hash ^= static_cast<unsigned char>(c);
        hash *= 1099511628211ULL;
    }
    char hex[17];
    std::snprintf(hex, sizeof(hex), "%016llx", static_cast<unsigned long long>(hash));
    return hex;
}

juce::File renderedSamplePath(const juce::File& source, const sample::SampleEdit& edit, double projectBpm)
{
    return source.getSiblingFile(source.getFileNameWithoutExtension() + "-" +
                                 juce::String{sampleEditKey(edit, projectBpm)} + ".wav");
}

juce::File renderedSampleFile(juce::AudioFormatManager& formats,
                              const juce::File& source,
                              const sample::SampleEdit& edit,
                              double projectBpm)
{
    const auto rendered = renderedSamplePath(source, edit, projectBpm);
    if (rendered.existsAsFile())
        return rendered;

    std::unique_ptr<juce::AudioFormatReader> reader{formats.createReaderFor(source)};
    if (reader == nullptr || reader->lengthInSamples <= 0)
        return {};
    juce::AudioBuffer<float> file(static_cast<int>(reader->numChannels),
                                  static_cast<int>(reader->lengthInSamples));
    if (!reader->read(&file, 0, file.getNumSamples(), 0, true, true))
        return {};
    const auto sampleRate = reader->sampleRate;
    reader.reset();

    const auto sound = renderSampleEdit(file, sampleRate, edit, projectBpm);

    // Only a whole file takes the name it is looked for by. A name of its own: the session's projection, an
    // export's copy and the page of the sample may render the same sound at once.
    const auto partial = rendered.getSiblingFile(
        rendered.getFileName() + "." +
        juce::String::toHexString(juce::Random::getSystemRandom().nextInt64()) + ".partiel");
    bool written = false;
    {
        std::unique_ptr<juce::OutputStream> stream = std::make_unique<juce::FileOutputStream>(partial);
        juce::WavAudioFormat wav;
        auto writer = wav.createWriterFor(
            stream,
            juce::AudioFormatWriterOptions{}
                .withSampleRate(sampleRate)
                .withNumChannels(sound.getNumChannels())
                .withBitsPerSample(32)
                .withSampleFormat(juce::AudioFormatWriterOptions::SampleFormat::floatingPoint));
        written = writer != nullptr && writer->writeFromAudioSampleBuffer(sound, 0, sound.getNumSamples());
    }
    // Another render of the same sound got there first: its file is the same sound.
    written = written && (rendered.existsAsFile() || partial.moveFileTo(rendered) || rendered.existsAsFile());
    static_cast<void>(partial.deleteFile());
    return written ? rendered : juce::File{};
}

SampleRenders::SampleRenders(juce::AudioFormatManager& formats, std::function<void()> ready)
    : juce::Thread{"Proof samples"}
    , formats_{formats}
    , ready_{std::move(ready)}
{
    startThread(juce::Thread::Priority::low);
}

SampleRenders::~SampleRenders()
{
    *alive_ = false;
    signalThreadShouldExit();
    notify();
    // A render under way finishes: renderedSampleFile writes beside and renames only a whole file.
    stopThread(-1);
}

juce::File SampleRenders::fileOrAsk(const juce::File& source,
                                    const sample::SampleEdit& edit,
                                    double projectBpm,
                                    bool* asked)
{
    if (asked != nullptr)
        *asked = false;
    const auto target = renderedSamplePath(source, edit, projectBpm);
    if (target.existsAsFile())
        return target;
    {
        const std::scoped_lock hold{lock_};
        // A sound that could not be rendered is not asked again: each ready would reconcile, and ask again.
        if (failed_.count(target.getFullPathName()) != 0)
            return {};
        if (asked_.insert(target.getFullPathName()).second)
            jobs_.push_back(Job{source, edit, projectBpm, target});
    }
    if (asked != nullptr)
        *asked = true;
    notify();
    return {};
}

bool SampleRenders::busy() const
{
    const std::scoped_lock hold{lock_};
    return !asked_.empty();
}

void SampleRenders::run()
{
    while (!threadShouldExit())
    {
        std::optional<Job> job;
        {
            const std::scoped_lock hold{lock_};
            if (!jobs_.empty())
            {
                job = std::move(jobs_.front());
                jobs_.pop_front();
            }
        }
        if (!job.has_value())
        {
            wait(-1);
            continue;
        }
        const auto made = renderedSampleFile(formats_, job->source, job->edit, job->bpm);
        {
            const std::scoped_lock hold{lock_};
            asked_.erase(job->target.getFullPathName());
            if (made == juce::File{})
                failed_.insert(job->target.getFullPathName());
        }
        juce::MessageManager::callAsync(
            [alive = alive_, ready = ready_]
            {
                if (*alive && ready)
                    ready();
            });
    }
}

} // namespace daw::engine
