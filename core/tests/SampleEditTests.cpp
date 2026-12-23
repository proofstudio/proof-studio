// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "TestSupport.h"
#include "daw/domain/commands/SampleCommands.h"
#include "daw/domain/sample/SampleEdit.h"
#include "daw/domain/serialization/Json.h"
#include "daw/ui/model/SampleTuning.h"
#include "daw/ui/model/WaveformPeaks.h"

#include <algorithm>
#include <cmath>
#include <memory>
#include <string>

#include <doctest/doctest.h>

using namespace daw::domain;
using daw::domain::sample::SampleEdit;
using daw::testing::Harness;

// The page of a sample: what its edit says,
// the verb that writes it, and the numbers the page proposes.

namespace
{

SampleRef bass(double seconds = 1.5)
{
    SampleRef sample{};
    sample.blob.digest = std::string(BlobRef::digestLength, 'a');
    sample.blob.byteCount = 96000;
    sample.name = "808 D.wav";
    sample.format = "wav";
    sample.seconds = seconds;
    return sample;
}

SampleEdit cut()
{
    SampleEdit edit;
    edit.startSeconds = 0.1;
    edit.endSeconds = 1.2;
    edit.fadeInSeconds = 0.01;
    edit.fadeOutSeconds = 0.2;
    edit.reverse = true;
    edit.normalize = true;
    edit.pitchCents = -212.0;
    edit.stretch = SampleEdit::Stretch::tempo;
    edit.sampleBpm = 114.0;
    edit.resample = false;
    return edit;
}

} // namespace

TEST_CASE("a sample edit says the part kept, its fades and its stretch, and is refused out of its file")
{
    CHECK(SampleEdit{}.isNeutral());
    CHECK(cut().validate(1.5).ok());
    CHECK_FALSE(cut().isNeutral());

    // A stretch turned off, or a mode without pitch nor stretch, changes nothing heard.
    SampleEdit off;
    off.ratio = 1.5;
    off.sampleBpm = 90.0;
    off.resample = false;
    CHECK(off.isNeutral());
    off.pitchCents = 100.0;
    CHECK_FALSE(off.isNeutral());

    auto late = cut();
    late.startSeconds = 1.5;
    CHECK(late.validate(1.5).code() == ErrorCode::invalidArgument);
    auto beyond = cut();
    beyond.endSeconds = 1.6;
    CHECK(beyond.validate(1.5).code() == ErrorCode::invalidArgument);
    auto tiny = cut();
    tiny.endSeconds = 0.103;
    tiny.fadeInSeconds = tiny.fadeOutSeconds = 0.0;
    CHECK(tiny.validate(1.5).code() == ErrorCode::invalidArgument);
    auto fades = cut();
    fades.fadeInSeconds = 0.6;
    fades.fadeOutSeconds = 0.6;
    CHECK(fades.validate(1.5).code() == ErrorCode::invalidArgument);
    auto pitch = cut();
    pitch.pitchCents = 2401.0;
    CHECK(pitch.validate(1.5).code() == ErrorCode::invalidArgument);
    auto ratio = cut();
    ratio.ratio = 5.0;
    CHECK(ratio.validate(1.5).code() == ErrorCode::invalidArgument);
}

TEST_CASE("a sample edit comes back whole from its value, and a neutral one is not written")
{
    const auto edit = cut();
    const auto back = SampleEdit::fromValue(edit.toValue());
    REQUIRE(back.ok());
    CHECK(back.value() == edit);

    auto sample = bass();
    const auto plain = json::write(sample.toValue());
    sample.edit = SampleEdit{};
    CHECK(json::write(sample.toValue()) == plain); // a sample never edited writes as before, to the byte
    sample.edit = edit;
    const auto read = SampleRef::fromValue(sample.toValue());
    REQUIRE(read.ok());
    CHECK(read.value().edit == edit);
}

