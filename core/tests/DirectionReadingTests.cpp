// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/domain/base/Base.h"
#include "daw/domain/direction/Direction.h"
#include "daw/domain/direction/Reading.h"
#include "daw/domain/serialization/Json.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <map>
#include <numbers>
#include <random>
#include <string>
#include <string_view>
#include <vector>

#include <doctest/doctest.h>

using namespace daw::domain;

namespace
{

constexpr double rate = 44100.0;

double frequencyOf(int midi)
{
    return 440.0 * std::pow(2.0, (midi - 69) / 12.0);
}

// A reference made of known parts: its tempo, its chords, and which stems
// play in which bar are all chosen here.
struct Song
{
    double bpm{120.0};
    int bars{24};
    double cents{0.0};                    // every pitch this far from A 440
    std::vector<std::vector<int>> chords; // per bar, cycling: MIDI notes of the triad
    std::vector<int> melody;              // per beat, cycling: MIDI notes
    // per bar: does each stem play (vocals, drums, bass, other)
    std::function<std::array<bool, 4>(int bar)> plays;
};

direction::Stereo silence(std::size_t frames)
{
    return {std::vector<float>(frames, 0.0f), std::vector<float>(frames, 0.0f)};
}

void add(direction::Stereo& to, std::size_t at, double value)
{
    if (at >= to.left.size())
        return;
    to.left[at] += static_cast<float>(value);
    to.right[at] += static_cast<float>(value);
}

std::map<std::string, direction::Stereo> render(const Song& song)
{
    const auto beatFrames = static_cast<std::size_t>(rate * 60.0 / song.bpm);
    const auto barFrames = 4 * beatFrames;
    const auto frames = barFrames * static_cast<std::size_t>(song.bars);
    std::map<std::string, direction::Stereo> stems{{"vocals", silence(frames)},
                                                   {"drums", silence(frames)},
                                                   {"bass", silence(frames)},
                                                   {"other", silence(frames)}};
    std::mt19937 random{7};
    std::normal_distribution<double> noise{0.0, 1.0};
    const auto tuned = std::pow(2.0, song.cents / 1200.0);
    const auto frequencyOf = [tuned](int midi) { return tuned * ::frequencyOf(midi); };

    for (int bar = 0; bar < song.bars; ++bar)
    {
        const auto playing = song.plays(bar);
        const auto& chord = song.chords[static_cast<std::size_t>(bar) % song.chords.size()];
        const auto barStart = static_cast<std::size_t>(bar) * barFrames;
        for (int beat = 0; beat < 4; ++beat)
        {
            const auto start = barStart + static_cast<std::size_t>(beat) * beatFrames;
            for (std::size_t i = 0; i < beatFrames; ++i)
            {
                const auto t = static_cast<double>(i) / rate;
                if (playing[1])
                {
                    // A kick on 1 and 3, a snare on 2 and 4, hats on the eighths.
                    if (t < 0.25)
                        add(stems["drums"],
                            start + i,
                            beat % 2 == 0
                                ? 0.8 * std::sin(2.0 * std::numbers::pi * 55.0 * t) * std::exp(-t / 0.08)
                                : 0.4 * noise(random) * std::exp(-t / 0.05));
                    const auto half = static_cast<double>(beatFrames) / 2.0 / rate;
                    const auto sinceHat = std::fmod(t, half);
                    if (sinceHat < 0.03)
                        add(stems["drums"], start + i, 0.15 * noise(random) * std::exp(-sinceHat / 0.008));
                }
                if (playing[2])
                    add(stems["bass"],
                        start + i,
                        0.3 * std::sin(2.0 * std::numbers::pi * frequencyOf(chord[0] - 24) * t) *
                            std::exp(-t / 0.4));
                if (playing[3])
                {
                    double tone = 0.0;
                    for (const auto note : chord)
                        tone += std::sin(2.0 * std::numbers::pi * frequencyOf(note) * t) +
                                0.3 * std::sin(2.0 * std::numbers::pi * frequencyOf(note + 12) * t);
                    add(stems["other"], start + i, 0.06 * tone * std::exp(-t / 0.6));
                }
                if (playing[0])
                {
                    const auto note =
                        song.melody[static_cast<std::size_t>(bar * 4 + beat) % song.melody.size()];
                    add(stems["vocals"],
                        start + i,
                        0.15 * std::sin(2.0 * std::numbers::pi * frequencyOf(note) * t) *
                            std::min(1.0, t / 0.02));
                }
            }
        }
    }
    return stems;
}

// 120 BPM in A minor: Am Dm E Am, the G sharp of E saying minor; eight bars of
// drums, eight with the bass, eight with everything.
Song referenceA()
{
    Song song;
    song.bpm = 120.0;
    song.bars = 24;
    song.chords = {{57, 60, 64}, {50, 53, 57}, {52, 56, 59}, {57, 60, 64}};
    song.melody = {69, 72, 76, 72, 69, 68, 71, 69, 69, 71, 72, 76, 74, 72, 71, 69};
    song.plays = [](int bar)
    {
        if (bar < 8)
            return std::array<bool, 4>{false, true, false, false};
        if (bar < 16)
            return std::array<bool, 4>{false, true, true, false};
        return std::array<bool, 4>{true, true, true, true};
    };
    return song;
}

// 92 BPM in E major: E A B E; eight bars of everything, eight of drums and bass.
Song referenceB()
{
    Song song;
    song.bpm = 92.0;
    song.bars = 16;
    song.chords = {{64, 68, 71}, {57, 61, 64}, {59, 63, 66}, {64, 68, 71}};
    song.melody = {76, 75, 73, 71, 68, 71, 73, 76, 76, 78, 80, 78, 76, 73, 71, 76};
    song.plays = [](int bar)
    {
        if (bar < 8)
            return std::array<bool, 4>{true, true, true, true};
        return std::array<bool, 4>{false, true, true, false};
    };
    return song;
}

} // namespace

