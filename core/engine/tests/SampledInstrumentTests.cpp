// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "EngineTestSupport.h"
#include "daw/domain/commands/PluginCommands.h"
#include "daw/domain/project/InternalEffects.h"
#include "daw/engine/Rendering.h"
#include "daw/engine/SampledInstrument.h"

#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_cryptography/juce_cryptography.h>
#include <tracktion_engine/utilities/tracktion_TestUtilities.h>

#include <atomic>
#include <cmath>
#include <cstdlib>
#include <new>
#include <numbers>
#include <vector>

using namespace daw::domain;
using daw::engine::SampleBank;
using daw::engine::SampledVoices;
using daw::testing::EngineHarness;

// Every allocation of this binary is counted while a test asks for it, on the thread that asks: what the
// voices do on the audio thread must count none.
namespace
{
thread_local bool countingAllocations = false;
thread_local int allocations = 0;
} // namespace

void* operator new(std::size_t size)
{
    if (countingAllocations)
        ++allocations;
    if (void* memory = std::malloc(size == 0 ? 1 : size))
        return memory;
    throw std::bad_alloc{};
}

void operator delete(void* memory) noexcept
{
    std::free(memory);
}

void operator delete(void* memory, std::size_t) noexcept
{
    std::free(memory);
}

namespace
{

constexpr double sourceRate = 44100.0; // not the rate it is played at: the ratio must fold both
constexpr double c4 = 261.6255653;

// A tiny instrument: two notes an octave apart (60 and 72), two layers each. The soft layer is a sine at
// the note's frequency, the loud one a sine an octave above it, so a render says which layer played.
struct TinyInstrument
{
    juce::File root{juce::File::getSpecialLocation(juce::File::tempDirectory)
                        .getChildFile("daw-instrument-" + juce::Uuid{}.toString())};
    juce::File folder{root.getChildFile("tiny")};

    explicit TinyInstrument(float release = 0.1f)
    {
        REQUIRE(folder.createDirectory());
        juce::Array<juce::var> samples;
        for (const int key : {60, 72})
        {
            for (const int layer : {0, 1})
            {
                const auto frequency = c4 * std::pow(2.0, (key - 60) / 12.0) * (layer == 0 ? 1.0 : 2.0);
                const auto frames = static_cast<int>(sourceRate * 2.0);
                juce::AudioBuffer<float> audio{2, frames};
                for (int frame = 0; frame < frames; ++frame)
                {
                    const auto value =
                        0.5f *
                        static_cast<float>(std::sin(2.0 * std::numbers::pi * frequency * frame / sourceRate));
                    audio.setSample(0, frame, value);
                    audio.setSample(1, frame, value);
                }
                const auto file =
                    folder.getChildFile(juce::String{key} + "-" + juce::String{layer} + ".flac");
                {
                    juce::FlacAudioFormat flac;
                    std::unique_ptr<juce::AudioFormatWriter> writer{
                        flac.createWriterFor(new juce::FileOutputStream{file}, sourceRate, 2, 16, {}, 5)};
                    REQUIRE(writer != nullptr);
                    REQUIRE(writer->writeFromAudioSampleBuffer(audio, 0, frames));
                }
                juce::MemoryBlock bytes;
                REQUIRE(file.loadFileAsData(bytes));
                auto* sample = new juce::DynamicObject{};
                sample->setProperty("file", file.getFileName());
                sample->setProperty("sha256", juce::SHA256{bytes.getData(), bytes.getSize()}.toHexString());
                sample->setProperty("frames", frames);
                sample->setProperty("root", key);
                sample->setProperty("lokey", key == 60 ? 0 : 66);
                sample->setProperty("hikey", key == 60 ? 65 : 127);
                sample->setProperty("lovel", layer == 0 ? 1 : 65);
                sample->setProperty("hivel", layer == 0 ? 64 : 127);
                sample->setProperty("gain_lo_db", -12.0);
                sample->setProperty("gain_hi_db", 0.0);
                sample->setProperty("release", static_cast<double>(release));
                samples.add(juce::var{sample});
            }
        }
        auto* manifest = new juce::DynamicObject{};
        manifest->setProperty("rate", sourceRate);
        manifest->setProperty("samples", samples);
        REQUIRE(folder.getChildFile("instrument.json")
                    .replaceWithText(juce::JSON::toString(juce::var{manifest})));
    }

    ~TinyInstrument() { static_cast<void>(root.deleteRecursively()); }

