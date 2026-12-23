// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/domain/serialization/Json.h"
#include "daw/engine/SampleIndex.h"

#include <juce_audio_formats/juce_audio_formats.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <numbers>
#include <random>
#include <vector>

#include <doctest/doctest.h>

using daw::domain::kit::Role;
using daw::engine::SampleIndex;

// The index of the samples: measured once, kept on the machine, read
// back while nothing changed.

namespace
{

constexpr double rate = 48000.0;

void writeWav(const juce::File& file, const std::vector<float>& samples)
{
    static_cast<void>(file.getParentDirectory().createDirectory());
    static_cast<void>(file.deleteFile());
    juce::AudioBuffer<float> buffer{1, static_cast<int>(samples.size())};
    for (std::size_t index = 0; index < samples.size(); ++index)
        buffer.setSample(0, static_cast<int>(index), samples[index]);
    std::unique_ptr<juce::OutputStream> stream = std::make_unique<juce::FileOutputStream>(file);
    juce::WavAudioFormat wav;
    auto writer = wav.createWriterFor(
        stream,
        juce::AudioFormatWriterOptions{}.withSampleRate(rate).withNumChannels(1).withBitsPerSample(24));
    REQUIRE(writer != nullptr);
    REQUIRE(writer->writeFromAudioSampleBuffer(buffer, 0, buffer.getNumSamples()));
}

std::vector<float> tone(double hz, double seconds, double decayDbPerSecond)
{
    std::vector<float> samples(static_cast<std::size_t>(seconds * rate));
    for (std::size_t index = 0; index < samples.size(); ++index)
    {
        const auto t = static_cast<double>(index) / rate;
        samples[index] = static_cast<float>(0.8 * std::pow(10.0, -decayDbPerSecond * t / 20.0) *
                                            std::sin(2.0 * std::numbers::pi * hz * t));
    }
    return samples;
}

std::vector<float> hat(double seconds)
{
    std::vector<float> samples(static_cast<std::size_t>(seconds * rate));
    std::mt19937 random{7};
    std::uniform_real_distribution<float> uniform{-0.5f, 0.5f};
    float previous = 0.0f;
    for (std::size_t index = 0; index < samples.size(); ++index)
    {
        const auto value = uniform(random);
        samples[index] =
            (value - previous) *
            static_cast<float>(std::pow(10.0, -300.0 * static_cast<double>(index) / rate / 20.0));
        previous = value;
    }
    return samples;
}

struct Library
{
    Library()
    {
        writeWav(folder.getChildFile("808/808 A.wav"), tone(55.0, 1.0, 12.0));
        writeWav(folder.getChildFile("Hats/HH 01.wav"), hat(0.12));
        writeWav(folder.getChildFile("Kicks/Kick 01.wav"), tone(60.0, 0.3, 60.0));
        static_cast<void>(folder.getChildFile("Broken/Snare.wav").create());
        static_cast<void>(folder.getChildFile("Broken/Snare.wav").replaceWithText("not audio"));
    }
    ~Library() { static_cast<void>(folder.deleteRecursively()); }

    std::vector<juce::File> files() const
    {
        return {folder.getChildFile("808/808 A.wav"),
                folder.getChildFile("Hats/HH 01.wav"),
                folder.getChildFile("Kicks/Kick 01.wav"),
                folder.getChildFile("Broken/Snare.wav")};
    }

    juce::File folder{juce::File::createTempFile("kitlibrary")};
};

} // namespace