TEST_CASE("A reference's tempo is read within a beat per minute")
{
    for (const auto& song : {referenceA(), referenceB()})
    {
        const auto reading = direction::read(render(song), rate, "ref.wav", std::string(64, 'a'));
        REQUIRE(reading.bpm.has_value());
        MESSAGE("tempo lu " << *reading.bpm << " pour " << song.bpm << ", confiance "
                            << reading.bpmConfidence);
        CHECK(std::abs(*reading.bpm - song.bpm) <= 1.0);
    }
}

TEST_CASE("A reference's key and mode are read, and trusted")
{
    const auto a = direction::read(render(referenceA()), rate, "a.wav", std::string(64, 'a'));
    MESSAGE("A : confiance " << a.keyConfidence);
    REQUIRE(a.key.has_value());
    CHECK(*a.key == generation::Key{9, generation::Mode::minor});

    const auto b = direction::read(render(referenceB()), rate, "b.wav", std::string(64, 'b'));
    MESSAGE("B : confiance " << b.keyConfidence);
    REQUIRE(b.key.has_value());
    CHECK(*b.key == generation::Key{4, generation::Mode::major});
}

TEST_CASE("Am F C G and E B C#m A: relatives the notes cannot tell apart, the key is offered, not guessed")
{
    struct Case
    {
        Song song;
        generation::Key major;
        generation::Key minor;
    };
    auto aeolian = referenceA();
    aeolian.chords = {{57, 60, 64}, {53, 57, 60}, {60, 64, 67}, {55, 59, 62}};
    aeolian.melody = {69, 72, 76, 72, 69, 67, 65, 64, 69, 71, 72, 76, 74, 72, 71, 69};
    auto pop = referenceB();
    pop.chords = {{64, 68, 71}, {59, 63, 66}, {61, 64, 68}, {57, 61, 64}};

    for (const auto& item : {Case{aeolian, {0, generation::Mode::major}, {9, generation::Mode::minor}},
                             Case{pop, {4, generation::Mode::major}, {1, generation::Mode::minor}}})
    {
        const auto reading = direction::read(render(item.song), rate, "ambigu.wav", std::string(64, 'd'));
        MESSAGE("confiance " << reading.keyConfidence);
        CHECK_FALSE(reading.key.has_value());
        REQUIRE(reading.keyCandidates.size() == 2);
        const auto relative = [&item](const generation::Key& k)
        { return k == item.major || k == item.minor; };
        CHECK(relative(reading.keyCandidates[0]));
        CHECK(relative(reading.keyCandidates[1]));
    }
}