    TinyInstrument(const TinyInstrument&) = delete;
    TinyInstrument& operator=(const TinyInstrument&) = delete;
};

// The frequency of a sine in `samples`: its rising zero crossings, counted.
double frequencyOf(const float* samples, int count, double rate)
{
    int crossings = 0;
    int first = -1;
    int last = -1;
    for (int index = 1; index < count; ++index)
    {
        if (samples[index - 1] < 0.0f && samples[index] >= 0.0f)
        {
            if (first < 0)
                first = index;
            last = index;
            ++crossings;
        }
    }
    return crossings > 1 ? (crossings - 1) * rate / (last - first) : 0.0;
}

double rmsDb(const float* samples, int count)
{
    double sum = 0.0;
    for (int index = 0; index < count; ++index)
        sum += static_cast<double>(samples[index]) * samples[index];
    return 10.0 * std::log10(std::max(1e-20, sum / std::max(1, count)));
}

struct Played
{
    std::vector<float> left;
    std::vector<float> right;
};

constexpr double outputRate = 48000.0;

// One note through the voices, in blocks of 480 like the card's: held `held` seconds, then released.
Played play(const SampleBank& bank, SampledVoices& voices, int key, int velocity, double held, double total)
{
    voices.prepare(outputRate);
    Played out;
    out.left.assign(static_cast<std::size_t>(total * outputRate), 0.0f);
    out.right = out.left;
    const auto releaseAt = static_cast<int>(held * outputRate);
    voices.noteOn(bank, key, velocity, 0);
    for (int at = 0; at + 480 <= static_cast<int>(out.left.size()); at += 480)
    {
        if (releaseAt >= at && releaseAt < at + 480)
            voices.noteOff(key, releaseAt - at);
        voices.render(bank, out.left.data() + at, out.right.data() + at, 480);
    }
    return out;
}

} // namespace

TEST_CASE("A sampled instrument: a key is its sample read at the ratio of the key and of the two rates")
{
    const TinyInstrument tiny;
    juce::String error;
    const auto bank = SampleBank::load(tiny.folder, error);
    REQUIRE_MESSAGE(bank != nullptr, error);
    REQUIRE(bank->zones.size() == 4);

    SampledVoices voices;
    // The root itself, recorded at 44.1 kHz and played at 48: the same note.
    auto root = play(*bank, voices, 60, 40, 1.0, 1.0);
    CHECK(frequencyOf(root.left.data(), 24000, outputRate) == doctest::Approx(c4).epsilon(0.001));
    // Two semitones above its root, and the same on the right.
    auto above = play(*bank, voices, 62, 40, 1.0, 1.0);
    const auto d4 = c4 * std::pow(2.0, 2.0 / 12.0);
    CHECK(frequencyOf(above.left.data(), 24000, outputRate) == doctest::Approx(d4).epsilon(0.001));
    CHECK(frequencyOf(above.right.data(), 24000, outputRate) == doctest::Approx(d4).epsilon(0.001));
    // A key of the other sample: its own root, not this one stretched an octave.
    auto other = play(*bank, voices, 72, 40, 1.0, 1.0);
    CHECK(frequencyOf(other.left.data(), 24000, outputRate) == doctest::Approx(2.0 * c4).epsilon(0.001));
}

TEST_CASE("A sampled instrument: the velocity chooses the layer, and the gain inside it")
{
    const TinyInstrument tiny;
    juce::String error;
    const auto bank = SampleBank::load(tiny.folder, error);
    REQUIRE_MESSAGE(bank != nullptr, error);

    SampledVoices voices;
    // The loud layer is the sine an octave above.
    auto soft = play(*bank, voices, 60, 64, 0.5, 0.5);
    auto loud = play(*bank, voices, 60, 65, 0.5, 0.5);
    CHECK(frequencyOf(soft.left.data(), 12000, outputRate) == doctest::Approx(c4).epsilon(0.001));
    CHECK(frequencyOf(loud.left.data(), 12000, outputRate) == doctest::Approx(2.0 * c4).epsilon(0.001));

    // Inside a layer the gain goes from -12 dB to 0 dB: its lowest velocity is 12 dB under its highest,
    // its middle 6 dB under. The samples are sines at -6 dBFS peak: -9 dB RMS at the top of a layer.
    const auto top = rmsDb(soft.left.data(), 12000);
    auto lowest = play(*bank, voices, 60, 1, 0.5, 0.5);
    CHECK(top == doctest::Approx(-9.03).epsilon(0.02));
    CHECK(top - rmsDb(lowest.left.data(), 12000) == doctest::Approx(12.0).epsilon(0.02));
    auto firstOfLoud = play(*bank, voices, 60, 65, 0.5, 0.5);
    auto topOfLoud = play(*bank, voices, 60, 127, 0.5, 0.5);
    CHECK(rmsDb(topOfLoud.left.data(), 12000) - rmsDb(firstOfLoud.left.data(), 12000) ==
          doctest::Approx(12.0).epsilon(0.02));
}

