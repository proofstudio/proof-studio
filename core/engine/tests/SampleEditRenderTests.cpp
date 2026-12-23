// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "EngineTestSupport.h"
#include "TestSettings.h"
#include "daw/domain/commands/SampleCommands.h"
#include "daw/domain/kit/Features.h"
#include "daw/domain/sample/SampleEdit.h"
#include "daw/engine/ContentStore.h"
#include "daw/engine/SampleRender.h"

#include <tracktion_engine/utilities/tracktion_TestUtilities.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <memory>
#include <string_view>
#include <vector>

#include <doctest/doctest.h>

using namespace daw::domain;
using daw::domain::sample::SampleEdit;

// The page of a sample, proved on the samples it renders: the pitch
// measured after tuning, the length after a stretch, the fades and the
// reversal read in the file, the cache found again after an undo.

namespace
{

constexpr double rate = 48000.0;
constexpr double pi = 3.14159265358979323846;

juce::AudioBuffer<float> sine(double hz, double seconds, float level = 0.5f)
{
    juce::AudioBuffer<float> buffer{1, static_cast<int>(std::lround(seconds * rate))};
    for (int index = 0; index < buffer.getNumSamples(); ++index)
        buffer.setSample(0, index, level * static_cast<float>(std::sin(2.0 * pi * hz * index / rate)));
    return buffer;
}

// An 808: a sine that falls from a fifth above into its note in 40 ms, then
// rings 1.2 s down to silence.
juce::AudioBuffer<float> bass808(double hz, double seconds = 1.5)
{
    juce::AudioBuffer<float> buffer{1, static_cast<int>(std::lround(seconds * rate))};
    double phase = 0.0;
    for (int index = 0; index < buffer.getNumSamples(); ++index)
    {
        const auto time = index / rate;
        const auto glide = time < 0.04 ? 1.5 - 0.5 * time / 0.04 : 1.0;
        phase += 2.0 * pi * hz * glide / rate;
        const auto level = std::exp(-time / 0.4);
        buffer.setSample(0, index, static_cast<float>(0.8 * level * std::sin(phase)));
    }
    return buffer;
}

// A loop of two bars at 120 BPM: a kick on each beat, a snare on 2 and 4, a
// closed hat on the eighths (noise, a fixed seed).
juce::AudioBuffer<float> drumLoop()
{
    const auto beat = static_cast<int>(0.5 * rate);
    juce::AudioBuffer<float> buffer{1, beat * 8};
    buffer.clear();
    juce::Random noise{2026};
    for (int hit = 0; hit < 16; ++hit)
    {
        const auto at = hit * beat / 2;
        for (int index = 0; index < beat && at + index < buffer.getNumSamples(); ++index)
        {
            const auto time = index / rate;
            auto value = 0.0;
            if (hit % 2 == 0)
                value += 0.7 * std::exp(-time / 0.12) *
                         std::sin(2.0 * pi * (55.0 + 90.0 * std::exp(-time / 0.02)) * time);
            if (hit % 4 == 2)
                value += 0.4 * std::exp(-time / 0.08) * (noise.nextFloat() * 2.0 - 1.0);
            value += 0.15 * std::exp(-time / 0.015) * (noise.nextFloat() * 2.0 - 1.0);
            buffer.addSample(0, at + index, static_cast<float>(value));
        }
    }
    return buffer;
}

// Three syllables at a speaker's pitch, 120 Hz falling to 105: pulses of a throat through the three
// resonances of « a », « i » and « o », and a breath of silence between.
juce::AudioBuffer<float> spoken()
{
    constexpr double formants[3][3] = {{730, 1090, 2440}, {270, 2290, 3010}, {570, 840, 2410}};
    const auto syllable = static_cast<int>(0.35 * rate);
    juce::AudioBuffer<float> buffer{1, syllable * 3};
    buffer.clear();
    auto phase = 0.0;
    for (int index = 0; index < buffer.getNumSamples(); ++index)
    {
        const auto within = static_cast<double>(index % syllable) / syllable;
        const auto pitch = 120.0 - 15.0 * index / buffer.getNumSamples();
        phase += pitch / rate;
        auto value = 0.0;
        for (int harmonic = 1; harmonic * pitch < 4000.0; ++harmonic)
        {
            auto gain = 0.0;
            for (const auto centre : formants[index / syllable])
                gain += 1.0 / (1.0 + std::pow((harmonic * pitch - centre) / 90.0, 2.0));
            value += gain / harmonic * std::sin(2.0 * pi * harmonic * phase);
        }
        const auto open = std::clamp(std::min(within / 0.1, (0.85 - within) / 0.15), 0.0, 1.0);
        buffer.setSample(0, index, static_cast<float>(0.4 * open * value));
    }
    return buffer;
}

kit::Features measured(const juce::AudioBuffer<float>& buffer, double sampleRate = rate)
{
    const auto* left = buffer.getReadPointer(0);
    const auto* right = buffer.getReadPointer(buffer.getNumChannels() > 1 ? 1 : 0);
    return kit::measure(left, right, static_cast<std::size_t>(buffer.getNumSamples()), sampleRate);
}

// The milliseconds of the first rise to half the peak: how much a stretch
// smears an attack.
double riseMs(const juce::AudioBuffer<float>& buffer, double sampleRate = rate)
{
    const auto peak =
        buffer.getMagnitude(0, 0, std::min(buffer.getNumSamples(), static_cast<int>(0.1 * sampleRate)));
    for (int index = 0; index < buffer.getNumSamples(); ++index)
    {
        if (std::abs(buffer.getSample(0, index)) >= 0.5f * peak)
            return 1000.0 * index / sampleRate;
    }
    return 0.0;
}

SampleEdit tuned(double cents, bool resample)
{
    SampleEdit edit;
    edit.pitchCents = cents;
    edit.resample = resample;
    return edit;
}

} // namespace