TEST_CASE("The index measures each sample once, keeps it on the machine, and measures again what changed")
{
    Library library;
    SampleIndex index{library.folder.getChildFile("machine/samples-index.json")};
    std::atomic<bool> cancelled{false};

    const auto first = index.build(library.files(), cancelled, {}, 2);
    CHECK(first.measured == 3);
    CHECK(first.unreadable == 1);
    CHECK(first.reused == 0);
    CHECK(index.store().existsAsFile());
    const auto roles = SampleIndex::library(first);
    REQUIRE(roles.size() == 3);
    CHECK(roles[0].role == Role::bass808);
    CHECK(roles[0].features.pitchClass == 9);
    CHECK(roles[1].role == Role::closedHat);
    CHECK(roles[2].role == Role::kick);

    // Nothing changed: read back, nothing measured.
    const auto second = index.build(library.files(), cancelled, {}, 2);
    CHECK(second.measured == 0);
    CHECK(second.reused == 3);
    REQUIRE(second.entries.size() == 3);
    CHECK(second.entries[0].features.pitchClass == 9);
    CHECK(SampleIndex::library(second).size() == 3);

    // One sample replaced by another sound: it alone is measured again.
    writeWav(library.folder.getChildFile("Kicks/Kick 01.wav"), tone(62.0, 0.4, 50.0));
    static_cast<void>(
        library.folder.getChildFile("Kicks/Kick 01.wav")
            .setLastModificationTime(juce::Time::getCurrentTime() + juce::RelativeTime::seconds(5.0)));
    const auto third = index.build(library.files(), cancelled, {}, 2);
    CHECK(third.measured == 1);
    CHECK(third.reused == 2);
}

// Real samples, on the machine that has them, as a real plugin is tried:
//   DAW_TEST_SAMPLES=<a text file, one path a line>
//   DAW_TEST_SAMPLES_STORE=<where the index goes, its folder thrown away after>
TEST_CASE("The index measures real samples at the pace of the browser, and says how long it took")
{
    const auto list = juce::SystemStats::getEnvironmentVariable("DAW_TEST_SAMPLES", {});
    if (list.isEmpty())
    {
        MESSAGE("DAW_TEST_SAMPLES is not set: no real samples to measure");
        return;
    }
    std::vector<juce::File> files;
    for (const auto& line : juce::StringArray::fromLines(juce::File{list}.loadFileAsString()))
        if (line.isNotEmpty())
            files.emplace_back(line);
    REQUIRE_FALSE(files.empty());

    SampleIndex index{juce::File{juce::SystemStats::getEnvironmentVariable("DAW_TEST_SAMPLES_STORE", {})}};
    std::atomic<bool> cancelled{false};
    const auto reading = juce::Time::getMillisecondCounterHiRes();
    const auto kept = index.read().size();
    const auto readSeconds = (juce::Time::getMillisecondCounterHiRes() - reading) / 1000.0;
    // The share of the machine the browser takes behind the work (KitSession).
    const auto built = index.build(files, cancelled, {}, std::max(1, juce::SystemStats::getNumCpus() / 2));

    CHECK(built.measured + built.reused + built.unreadable == files.size());
    MESSAGE(files.size() << " files: " << built.measured << " measured, " << built.reused << " reused, "
                         << built.unreadable << " unreadable, " << built.seconds << " s; " << kept
                         << " read from the file first, " << readSeconds << " s");
}

TEST_CASE("A cancelled build leaves the index on the machine as it was")
{
    Library library;
    SampleIndex index{library.folder.getChildFile("machine/samples-index.json")};
    std::atomic<bool> cancelled{true};
    std::size_t calls = 0;
    const auto built = index.build(library.files(), cancelled, [&](std::size_t, std::size_t) { ++calls; }, 2);
    CHECK(built.cancelled);
    CHECK(built.measured == 0);
    CHECK(calls == 0);
    CHECK_FALSE(index.store().existsAsFile());
}

TEST_CASE("the index keeps what the browser reads, and reads it back without touching the samples")
{
    const auto folder = juce::File::getSpecialLocation(juce::File::tempDirectory)
                            .getNonexistentChildFile("daw-index-browser", "", false);
    const auto loop = folder.getChildFile("Keys 140 Am.wav");
    writeWav(loop, tone(440.0, 3.0, 3.0));

    SampleIndex index{folder.getChildFile("index.json")};
    std::atomic<bool> cancelled{false};
    const auto built = index.build({loop}, cancelled, {}, 1);
    REQUIRE(built.entries.size() == 1);

    const auto read = index.read();
    REQUIRE(read.size() == 1);
    CHECK(read[0].seconds == doctest::Approx(3.0));
    CHECK(read[0].loop.loop);
    CHECK(read[0].loop.bpm == 140.0);
    REQUIRE(read[0].loop.key.has_value());
    CHECK(read[0].loop.key->tonic == 9);
    CHECK(read[0].loop.key->mode == daw::domain::generation::Mode::minor);
    CHECK(read[0].shape == built.entries[0].shape);
    CHECK(*std::max_element(read[0].shape.begin(), read[0].shape.end()) > 100);

    // Nothing measured twice, and read as it was written.
    const auto again = index.build({loop}, cancelled, {}, 1);
    CHECK(again.reused == 1);
    CHECK(again.measured == 0);

    static_cast<void>(folder.deleteRecursively());
}

