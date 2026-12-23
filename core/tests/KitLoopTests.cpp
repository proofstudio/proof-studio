// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/domain/kit/Loop.h"

#include <cmath>
#include <numbers>
#include <optional>
#include <string>
#include <vector>

#include <doctest/doctest.h>

using namespace daw::domain;
using namespace daw::domain::kit;
using generation::Key;
using generation::Mode;

// What the browser reads of a loop: the name first, then the measure,
// and nothing said when neither says.

namespace
{

constexpr double rate = 48000.0;

// A click every beat, decaying fast: a drum loop whose tempo is the answer.
std::vector<float> clicks(double bpm, double seconds)
{
    std::vector<float> samples(static_cast<std::size_t>(seconds * rate));
    const auto every = static_cast<std::size_t>(60.0 / bpm * rate);
    for (std::size_t at = 0; at < samples.size(); ++at)
    {
        const auto since = static_cast<double>(at % every) / rate;
        samples[at] = static_cast<float>(std::exp(-since * 60.0) * std::sin(2.0 * std::numbers::pi * 200.0 *
                                                                            static_cast<double>(at) / rate));
    }
    return samples;
}

LoopReading read(const std::string& path, const std::vector<float>& samples)
{
    const auto features = measure(samples.data(), samples.data(), samples.size(), rate);
    return readLoop(path,
                    features,
                    samples.data(),
                    samples.data(),
                    samples.size(),
                    rate,
                    static_cast<double>(samples.size()) / rate);
}

} // namespace

TEST_CASE("a key is read from the words a sample pack writes")
{
    CHECK(keyInName("Keys 140 Am") == Key{9, Mode::minor});
    CHECK(keyInName("Pad_F#min") == Key{6, Mode::minor});
    CHECK(keyInName("Bass Eb minor") == Key{3, Mode::minor});
    CHECK(keyInName("Arp Cmaj 128") == Key{0, Mode::major});
    CHECK(keyInName("sax riddim 114 A#") == Key{10, Mode::major});
    CHECK(keyInName("Guitar 90 A") == Key{9, Mode::major});
    CHECK(keyInName("nappe la mineur") == Key{9, Mode::minor});
    CHECK(keyInName("nappe r\xc3\xa9 majeur") == Key{2, Mode::major});
}

TEST_CASE("a word that only looks like a key says nothing")
{
    CHECK_FALSE(keyInName("Bass Groove").has_value());
    CHECK_FALSE(keyInName("Dim Lights").has_value());
    CHECK_FALSE(keyInName("Loop 03 A").has_value()); // the third, take A
    CHECK_FALSE(keyInName("AM Radio").has_value());
    CHECK_FALSE(keyInName("Mode A").has_value());
    CHECK_FALSE(keyInName("la nuit").has_value()); // the French article
}

TEST_CASE("the name says a loop, its tempo and its key, over what the sound measures")
{
    const auto reading = read("Packs/Keys Night 128 Am.wav", clicks(120.0, 8.0));
    CHECK(reading.loop);
    REQUIRE(reading.bpm.has_value());
    CHECK(*reading.bpm == doctest::Approx(128.0));
    CHECK(reading.key == Key{9, Mode::minor});
}

TEST_CASE("without a word for it, a sound falling on whole bars at its tempo is a loop")
{
    const auto reading = read("Packs/Take seven.wav", clicks(120.0, 8.0)); // 4 bars at 120
    CHECK(reading.loop);
    REQUIRE(reading.bpm.has_value());
    CHECK(*reading.bpm == doctest::Approx(120.0).epsilon(0.02));
}

TEST_CASE("a sound off the bars, or a one-shot named with a number, is no loop")
{
    const auto offBars = read("Packs/Take seven.wav", clicks(120.0, 7.3));
    CHECK_FALSE(offBars.loop);
    CHECK_FALSE(offBars.bpm.has_value());

    // Short, whatever its name says.
    CHECK_FALSE(read("Packs/Loops/Fill 140.wav", clicks(140.0, 1.0)).loop);
}

TEST_CASE("a file that calls itself a one-shot is no loop, whatever tempo its pack writes beside it")
{
    for (const auto* name : {"Ghosthack-AV_Bonya_One Shot_Eb_120.wav",
                             "NOIZU_riser_one_shot_04_120_F.wav",
                             "BNYX Windows 120 Pad(OneShot).wav",
                             "Packs/Loops/Vocal One Shots 120 Am.wav"})
    {
        const auto reading = read(name, clicks(120.0, 8.0));
        CHECK_MESSAGE(!reading.loop, name);
        CHECK_MESSAGE(!reading.bpm.has_value(), name);
    }
    // Its folder may say so of a whole pack: its own name still decides.
    CHECK(read("Packs/One Shots/Guitar Fill 120 Am.wav", clicks(120.0, 8.0)).loop);
    // Saying both, it loops.
    CHECK(read("Vocal One Shot Loop 120.wav", clicks(120.0, 8.0)).loop);
    // « one » alone says nothing.
    CHECK(read("Number One Shout 120.wav", clicks(120.0, 8.0)).loop);
}

TEST_CASE("a loop of one bar without a tempo in its name says it is a loop and leaves the tempo unsaid")
{
    // Two seconds: too short for the tempo's measure.
    const auto reading = read("Packs/Loops/Fill.wav", clicks(120.0, 2.0));
    CHECK(reading.loop);
    CHECK_FALSE(reading.bpm.has_value());
}

TEST_CASE("the same sound reads the same twice")
{
    const auto samples = clicks(120.0, 8.0);
    const auto first = read("Packs/Take seven.wav", samples);
    const auto second = read("Packs/Take seven.wav", samples);
    CHECK(first.loop == second.loop);
    CHECK(first.bpm == second.bpm);
    CHECK(first.key == second.key);
}