TEST_CASE("A sample tuned to C is measured in C, resampled and stretched")
{
    // Ré + 12 cents (146.8 Hz) to do: −2 demi-tons −12 cents.
    const auto source = sine(146.832 * std::exp2(12.0 / 1200.0), 1.0);
    const auto before = measured(source);
    REQUIRE(before.pitched);
    CHECK(before.pitchClass == 2);
    CHECK(std::abs(before.cents - 12.0) < 3.0);

    const auto shift = sample::tuningCents(before.pitchClass, before.cents, 0);
    for (const auto resample : {true, false})
    {
        const auto after =
            measured(daw::engine::renderSampleEdit(source, rate, tuned(shift, resample), 120.0));
        MESSAGE((resample ? "resampled" : "stretched")
                << ": class " << after.pitchClass << " " << after.cents << " cents");
        REQUIRE(after.pitched);
        CHECK(after.pitchClass == 0);
        CHECK(std::abs(after.cents) < 3.0);
    }
}

TEST_CASE("A stretched sample lasts its ratio, or the tempo's, to the sample")
{
    const auto source = sine(220.0, 2.0);
    for (const auto resample : {true, false})
    {
        SampleEdit edit;
        edit.resample = resample;
        edit.stretch = SampleEdit::Stretch::ratio;
        edit.ratio = 1.25;
        CHECK(daw::engine::renderSampleEdit(source, rate, edit, 120.0).getNumSamples() == 120000);

        edit.stretch = SampleEdit::Stretch::tempo;
        edit.sampleBpm = 114.0;
        const auto played = daw::engine::renderSampleEdit(source, rate, edit, 140.0).getNumSamples();
        CHECK(played == static_cast<int>(std::lround(96000.0 * 114.0 / 140.0)));
        CHECK(played == static_cast<int>(std::lround(sample::playedSeconds(edit, 2.0, 140.0) * rate)));

        // Stretched, the pitch stays; resampled, it follows the speed.
        const auto pitch = measured(daw::engine::renderSampleEdit(source, rate, edit, 140.0));
        REQUIRE(pitch.pitched);
        const auto expected = 220.0 * std::exp2(sample::heardCents(edit, 140.0) / 1200.0);
        CHECK(pitch.pitchHz == doctest::Approx(expected).epsilon(0.005));
    }
}