// Kit::roleOf changed, and the sounds of a library kept the roles written when they were
// measured.
TEST_CASE("the index reads a sample's role again from its path and measure, not the one it wrote")
{
    Library library;
    SampleIndex index{library.folder.getChildFile("machine/samples-index.json")};
    std::atomic<bool> cancelled{false};
    REQUIRE(index.build(library.files(), cancelled, {}, 1).measured == 3);

    auto text = index.store().loadFileAsString();
    for (const auto* token :
         {"\"kick\"", "\"snare\"", "\"closedHat\"", "\"openHat\"", "\"percussion\"", "\"808\""})
        text = text.replace(juce::String{"\"roleToken\":"} + token, "\"roleToken\":\"clap\"");
    REQUIRE(index.store().replaceWithText(text, false, false, "\n"));
    const auto read = index.read();
    REQUIRE(read.size() == 3);
    for (const auto& entry : read)
    {
        const auto expected = entry.path.find("808") != std::string::npos  ? Role::bass808
                              : entry.path.find("HH") != std::string::npos ? Role::closedHat
                                                                           : Role::kick;
        CHECK(entry.role == expected);
    }
}

TEST_CASE("the index is one JSON document, and a damaged sample costs that sample alone")
{
    Library library;
    SampleIndex index{library.folder.getChildFile("machine/samples-index.json")};
    std::atomic<bool> cancelled{false};
    REQUIRE(index.build(library.files(), cancelled, {}, 1).measured == 3);
    REQUIRE(index.read().size() == 3);

    const auto text = index.store().loadFileAsString();
    const auto document = daw::domain::json::read(text.toStdString());
    REQUIRE(document.ok());
    const auto* samples = document.value().find("samples");
    REQUIRE(samples != nullptr);
    REQUIRE(samples->asArray() != nullptr);
    CHECK(samples->asArray()->size() == 3);

    auto lines = juce::StringArray::fromLines(text);
    lines.set(2, lines[2].dropLastCharacters(40));
    REQUIRE(index.store().replaceWithText(lines.joinIntoString("\n"), false, false, "\n"));
    const auto damaged = index.read();
    REQUIRE(damaged.size() == 2);

    const auto again = index.build(library.files(), cancelled, {}, 1);
    CHECK(again.measured == 1);
    CHECK(again.reused == 2);

    // Another measure, or anything else: nothing read, all measured again.
    REQUIRE(index.store().replaceWithText("{\"measureVersion\":1,\"samples\":[\n]}\n"));
    CHECK(index.read().empty());
    REQUIRE(index.store().replaceWithText("not an index"));
    CHECK(index.read().empty());
}

TEST_CASE("a measure cut short keeps what it reached, past a checkpoint")
{
    const auto folder = juce::File::getSpecialLocation(juce::File::tempDirectory)
                            .getNonexistentChildFile("daw-index-checkpoint", "", false);
    std::vector<juce::File> files;
    for (std::size_t at = 0; at < SampleIndex::checkpointEvery + 10; ++at)
    {
        files.push_back(folder.getChildFile("Kick " + juce::String(static_cast<int>(at)) + ".wav"));
        writeWav(files.back(), tone(60.0 + static_cast<double>(at % 40), 0.02, 50.0));
    }

    SampleIndex index{folder.getChildFile("index.json")};
    std::atomic<bool> cancelled{false};
    const auto built = index.build(
        files,
        cancelled,
        [&cancelled](std::size_t done, std::size_t)
        {
            if (done >= SampleIndex::checkpointEvery + 2)
                cancelled.store(true);
        },
        1);
    CHECK(built.cancelled);
    CHECK(index.read().size() >= SampleIndex::checkpointEvery);

    static_cast<void>(folder.deleteRecursively());
}