TEST_CASE("the length heard: kept, stretched, and resampled by its pitch")
{
    SampleEdit edit;
    edit.startSeconds = 0.5;
    edit.endSeconds = 2.5;
    CHECK(sample::playedSeconds(edit, 4.0, 120.0) == doctest::Approx(2.0));

    edit.pitchCents = -1200.0; // an octave down, resampled: twice as long
    CHECK(sample::playedSeconds(edit, 4.0, 120.0) == doctest::Approx(4.0));
    CHECK(sample::heardCents(edit, 120.0) == doctest::Approx(-1200.0));

    edit.resample = false; // stretched: the pitch leaves the length alone
    CHECK(sample::playedSeconds(edit, 4.0, 120.0) == doctest::Approx(2.0));

    edit.stretch = SampleEdit::Stretch::tempo;
    edit.sampleBpm = 114.0;
    CHECK(sample::playedSeconds(edit, 4.0, 140.0) == doctest::Approx(2.0 * 114.0 / 140.0));
    CHECK(sample::heardCents(edit, 140.0) == doctest::Approx(-1200.0));
    // A tempo far from the project's stretches as far as a ratio may, no further.
    edit.sampleBpm = 999.0;
    CHECK(sample::timeFactor(edit, 70.0) == doctest::Approx(sample::highestRatio));
    edit.sampleBpm = 114.0;

    // Resampled to the tempo, the pitch follows the speed, and is said.
    edit.resample = true;
    edit.pitchCents = 0.0;
    CHECK(sample::heardCents(edit, 140.0) == doctest::Approx(1200.0 * std::log2(140.0 / 114.0)));
    CHECK(sample::playedSeconds(edit, 4.0, 140.0) == doctest::Approx(2.0 * 114.0 / 140.0));
    // What to write for it to be heard 212 cents down at that speed.
    const auto written = sample::pitchCentsFor(edit, -212.0, 140.0);
    edit.pitchCents = written;
    CHECK(sample::heardCents(edit, 140.0) == doctest::Approx(-212.0));
}

TEST_CASE("tuning to a class takes the fewest cents, and a tritone goes down")
{
    // Ré + 12 cents to do: −2 demi-tons −12 cents.
    CHECK(sample::tuningCents(2, 12.0, 0) == doctest::Approx(-212.0));
    CHECK(sample::tuningCents(11, -30.0, 0) == doctest::Approx(130.0)); // si − 30 cents: up
    CHECK(sample::tuningCents(6, 0.0, 0) == doctest::Approx(-600.0));   // fa♯: down
    CHECK(sample::tuningCents(0, 0.0, 6) == doctest::Approx(-600.0));   // do to fa♯: down too
    CHECK(sample::tuningCents(0, 0.0, 0) == doctest::Approx(0.0));
    CHECK(sample::tuningCents(9, 0.0, 9) == doctest::Approx(0.0));
    CHECK(sample::tuningCents(0, 40.0, 9) == doctest::Approx(-340.0)); // do + 40 cents to la

    CHECK(sample::describeCents(-212.0) == "\xE2\x88\x92"
                                           "2 demi-tons \xE2\x88\x92"
                                           "12 cents");
    CHECK(sample::describeCents(100.0) == "+1 demi-ton");
    CHECK(sample::describeCents(101.0) == "+1 demi-ton +1 cent");
    CHECK(sample::describeCents(-50.0) == "\xE2\x88\x92"
                                          "50 cents");
    CHECK(sample::describeCents(0.2) == "0");
}

TEST_CASE("a sample's tempo is read in its name, else from its length")
{
    CHECK(sample::bpmInName("bafana amapiano sax riddim 114 A#").value_or(0.0) == doctest::Approx(114.0));
    CHECK(sample::bpmInName("Loop 90 Cmin 140bpm").value_or(0.0) == doctest::Approx(140.0));
    CHECK(sample::bpmInName("drums_128_full.wav").value_or(0.0) == doctest::Approx(128.0));
    CHECK_FALSE(sample::bpmInName("808 Kick 01.wav").has_value());
    CHECK_FALSE(sample::bpmInName("Sub2000").has_value());

    // 8 s at 120 BPM is four bars; at 60 it would be two, out of range.
    CHECK(sample::bpmFromLength(8.0, 125.0).value_or(0.0) == doctest::Approx(120.0));
    CHECK_FALSE(sample::bpmFromLength(1.2, 120.0).has_value());
}