TEST_CASE("The part kept, reversed, faded and normalized, read in the samples rendered")
{
    // A line from 0 to 1 over one second: every sample says where it was.
    juce::AudioBuffer<float> line{1, 48000};
    for (int index = 0; index < line.getNumSamples(); ++index)
        line.setSample(0, index, 0.5f * static_cast<float>(index) / 48000.0f);

    SampleEdit edit;
    edit.startSeconds = 0.25;
    edit.endSeconds = 0.75;
    auto sound = daw::engine::renderSampleEdit(line, rate, edit, 120.0);
    REQUIRE(sound.getNumSamples() == 24000);
    // Cut inside the file at both ends: 1 ms of fade, 48 samples, and no click.
    CHECK(sound.getSample(0, 0) == doctest::Approx(0.0));
    CHECK(sound.getSample(0, 48) == doctest::Approx(0.5 * 0.25 + 0.5 * 48 / 48000.0).epsilon(0.001));
    CHECK(sound.getSample(0, 23999) == doctest::Approx(0.0).epsilon(0.001));

    // Reversed, what was the end is heard first.
    edit.reverse = true;
    sound = daw::engine::renderSampleEdit(line, rate, edit, 120.0);
    CHECK(sound.getSample(0, 100) == doctest::Approx(0.5 * (36000 - 1 - 100) / 48000.0).epsilon(0.001));

    // The fades: the square of a line, a quarter at their middle.
    edit.reverse = false;
    edit.startSeconds = 0.0;
    edit.endSeconds = 0.0;
    edit.fadeInSeconds = 0.1;
    edit.fadeOutSeconds = 0.2;
    sound = daw::engine::renderSampleEdit(line, rate, edit, 120.0);
    CHECK(sound.getSample(0, 2400) == doctest::Approx(0.25 * 0.5 * 2400 / 48000.0).epsilon(0.001));
    CHECK(sound.getSample(0, 4800) == doctest::Approx(0.5 * 4800 / 48000.0).epsilon(0.001));
    CHECK(sound.getSample(0, 47999) == doctest::Approx(0.0).epsilon(0.001));
    CHECK(sound.getSample(0, 48000 - 4800) ==
          doctest::Approx(0.25 * 0.5 * (48000 - 4800) / 48000.0).epsilon(0.001));

    edit.normalize = true;
    sound = daw::engine::renderSampleEdit(line, rate, edit, 120.0);
    CHECK(sound.getMagnitude(0, sound.getNumSamples()) == doctest::Approx(1.0));
}

TEST_CASE("An edit renders one file, named by its key, found again rather than rendered twice")
{
    const auto folder = juce::File::createTempFile("rendus");
    REQUIRE(folder.createDirectory());
    const auto source = folder.getChildFile(juce::String{std::string(64, 'a')} + ".wav");
    {
        const auto sound = sine(110.0, 0.5);
        std::unique_ptr<juce::OutputStream> stream = std::make_unique<juce::FileOutputStream>(source);
        juce::WavAudioFormat wav;
        auto writer = wav.createWriterFor(
            stream,
            juce::AudioFormatWriterOptions{}.withSampleRate(rate).withNumChannels(1).withBitsPerSample(24));
        REQUIRE(writer != nullptr);
        REQUIRE(writer->writeFromAudioSampleBuffer(sound, 0, sound.getNumSamples()));
    }

    juce::AudioFormatManager formats;
    formats.registerBasicFormats();
    auto edit = tuned(-500.0, true);
    // A partial file left by a render killed halfway: the render is not written after it.
    REQUIRE(source
                .getSiblingFile(source.getFileNameWithoutExtension() + "-" +
                                juce::String{daw::engine::sampleEditKey(edit, 120.0)} + ".wav.partiel")
                .replaceWithText("la moitié d'un rendu"));
    const auto rendered = daw::engine::renderedSampleFile(formats, source, edit, 120.0);
    REQUIRE(rendered.existsAsFile());
    CHECK(rendered.getFileName() == source.getFileNameWithoutExtension() + "-" +
                                        juce::String{daw::engine::sampleEditKey(edit, 120.0)} + ".wav");

    // The same edit at another tempo is the same sound when nothing follows the tempo.
    CHECK(daw::engine::sampleEditKey(edit, 120.0) == daw::engine::sampleEditKey(edit, 90.0));
    edit.stretch = SampleEdit::Stretch::tempo;
    CHECK(daw::engine::sampleEditKey(edit, 120.0) != daw::engine::sampleEditKey(edit, 90.0));
    edit.stretch = SampleEdit::Stretch::none;

    // Found again: not written a second time.
    const auto written = rendered.getLastModificationTime();
    REQUIRE(rendered.setLastModificationTime(written - juce::RelativeTime::hours(1.0)));
    const auto again = daw::engine::renderedSampleFile(formats, source, edit, 120.0);
    CHECK(again == rendered);
    CHECK(again.getLastModificationTime() == written - juce::RelativeTime::hours(1.0));

    std::unique_ptr<juce::AudioFormatReader> reader{formats.createReaderFor(rendered)};
    REQUIRE(reader != nullptr);
    CHECK(reader->usesFloatingPointData);
    CHECK(reader->lengthInSamples ==
          static_cast<juce::int64>(std::lround(24000 * std::exp2(500.0 / 1200.0))));
    reader.reset();
    static_cast<void>(folder.deleteRecursively());
}