TEST_CASE("A sampled instrument: a released note falls 60 dB over its release, a held one goes on")
{
    const TinyInstrument tiny{0.1f};
    juce::String error;
    const auto bank = SampleBank::load(tiny.folder, error);
    REQUIRE_MESSAGE(bank != nullptr, error);

    SampledVoices voices;
    // Released at 0.5 s: half-way through the release it is 30 dB down, after it there is nothing.
    auto released = play(*bank, voices, 60, 64, 0.5, 1.0);
    const auto before = rmsDb(released.left.data() + 19200, 4800); // 0.4 to 0.5 s
    const auto half = rmsDb(released.left.data() + 26160, 480);    // around 0.55 s
    const auto after = rmsDb(released.left.data() + 33600, 4800);  // 0.7 to 0.8 s
    CHECK(before - half == doctest::Approx(30.0).epsilon(0.1));
    CHECK(after < -150.0);
    CHECK(voices.playing() == 0);

    // The same note held: still there.
    auto held = play(*bank, voices, 60, 64, 2.0, 1.0);
    CHECK(rmsDb(held.left.data() + 33600, 4800) == doctest::Approx(before).epsilon(0.01));
    CHECK(voices.playing() == 1);

    // Struck again while it sounds: the first falls, one voice is left once it is gone.
    voices.prepare(outputRate);
    std::vector<float> left(48000, 0.0f);
    std::vector<float> right(48000, 0.0f);
    voices.noteOn(*bank, 60, 64, 0);
    voices.render(*bank, left.data(), right.data(), 480);
    voices.noteOn(*bank, 60, 64, 0);
    CHECK(voices.playing() == 2);
    voices.render(*bank, left.data(), right.data(), 24000);
    CHECK(voices.playing() == 1);
}

TEST_CASE(
    "A sampled instrument: past its voices the oldest note leaves, and nothing is allocated while it plays")
{
    const TinyInstrument tiny;
    juce::String error;
    const auto bank = SampleBank::load(tiny.folder, error);
    REQUIRE_MESSAGE(bank != nullptr, error);

    SampledVoices voices;
    voices.prepare(outputRate);
    std::vector<float> left(480, 0.0f);
    std::vector<float> right(480, 0.0f);

    allocations = 0;
    countingAllocations = true;
    for (int key = 30; key < 30 + SampledVoices::count + 8; ++key)
    {
        voices.noteOn(*bank, key, 100, key % 480);
        voices.render(*bank, left.data(), right.data(), 480);
    }
    // Eight notes more than there are voices, all held: eight left, none was added.
    const auto held = voices.playing();
    voices.allOff();
    for (int block = 0; block < 2; ++block)
        voices.render(*bank, left.data(), right.data(), 480);
    countingAllocations = false;

    CHECK(allocations == 0);
    CHECK(held == SampledVoices::count);
    CHECK(voices.playing() == 0); // allOff alone, no key released: every voice gone within 10 ms
}

TEST_CASE("A sampled instrument: a file that is not the one of the manifest is refused, and says which")
{
    const TinyInstrument tiny;
    const auto file = tiny.folder.getChildFile("72-1.flac");
    REQUIRE(file.appendText("x"));
    juce::String error;
    CHECK(SampleBank::load(tiny.folder, error) == nullptr);
    CHECK(error.contains("72-1.flac"));

    juce::String missing;
    CHECK(SampleBank::load(tiny.root.getChildFile("nothing"), missing) == nullptr);
    CHECK(missing.isNotEmpty());
}