TEST_CASE("sample.edit sets a sampler channel's edit in one entry, and the undo gives the one before")
{
    Harness harness;
    REQUIRE(harness.bus.execute(std::make_unique<SetTrackSample>(harness.trackId, bass())).ok());

    const auto depth = harness.bus.undoDepth();
    SampleEdit edit;
    edit.startSeconds = 0.15;
    REQUIRE(harness.bus.execute(std::make_unique<EditSample>(harness.trackId, edit)).ok());

    CHECK(harness.bus.undoDepth() == depth + 1);
    CHECK(harness.state.findTrack(harness.trackId)->sample->edit->startSeconds == doctest::Approx(0.15));

    REQUIRE(harness.bus.undo().ok());
    CHECK_FALSE(harness.state.findTrack(harness.trackId)->sample->edit.has_value());

    // A neutral edit is kept as none.
    REQUIRE(harness.bus.redo().ok());
    REQUIRE(harness.bus.execute(std::make_unique<EditSample>(harness.trackId, SampleEdit{})).ok());
    CHECK_FALSE(harness.state.findTrack(harness.trackId)->sample->edit.has_value());
    // Its undo gives back the edit it replaced, not none.
    REQUIRE(harness.bus.undo().ok());
    REQUIRE(harness.state.findTrack(harness.trackId)->sample->edit.has_value());
    CHECK(harness.state.findTrack(harness.trackId)->sample->edit->startSeconds == doctest::Approx(0.15));
}

TEST_CASE("sample.edit on an audio clip leaves its copies alone, and replays from its payload")
{
    Harness harness;
    const auto first = AudioClipId::generate();
    const auto second = AudioClipId::generate();
    REQUIRE(harness.bus.execute(std::make_unique<PlaceAudio>(first, harness.trackId, bass(), 0.0)).ok());
    REQUIRE(harness.bus.execute(std::make_unique<PlaceAudio>(second, harness.trackId, bass(), 8.0)).ok());

    const EditSample command{first, cut()};
    auto replayed = EditSample::fromPayload(command.payload());
    REQUIRE(replayed.ok());
    REQUIRE(harness.bus.execute(std::move(replayed).value()).ok());

    CHECK(harness.state.findAudioClip(first)->sample.edit == cut());
    CHECK_FALSE(harness.state.findAudioClip(second)->sample.edit.has_value());

    // The state serialized and read back keeps it.
    const auto state = ProjectState::fromValue(harness.state.toValue());
    REQUIRE(state.ok());
    CHECK(state.value().findAudioClip(first)->sample.edit == cut());
}

TEST_CASE("sample.edit is refused on a track without a sample, and outside the file")
{
    Harness harness;
    CHECK(harness.bus.execute(std::make_unique<EditSample>(harness.trackId, cut())).code() ==
          ErrorCode::notFound);

    REQUIRE(harness.bus.execute(std::make_unique<SetTrackSample>(harness.trackId, bass(1.0))).ok());
    CHECK(harness.bus.execute(std::make_unique<EditSample>(harness.trackId, cut())).code() ==
          ErrorCode::invalidArgument); // its end, 1.2 s, is past the file's 1 s
}

// « Accorder en do »: what the page and the Proof panel propose.

namespace
{

daw::domain::kit::Features heardAt(int pitchClass, double cents)
{
    daw::domain::kit::Features features;
    features.pitched = true;
    features.pitchClass = pitchClass;
    features.cents = cents;
    return features;
}

} // namespace

TEST_CASE("tuning: a D twelve cents sharp goes down two semitones and twelve cents to C")
{
    const auto tuning = daw::ui::tuningOf(heardAt(2, 12.0), SampleEdit{}, 120.0, 0);
    CHECK(tuning.pitched);
    CHECK(tuning.measured == "r\xC3\xA9 + 12 cents");
    CHECK(tuning.said == "\xE2\x88\x92"
                         "2 demi-tons \xE2\x88\x92"
                         "12 cents pour do");
    REQUIRE(tuning.proposed.has_value());
    CHECK(tuning.proposed->pitchCents == doctest::Approx(-212.0));
}

TEST_CASE("tuning: no clear pitch, or already on the note, proposes nothing")
{
    daw::domain::kit::Features noise;
    const auto unpitched = daw::ui::tuningOf(noise, SampleEdit{}, 120.0, 0);
    CHECK_FALSE(unpitched.pitched);
    CHECK_FALSE(unpitched.proposed.has_value());
    CHECK(unpitched.measured == "pas de hauteur claire : rien \xC3\xA0 accorder");
    CHECK(unpitched.said.empty());

    const auto there = daw::ui::tuningOf(heardAt(0, 0.4), SampleEdit{}, 120.0, 0);
    CHECK_FALSE(there.proposed.has_value());
    CHECK(there.said == "d\xC3\xA9j\xC3\xA0 en do");
}