TEST_CASE("A reference tuned off A 440: the same key, its tuning read within 2 cents and said past 15")
{
    // morceau, tuned 47 cents up, was read in B flat: its partials fell between two
    // semitones and were thrown away.
    const auto said = [](const direction::Reading& reading, const generation::Key& key)
    {
        direction::Direction tuned;
        tuned.references.push_back({reading, 1.0});
        return direction::describeKey(key, direction::combine(tuned));
    };
    const generation::Key aMinor{9, generation::Mode::minor};
    const generation::Key bFlatMinor{10, generation::Mode::minor};

    for (const auto cents : {0.0, -20.0})
    {
        auto song = referenceA();
        song.cents = cents;
        const auto reading = direction::read(render(song), rate, "a.wav", std::string(64, 'a'));
        MESSAGE("accordé " << cents << " : lu " << reading.tuningCents);
        CHECK(std::abs(reading.tuningCents - cents) <= 2.0);
        REQUIRE(reading.key.has_value());
        CHECK(*reading.key == aMinor);
        CHECK(said(reading, aMinor) ==
              (cents == 0.0 ? "La mineur" : "La mineur, accordé 20 cents en dessous du la 440"));
    }

    // Near +50, the key a semitone up is as likely: both offered, none chosen.
    auto song = referenceA();
    song.cents = 47.0;
    const auto reading = direction::read(render(song), rate, "morceau.wav", std::string(64, 'c'));
    MESSAGE("accordé 47 : lu " << reading.tuningCents);
    CHECK(std::abs(reading.tuningCents - 47.0) <= 2.0);
    CHECK_FALSE(reading.key.has_value());
    REQUIRE(reading.keyCandidates.size() == 2);
    CHECK(reading.keyCandidates[0] == aMinor);
    CHECK(reading.keyCandidates[1] == bFlatMinor);
    CHECK(said(reading, aMinor) == "La mineur, accordé 47 cents au-dessus du la 440");
    CHECK(said(reading, bFlatMinor) == "Sib mineur, accordé 53 cents en dessous du la 440");

    // Kept in the project as a number; a reading without it is at 440.
    const auto back = direction::Reading::fromValue(reading.toValue());
    REQUIRE(back.ok());
    CHECK(back.value().tuningCents == reading.tuningCents);
    auto at440 = reading;
    at440.tuningCents = 0.0;
    CHECK(json::write(at440.toValue()).find("tuningCents") == std::string::npos);
}

TEST_CASE("A reference's sections are found where what plays changes, within a bar")
{
    const auto a = direction::read(render(referenceA()), rate, "a.wav", std::string(64, 'a'));
    const auto barA = 4.0 * 60.0 / 120.0;
    REQUIRE(a.sections.size() == 3);
    CHECK(std::abs(a.sections[1].fromSeconds - 8 * barA) <= barA);
    CHECK(std::abs(a.sections[2].fromSeconds - 16 * barA) <= barA);
    CHECK(a.sections[0].label != a.sections[1].label);
    CHECK(a.sections[1].label != a.sections[2].label);
    // Who plays: the intro is drums alone, the last section everyone.
    CHECK(a.sections[0].activity[1] > 0.9);
    CHECK(a.sections[0].activity[2] < 0.1);
    CHECK(a.sections[2].activity[0] > 0.9);

    const auto b = direction::read(render(referenceB()), rate, "b.wav", std::string(64, 'b'));
    const auto barB = 4.0 * 60.0 / 92.0;
    REQUIRE(b.sections.size() == 2);
    CHECK(std::abs(b.sections[1].fromSeconds - 8 * barB) <= barB);
}

TEST_CASE("A reference's stems stand against the whole as they were mixed")
{
    const auto a = direction::read(render(referenceA()), rate, "a.wav", std::string(64, 'a'));
    REQUIRE(a.stems.size() == 4);
    // The vocals play a third of the song, the drums all of it.
    CHECK(a.stems.at("drums").activeShare > 0.9);
    CHECK(a.stems.at("vocals").activeShare < 0.5);
    for (const auto& [name, stem] : a.stems)
        CHECK(stem.balanceDb < 0.0);
}

TEST_CASE("Noise has no key and no tempo: nothing is guessed")
{
    std::mt19937 random{3};
    std::normal_distribution<double> noise{0.0, 0.1};
    direction::Stereo hiss{std::vector<float>(static_cast<std::size_t>(20 * rate)),
                           std::vector<float>(static_cast<std::size_t>(20 * rate))};
    for (std::size_t i = 0; i < hiss.left.size(); ++i)
        hiss.left[i] = hiss.right[i] = static_cast<float>(noise(random));
    const auto reading = direction::read({{"other", hiss}}, rate, "bruit.wav", std::string(64, 'c'));
    MESSAGE("confiances : tempo " << reading.bpmConfidence << ", tonalité " << reading.keyConfidence);
    CHECK_FALSE(reading.key.has_value());
    CHECK_FALSE(reading.bpm.has_value());
    // Under the floor no candidate either; the two nearest are kept for a card to offer.
    CHECK(reading.keyCandidates.empty());
    CHECK(reading.keyNearest.size() == 2);
}