TEST_CASE("The piano Proof ships is the one of its manifest, and every key at every velocity has a sample")
{
    const auto folder = juce::File{DAW_SOURCE_DIR}.getChildFile("assets/instruments/piano");
    juce::String error;
    const auto started = juce::Time::getMillisecondCounterHiRes();
    const auto bank = SampleBank::load(folder, error);
    const auto loadSeconds = (juce::Time::getMillisecondCounterHiRes() - started) / 1000.0;
    REQUIRE_MESSAGE(bank != nullptr, error);

    int missing = 0;
    for (int key = 0; key < 128; ++key)
        for (int velocity = 1; velocity < 128; ++velocity)
            missing += bank->zoneFor(key, velocity) == nullptr ? 1 : 0;
    CHECK(missing == 0);

    // What it costs, said: a second of sound, the voices held.
    const auto cost = [&bank](int notes)
    {
        SampledVoices voices;
        voices.prepare(outputRate);
        for (int note = 0; note < notes; ++note)
            voices.noteOn(*bank, 36 + note * 2, 100, 0);
        std::vector<float> left(480, 0.0f);
        std::vector<float> right(480, 0.0f);
        const auto from = juce::Time::getMillisecondCounterHiRes();
        for (int block = 0; block < 100; ++block)
            voices.render(*bank, left.data(), right.data(), 480);
        return (juce::Time::getMillisecondCounterHiRes() - from) / 10.0; // % of one core, for 1 s of sound
    };
    MESSAGE("the shipped piano: " << bank->zones.size() << " samples, " << bank->pcm.size() * 2 / 1000000
                                  << " MB in memory, loaded in " << loadSeconds
                                  << " s; 10 notes held: " << cost(10) << " % of a core, 32: " << cost(32)
                                  << " %, 48: " << cost(48) << " %");
}

TEST_CASE("The piano of a channel plays its notes in the render, in place of the fallback synth")
{
    // The domain's piano plays the folder « piano » of the shipped instruments: here, the tiny one.
    const TinyInstrument tiny;
    REQUIRE(tiny.folder.moveFileTo(tiny.root.getChildFile("piano")));
    daw::engine::instruments::setRoot(tiny.root);

    EngineHarness harness;
    const auto clipId = ClipId::generate();
    REQUIRE(harness.bus.execute(harness.createClip(clipId, 0.0, 4.0)).ok());
    REQUIRE(harness.bus.execute(EngineHarness::addNote(clipId, NoteId::generate(), 62)).ok());
    REQUIRE(harness.notesTrack() != nullptr);
    REQUIRE(harness.notesTrack()->pluginList.getPluginsOfType<tracktion::FourOscPlugin>().size() == 1);

    PluginInstance piano{};
    piano.id = PluginId::generate();
    piano.ref = PluginRef{std::string{PluginRef::internalFormat}, std::string{internal::piano}, "Piano"};
    REQUIRE(harness.bus.execute(std::make_unique<InsertPlugin>(harness.trackId, piano, 0)).ok());

    // The synth left, the player is on the track of the notes.
    CHECK(harness.notesTrack()->pluginList.getPluginsOfType<tracktion::FourOscPlugin>().isEmpty());
    REQUIRE(
        harness.notesTrack()->pluginList.getPluginsOfType<daw::engine::SampledInstrumentPlugin>().size() ==
        1);

    // Its samples load on a thread of their own; a render waits for them, as the export does.
    for (int tries = 0; tries < 500 && daw::engine::instruments::anyLoading(); ++tries)
        juce::Thread::sleep(10);
    REQUIRE(daw::engine::instruments::state("piano") == daw::engine::instruments::State::ready);

    auto file = std::make_unique<juce::TemporaryFile>(".wav");
    REQUIRE(daw::engine::renderAsPlayed(harness.host.edit(), file->getFile()));
    const auto rendered = tracktion::test_utilities::loadBufferAndSampleRate(std::move(file));
    REQUIRE(rendered.buffer.getNumSamples() > static_cast<int>(rendered.sampleRate * 0.4));

    // The note is a D4 at velocity 100: the loud layer of the C4 sample, an octave above, two semitones up.
    const auto window = static_cast<int>(rendered.sampleRate * 0.3);
    const auto wanted = 2.0 * c4 * std::pow(2.0, 2.0 / 12.0);
    CHECK(frequencyOf(rendered.buffer.getReadPointer(0), window, rendered.sampleRate) ==
          doctest::Approx(wanted).epsilon(0.002));
    CHECK(rmsDb(rendered.buffer.getReadPointer(0), window) > -30.0);

    // Ctrl+Z: the synth is back.
    REQUIRE(harness.bus.undo().ok());
    CHECK(harness.notesTrack()->pluginList.getPluginsOfType<tracktion::FourOscPlugin>().size() == 1);
    CHECK(
        harness.notesTrack()->pluginList.getPluginsOfType<daw::engine::SampledInstrumentPlugin>().isEmpty());

    // The folder goes with this case: the next engine finds the shipped instruments again.
    daw::engine::instruments::setRoot({});
}
