// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/engine/SampleIndex.h"

#include "daw/domain/serialization/Json.h"

#include <juce_audio_formats/juce_audio_formats.h>

#include <algorithm>
#include <cmath>
#include <map>
#include <mutex>
#include <thread>

namespace daw::engine
{
namespace
{

// The longest a sample is read: a one-shot, not a song. A loop of minutes
// would be measured on its first ten seconds.
constexpr double longestSeconds = 10.0;

std::string shapeText(const std::array<std::uint8_t, SampleIndex::shapeSize>& shape)
{
    static constexpr std::string_view digits{"0123456789abcdef"};
    std::string text;
    text.reserve(shape.size() * 2);
    for (const auto level : shape)
    {
        text.push_back(digits[level >> 4]);
        text.push_back(digits[level & 15]);
    }
    return text;
}

void readShape(std::string_view text, std::array<std::uint8_t, SampleIndex::shapeSize>& shape)
{
    if (text.size() != shape.size() * 2)
        return;
    const auto digit = [](char c) { return c <= '9' ? c - '0' : c - 'a' + 10; };
    for (std::size_t at = 0; at < shape.size(); ++at)
        shape[at] = static_cast<std::uint8_t>(digit(text[at * 2]) * 16 + digit(text[at * 2 + 1]));
}

// The largest peak of each part of what was read.
std::array<std::uint8_t, SampleIndex::shapeSize>
shapeOf(const float* left, const float* right, std::size_t count)
{
    std::array<std::uint8_t, SampleIndex::shapeSize> shape{};
    for (std::size_t part = 0; part < shape.size() && count > 0; ++part)
    {
        const auto from = part * count / shape.size();
        const auto to = std::max(from + 1, (part + 1) * count / shape.size());
        float peak = 0.0f;
        for (auto at = from; at < std::min(to, count); ++at)
            peak = std::max({peak, std::abs(left[at]), std::abs(right[at])});
        shape[part] = static_cast<std::uint8_t>(std::lround(std::min(peak, 1.0f) * 255.0f));
    }
    return shape;
}

// The file: this line, then one sample a line, still one JSON document. A sample
// at a time, because a tree of all of them takes 650 MB for 44 000 samples.
std::string headerOf()
{
    return "{\"measureVersion\":" + std::to_string(SampleIndex::measureVersion) + ",\"samples\":[\n";
}

domain::Value entryValue(const SampleIndex::Entry& entry)
{
    return domain::Value::object(
        {{"path", domain::Value{entry.path}},
         {"bytes", domain::Value{entry.bytes}},
         {"modified", domain::Value{entry.modifiedMs}},
         {"seconds", domain::Value{entry.seconds}},
         {"loop", domain::Value{entry.loop.loop}},
         {"bpm", entry.loop.bpm ? domain::Value{*entry.loop.bpm} : domain::Value{}},
         {"keyTonic",
          entry.loop.key ? domain::Value{static_cast<std::int64_t>(entry.loop.key->tonic)} : domain::Value{}},
         {"keyMinor",
          entry.loop.key ? domain::Value{entry.loop.key->mode == domain::generation::Mode::minor}
                         : domain::Value{}},
         {"shape", domain::Value{shapeText(entry.shape)}},
         {"role",
          entry.role ? domain::Value{std::string{domain::kit::nameOf(*entry.role)}} : domain::Value{}},
         {"roleToken",
          entry.role ? domain::Value{std::string{domain::kit::tokenOf(*entry.role)}} : domain::Value{}},
         {"features", entry.features.toValue()}});
}

} // namespace

SampleIndex::SampleIndex(juce::File store)
    : store_{std::move(store)}
{
}

std::optional<SampleIndex::Entry> SampleIndex::measureFile(const juce::File& file)
{
    juce::AudioFormatManager formats;
    formats.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> reader{formats.createReaderFor(file)};
    if (reader == nullptr || reader->lengthInSamples <= 0 || reader->sampleRate <= 0.0)
        return std::nullopt;

    const auto count = static_cast<int>(std::min<juce::int64>(
        reader->lengthInSamples, static_cast<juce::int64>(longestSeconds * reader->sampleRate)));
    juce::AudioBuffer<float> buffer{static_cast<int>(std::max(1U, std::min(2U, reader->numChannels))), count};
    if (!reader->read(&buffer, 0, count, 0, true, buffer.getNumChannels() > 1))
        return std::nullopt;

    Entry entry;
    entry.path = file.getFullPathName().toStdString();
    entry.bytes = file.getSize();
    entry.modifiedMs = file.getLastModificationTime().toMilliseconds();
    const auto* left = buffer.getReadPointer(0);
    const auto* right = buffer.getNumChannels() > 1 ? buffer.getReadPointer(1) : left;
    entry.features = domain::kit::measure(left, right, static_cast<std::size_t>(count), reader->sampleRate);
    entry.role = domain::kit::roleOf(entry.path, entry.features);
    entry.seconds = static_cast<double>(reader->lengthInSamples) / reader->sampleRate;
    entry.loop = domain::kit::readLoop(entry.path,
                                       entry.features,
                                       left,
                                       right,
                                       static_cast<std::size_t>(count),
                                       reader->sampleRate,
                                       entry.seconds);
    entry.shape = shapeOf(left, right, static_cast<std::size_t>(count));
    return entry;
}

std::vector<SampleIndex::Entry> SampleIndex::read() const
{
    std::vector<Entry> entries;
    if (!store_.existsAsFile())
        return entries;
    juce::MemoryBlock file;
    if (!store_.loadFileAsData(file))
        return entries;
    const std::string_view text{static_cast<const char*>(file.getData()), file.getSize()};
    const auto header = headerOf();
    if (!text.starts_with(header))
        return entries; // another measure, or nothing readable: measured again

    entries.reserve(static_cast<std::size_t>(std::count(text.begin(), text.end(), '\n')));
    for (auto at = header.size(); at < text.size();)
    {
        const auto end = std::min(text.find('\n', at), text.size());
        auto line = text.substr(at, end - at);
        at = end + 1;
        if (line.ends_with(','))
            line.remove_suffix(1);
        const auto parsed = domain::json::read(line);
        if (!parsed)
            continue; // the closing line, or one sample damaged: measured again alone
        const auto& item = parsed.value();
        Entry entry;
        const auto path = item.stringAt("path");
        const auto bytes = item.intAt("bytes");
        const auto modified = item.intAt("modified");
        const auto* features = item.find("features");
        if (!path || !bytes || !modified || features == nullptr)
            continue;
        auto measured = domain::kit::Features::fromValue(*features);
        if (!measured)
            continue;
        entry.path = path.value();
        entry.bytes = bytes.value();
        entry.modifiedMs = modified.value();
        entry.features = measured.value();
        // The role read again from the path and the measure, never the one written then: when
        // kit::roleOf changes, a library measured before takes the new roles without being measured again.
        entry.role = domain::kit::roleOf(entry.path, entry.features);
        if (const auto seconds = item.doubleAt("seconds"); seconds)
            entry.seconds = seconds.value();
        if (const auto loop = item.boolAt("loop"); loop)
            entry.loop.loop = loop.value();
        if (const auto bpm = item.doubleAt("bpm"); bpm)
            entry.loop.bpm = bpm.value();
        if (const auto tonic = item.intAt("keyTonic"); tonic)
        {
            const auto minor = item.boolAt("keyMinor");
            entry.loop.key = domain::generation::Key{
                static_cast<int>(tonic.value()),
                minor && minor.value() ? domain::generation::Mode::minor : domain::generation::Mode::major};
        }
        if (const auto shape = item.stringAt("shape"); shape)
            readShape(shape.value(), entry.shape);
        entries.push_back(std::move(entry));
    }
    return entries;
}

void SampleIndex::save(const std::vector<Entry>& entries) const
{
    auto text = headerOf();
    for (std::size_t at = 0; at < entries.size(); ++at)
    {
        text += domain::json::write(entryValue(entries[at]));
        text += at + 1 < entries.size() ? ",\n" : "\n";
    }
    text += "]}\n";
    static_cast<void>(store_.getParentDirectory().createDirectory());
    static_cast<void>(store_.replaceWithData(text.data(), text.size()));
}

SampleIndex::Built SampleIndex::build(const std::vector<juce::File>& files,
                                      const std::atomic<bool>& cancelled,
                                      const std::function<void(std::size_t, std::size_t)>& progress,
                                      int threads,
                                      const std::function<void()>& onEachThread)
{
    const auto started = juce::Time::getMillisecondCounterHiRes();
    Built built;
    built.entries.resize(files.size());

    // What is already known, by path: kept when the size and the date agree.
    std::map<std::string, Entry> known;
    for (auto& entry : read())
        known.emplace(entry.path, std::move(entry));

    std::vector<std::size_t> toMeasure;
    std::vector<bool> filled(files.size(), false);
    for (std::size_t index = 0; index < files.size(); ++index)
    {
        const auto path = files[index].getFullPathName().toStdString();
        const auto found = known.find(path);
        if (found != known.end() && found->second.bytes == files[index].getSize() &&
            found->second.modifiedMs == files[index].getLastModificationTime().toMilliseconds())
        {
            built.entries[index] = found->second;
            filled[index] = true;
            ++built.reused;
        }
        else
            toMeasure.push_back(index);
    }

    // Every sample known so far, in the order of the files: what a checkpoint
    // and the end of a build both write. `counting` is held by the caller.
    const auto knownSoFar = [&]
    {
        std::vector<Entry> kept;
        kept.reserve(files.size());
        for (std::size_t index = 0; index < files.size(); ++index)
            if (filled[index])
                kept.push_back(built.entries[index]);
        return kept;
    };

    std::atomic<std::size_t> next{0};
    std::atomic<std::size_t> done{built.reused};
    std::mutex counting;
    std::size_t sinceCheckpoint = 0;
    std::mutex saving; // two checkpoints never write the file at once
    const auto work = [&]
    {
        if (onEachThread)
            onEachThread();
        while (!cancelled.load())
        {
            const auto at = next.fetch_add(1);
            if (at >= toMeasure.size())
                return;
            const auto index = toMeasure[at];
            auto measured = measureFile(files[index]);
            std::vector<Entry> checkpoint;
            {
                const std::scoped_lock lock{counting};
                if (measured)
                {
                    built.entries[index] = std::move(*measured);
                    filled[index] = true;
                    ++built.measured;
                }
                else
                    ++built.unreadable;
                if (++sinceCheckpoint >= checkpointEvery)
                {
                    sinceCheckpoint = 0;
                    checkpoint = knownSoFar();
                }
            }
            if (!checkpoint.empty())
            {
                const std::scoped_lock lock{saving};
                save(checkpoint);
            }
            const auto now = done.fetch_add(1) + 1;
            if (progress)
                progress(now, files.size());
        }
    };
    std::vector<std::thread> workers;
    const auto count = std::max(1, threads);
    for (int each = 1; each < count; ++each)
        workers.emplace_back(work);
    work();
    for (auto& worker : workers)
        worker.join();

    built.cancelled = cancelled.load();
    // What could not be read is left out, in the file and in the library.
    built.entries = knownSoFar();
    if (!built.cancelled)
        save(built.entries);
    built.seconds = (juce::Time::getMillisecondCounterHiRes() - started) / 1000.0;
    return built;
}

std::vector<domain::kit::Sample> SampleIndex::library(const Built& built)
{
    std::vector<domain::kit::Sample> samples;
    for (const auto& entry : built.entries)
        if (entry.role)
            samples.push_back(domain::kit::Sample{entry.path, *entry.role, entry.features});
    return samples;
}

} // namespace daw::engine