TEST_CASE("tuning: the pitch the edit already gives, and a resampled stretch, are counted")
{
    // Three semitones up already: heard as F twelve cents sharp, five semitones from C.
    SampleEdit raised;
    raised.pitchCents = 300.0;
    const auto up = daw::ui::tuningOf(heardAt(2, 12.0), raised, 120.0, 0);
    CHECK(up.measured == "fa + 12 cents");
    REQUIRE(up.proposed.has_value());
    CHECK(up.proposed->pitchCents == doctest::Approx(-212.0));

    // Twice as long, resampled: an octave down, still a D; the proposal keeps the octave.
    SampleEdit slow;
    slow.stretch = SampleEdit::Stretch::ratio;
    slow.ratio = 2.0;
    const auto down = daw::ui::tuningOf(heardAt(2, 12.0), slow, 120.0, 0);
    CHECK(down.measured == "r\xC3\xA9 + 12 cents");
    REQUIRE(down.proposed.has_value());
    CHECK(sample::heardCents(*down.proposed, 120.0) == doctest::Approx(-1200.0 - 212.0));

    // Past the page's two octaves: nothing to propose, though the pitch is said.
    SampleEdit low;
    low.pitchCents = -2380.0;
    const auto past = daw::ui::tuningOf(heardAt(5, 0.0), low, 120.0, 0);
    CHECK(past.pitched);
    CHECK_FALSE(past.proposed.has_value());
    CHECK(past.said.empty());

    // Towards the Direction's tonic.
    const auto toA = daw::ui::tuningOf(heardAt(2, 12.0), SampleEdit{}, 120.0, 9);
    CHECK(toA.said == "\xE2\x88\x92"
                      "5 demi-tons \xE2\x88\x92"
                      "12 cents pour la");
}

TEST_CASE("tuning: a pitch is said by its note and its cents")
{
    CHECK(daw::ui::describePitch(2, 12.0) == "r\xC3\xA9 + 12 cents");
    CHECK(daw::ui::describePitch(2, 0.3) == "r\xC3\xA9");
    CHECK(daw::ui::describePitch(9, -8.0) == "la \xE2\x88\x92 8 cents");
}

// The shape the canvas and the page draw for an edit.

namespace
{

// One second rising from silence to full scale.
daw::ui::WaveformPeaks ramp()
{
    daw::ui::WaveformPeaks peaks;
    peaks.seconds = 1.0;
    for (int bucket = 0; bucket < daw::ui::WaveformPeaks::bucketsPerSecond; ++bucket)
    {
        const auto level =
            static_cast<float>(bucket) / static_cast<float>(daw::ui::WaveformPeaks::bucketsPerSecond);
        peaks.minimum.push_back(-level);
        peaks.maximum.push_back(level);
    }
    return peaks;
}

} // namespace

TEST_CASE("peaks: an edit draws the part kept, reversed, faded, normalized, for as long as it plays")
{
    SampleEdit edit;
    edit.startSeconds = 0.25;
    edit.endSeconds = 0.75;
    auto shape = ramp().edited(edit, 120.0);
    CHECK(shape.seconds == doctest::Approx(0.5));
    REQUIRE(shape.maximum.size() == 200);
    CHECK(shape.maximum.front() == doctest::Approx(0.25).epsilon(0.01));
    CHECK(shape.maximum.back() == doctest::Approx(0.75).epsilon(0.01));
    CHECK(shape.minimum.back() == doctest::Approx(-0.75).epsilon(0.01));

    edit.reverse = true;
    shape = ramp().edited(edit, 120.0);
    CHECK(shape.maximum.front() == doctest::Approx(0.75).epsilon(0.01));
    CHECK(shape.maximum.back() == doctest::Approx(0.25).epsilon(0.01));

    edit.reverse = false;
    edit.fadeInSeconds = 0.1;
    edit.fadeOutSeconds = 0.1;
    shape = ramp().edited(edit, 120.0);
    CHECK(shape.maximum.front() < 0.01f);
    CHECK(shape.maximum.back() < 0.01f);
    CHECK(shape.maximum[100] == doctest::Approx(0.5).epsilon(0.01)); // the middle, untouched

    edit.fadeInSeconds = 0.0;
    edit.fadeOutSeconds = 0.0;
    edit.normalize = true;
    shape = ramp().edited(edit, 120.0);
    CHECK(*std::max_element(shape.maximum.begin(), shape.maximum.end()) == doctest::Approx(1.0f));

    edit.normalize = false;
    edit.stretch = SampleEdit::Stretch::ratio;
    edit.ratio = 2.0;
    shape = ramp().edited(edit, 120.0);
    CHECK(shape.seconds == doctest::Approx(1.0));
    CHECK(shape.maximum.size() == 400);
}