// Found by --verify-mix: the dark reference of the verification, two
// steady sines, was read at 114 BPM. Nothing in it starts: no tempo.
TEST_CASE("A steady chord has no tempo: nothing starts, nothing is guessed")
{
    for (const auto chordRate : {44100.0, 48000.0})
    {
        const auto samples = static_cast<std::size_t>(20 * chordRate);
        direction::Stereo chord{std::vector<float>(samples), std::vector<float>(samples)};
        for (std::size_t i = 0; i < samples; ++i)
        {
            const auto t = static_cast<double>(i) / chordRate;
            chord.left[i] = chord.right[i] =
                static_cast<float>(0.5 * std::sin(2.0 * std::numbers::pi * 60.0 * t) +
                                   0.3 * std::sin(2.0 * std::numbers::pi * 125.0 * t) +
                                   0.01 * std::sin(2.0 * std::numbers::pi * 4000.0 * t));
        }
        const auto reading =
            direction::read({{"other", chord}}, chordRate, "accord.wav", std::string(64, 'd'));
        MESSAGE(chordRate << " Hz : confiance du tempo " << reading.bpmConfidence);
        CHECK_FALSE(reading.bpm.has_value());
    }
}

namespace
{

// A starting pattern played by bare strokes: a 55 Hz kick, a noise
// snare, short noise hats, at `bpm`, for sixteen bars.
std::vector<float> drumsOf(const base::DrumPattern& pattern, double bpm)
{
    constexpr int bars = 16;
    const auto beatSeconds = 60.0 / bpm;
    std::vector<float> mono(static_cast<std::size_t>((bars * 4 * beatSeconds + 1.0) * rate), 0.0f);
    std::mt19937 random{11};
    std::normal_distribution<double> noise{0.0, 1.0};
    const auto strike = [&](double beat, double seconds, const std::function<double(double)>& at)
    {
        const auto start = static_cast<std::size_t>(beat * beatSeconds * rate);
        for (std::size_t i = 0; i < static_cast<std::size_t>(seconds * rate) && start + i < mono.size(); ++i)
            mono[start + i] += static_cast<float>(at(static_cast<double>(i) / rate));
    };
    for (const auto& hit : base::hitsOf(pattern.kick, pattern.swing, bars))
        strike(hit.beat,
               0.25,
               [&hit](double t) {
                   return hit.velocity / 127.0 * 0.8 * std::sin(2.0 * std::numbers::pi * 55.0 * t) *
                          std::exp(-t / 0.08);
               });
    for (const auto& hit : base::hitsOf(pattern.snare, pattern.swing, bars))
        strike(hit.beat,
               0.25,
               [&](double t) { return hit.velocity / 127.0 * 0.4 * noise(random) * std::exp(-t / 0.05); });
    for (const auto& hit : base::hitsOf(pattern.hat, pattern.swing, bars))
        strike(hit.beat,
               0.03,
               [&](double t) { return hit.velocity / 127.0 * 0.15 * noise(random) * std::exp(-t / 0.008); });
    return mono;
}

const base::DrumPattern& startingDrum(std::string_view name)
{
    const auto& table = base::startingDrums();
    const auto found = std::find_if(
        table.begin(), table.end(), [name](const auto& pattern) { return pattern.name == name; });
    REQUIRE(found != table.end());
    return *found;
}

} // namespace

// When the reading hesitates between
// two levels of the beat, the card offers both.
TEST_CASE("A trap's 3-3-2 kick: the beat and its neighbouring level, both offered")
{
    const auto tempo = direction::estimateTempo(drumsOf(startingDrum("trap 2"), 130.0), rate);
    MESSAGE("tempo " << tempo.bpm << ", l'autre " << tempo.other.value_or(0.0) << ", confiance "
                     << tempo.confidence);
    REQUIRE(tempo.other.has_value());
    const auto near = [](double read, double bpm) { return std::abs(read - bpm) <= 0.02 * bpm; };
    // One is the tempo played, the other two thirds of it, in either order.
    CHECK(((near(tempo.bpm, 130.0) && near(*tempo.other, 130.0 * 2.0 / 3.0)) ||
           (near(*tempo.other, 130.0) && near(tempo.bpm, 130.0 * 2.0 / 3.0))));
}

TEST_CASE("A kick on every beat: no other tempo offered")
{
    const auto tempo = direction::estimateTempo(drumsOf(startingDrum("pop 1"), 100.0), rate);
    MESSAGE("tempo " << tempo.bpm << ", confiance " << tempo.confidence);
    CHECK(std::abs(tempo.bpm - 100.0) <= 2.0);
    CHECK_FALSE(tempo.other.has_value());
}

TEST_CASE("A reading goes to JSON and back unchanged")
{
    auto a = direction::read(render(referenceA()), rate, "a.wav", std::string(64, 'a'));
    a.bpmOther = 80.0; // the other tempo too, kept beside the first
    a.keyNearest = {generation::Key{2, generation::Mode::minor}, generation::Key{5, generation::Mode::major}};
    const auto text = json::write(a.toValue());
    const auto back = direction::Reading::fromValue(json::read(text).value());
    REQUIRE(back.ok());
    CHECK(back.value().bpmOther == 80.0);
    CHECK(back.value().keyNearest == a.keyNearest);
    CHECK(json::write(back.value().toValue()) == text);
}