// Off the message thread: asked, a sound is not there yet and nothing waits for it; it is
// written once however often it is asked, and said ready on the message thread.
TEST_CASE("A sample edit asked elsewhere is rendered once, off the message thread, and said ready")
{
    const auto folder = juce::File::createTempFile("ailleurs");
    REQUIRE(folder.createDirectory());
    const auto source = folder.getChildFile(juce::String{std::string(64, 'b')} + ".wav");
    {
        const auto sound = sine(110.0, 4.0);
        std::unique_ptr<juce::OutputStream> stream = std::make_unique<juce::FileOutputStream>(source);
        juce::WavAudioFormat wav;
        auto writer = wav.createWriterFor(
            stream,
            juce::AudioFormatWriterOptions{}.withSampleRate(rate).withNumChannels(1).withBitsPerSample(24));
        REQUIRE(writer != nullptr);
        REQUIRE(writer->writeFromAudioSampleBuffer(sound, 0, sound.getNumSamples()));
    }

    juce::AudioFormatManager formats;
    formats.registerBasicFormats();
    int ready = 0;
    {
        daw::engine::SampleRenders renders{formats, [&ready] { ++ready; }};
        auto edit = tuned(-700.0, false);
        edit.stretch = SampleEdit::Stretch::ratio;
        edit.ratio = 1.5;

        const auto asked = juce::Time::getMillisecondCounterHiRes();
        CHECK(renders.fileOrAsk(source, edit, 120.0) == juce::File{});
        CHECK(renders.fileOrAsk(source, edit, 120.0) == juce::File{});
        CHECK(juce::Time::getMillisecondCounterHiRes() - asked < 50.0);
        CHECK(renders.busy());

        for (int tries = 0; tries < 600 && renders.busy(); ++tries)
            juce::MessageManager::getInstance()->runDispatchLoopUntil(20);
        juce::MessageManager::getInstance()->runDispatchLoopUntil(50);
        CHECK_FALSE(renders.busy());
        CHECK(ready == 1);
        const auto rendered = renders.fileOrAsk(source, edit, 120.0);
        CHECK(rendered == daw::engine::renderedSamplePath(source, edit, 120.0));
        CHECK(rendered.existsAsFile());
    }
    static_cast<void>(folder.deleteRecursively());
}

// A sound that cannot be rendered: said ready once, then neither asked again nor
// rendering, or each ready would reconcile the Edit and ask for it again, without end.
TEST_CASE("A sample edit that cannot be rendered is not asked again")
{
    const auto folder = juce::File::createTempFile("abime");
    REQUIRE(folder.createDirectory());
    const auto source = folder.getChildFile(juce::String{std::string(64, 'c')} + ".wav");
    REQUIRE(source.replaceWithText("pas un son"));

    juce::AudioFormatManager formats;
    formats.registerBasicFormats();
    int ready = 0;
    {
        daw::engine::SampleRenders renders{formats, [&ready] { ++ready; }};
        const auto edit = tuned(-700.0, false);
        bool asked = false;
        CHECK(renders.fileOrAsk(source, edit, 120.0, &asked) == juce::File{});
        CHECK(asked);
        for (int tries = 0; tries < 600 && renders.busy(); ++tries)
            juce::MessageManager::getInstance()->runDispatchLoopUntil(20);
        juce::MessageManager::getInstance()->runDispatchLoopUntil(50);
        CHECK(ready == 1);
        CHECK(renders.fileOrAsk(source, edit, 120.0, &asked) == juce::File{});
        CHECK_FALSE(asked);
        CHECK_FALSE(renders.busy());
        juce::MessageManager::getInstance()->runDispatchLoopUntil(50);
        CHECK(ready == 1);
    }
    static_cast<void>(folder.deleteRecursively());
}

// The quality of the two ways, measured on an 808, a voice and a drum loop:
// the error of pitch after −2 demi-tons −12
// cents, the error of length after ×1.25 and 114 to 140 BPM, and how much the
// first attack of the loop is smeared. Written to the report.
// Checked only where a number is promised.
TEST_CASE("The quality of the render, measured on an 808, a voice and a drum loop")
{
    struct Sound
    {
        std::string name;
        juce::AudioBuffer<float> buffer;
        double sampleRate;
    };
    std::vector<Sound> sounds;
    sounds.push_back({"808 (sol, 49 Hz)", bass808(49.0), rate});
    sounds.push_back({"boucle (120 BPM)", drumLoop(), rate});
    sounds.push_back({"voix (trois syllabes)", spoken(), rate});

    for (const auto& sound : sounds)
    {
        const auto before = measured(sound.buffer, sound.sampleRate);
        for (const auto resample : {true, false})
        {
            const std::string mode = resample ? "rééchantillonné" : "étiré";
            const auto started = std::chrono::steady_clock::now();
            const auto pitched =
                daw::engine::renderSampleEdit(sound.buffer, sound.sampleRate, tuned(-212.0, resample), 120.0);
            const auto ms =
                std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
            const auto after = measured(pitched, sound.sampleRate);
            if (before.pitched && after.pitched)
            {
                const auto error = 1200.0 * std::log2(after.pitchHz / before.pitchHz) + 212.0;
                // YIN may take the octave under 100 Hz: the class is what is kept.
                const auto folded = std::remainder(error, 1200.0);
                MESSAGE(sound.name << ", " << mode << ": hauteur à " << folded << " cents de −212, rendu en "
                                   << ms << " ms");
                if (sound.name.starts_with("808"))
                    CHECK(std::abs(folded) < 5.0);
            }
            else
            {
                MESSAGE(sound.name << ", " << mode << ": pas de hauteur claire, rendu en " << ms << " ms");
            }

            SampleEdit longer;
            longer.resample = resample;
            longer.stretch = SampleEdit::Stretch::ratio;
            longer.ratio = 1.25;
            const auto stretched =
                daw::engine::renderSampleEdit(sound.buffer, sound.sampleRate, longer, 120.0);
            const auto lengthError =
                1000.0 * (stretched.getNumSamples() - 1.25 * sound.buffer.getNumSamples()) / sound.sampleRate;
            longer.stretch = SampleEdit::Stretch::tempo;
            longer.sampleBpm = 114.0;
            const auto toTempo = daw::engine::renderSampleEdit(sound.buffer, sound.sampleRate, longer, 140.0);
            const auto tempoError = 1000.0 *
                                    (toTempo.getNumSamples() - sound.buffer.getNumSamples() * 114.0 / 140.0) /
                                    sound.sampleRate;
            CHECK(std::abs(lengthError) < 0.1);
            CHECK(std::abs(tempoError) < 0.1);
            MESSAGE(sound.name << ", " << mode << ": durée à " << lengthError << " ms (×1,25), " << tempoError
                               << " ms (114 vers 140)");

            if (sound.name.starts_with("boucle"))
            {
                // Resampled, the attack is only scaled by the speed; stretched, its
                // window may smear it. The two compared to ×1,25 of the original.
                MESSAGE(sound.name << ", " << mode << ": première attaque à " << riseMs(stretched) << " ms ("
                                   << 1.25 * riseMs(sound.buffer) << " attendus)");
            }
        }
    }

    // A render runs once, where the projection asks for it: what thirty
    // seconds of stereo cost it, said in the report.
    auto long_ = sine(220.0, 30.0);
    long_.setSize(2, long_.getNumSamples(), true);
    long_.copyFrom(1, 0, long_, 0, 0, long_.getNumSamples());
    for (const auto resample : {true, false})
    {
        const auto started = std::chrono::steady_clock::now();
        static_cast<void>(daw::engine::renderSampleEdit(long_, rate, tuned(-212.0, resample), 120.0));
        MESSAGE(
            "30 s stéréo, "
            << std::string{resample ? "rééchantillonné" : "étiré"} << " : rendu en "
            << std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count()
            << " ms");
    }
}
