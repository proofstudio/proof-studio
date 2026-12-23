// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/domain/generation/Continuation.h"
#include "daw/domain/generation/Harmony.h"
#include "daw/domain/generation/StyleModel.h"
#include "daw/ui/model/SuiteCount.h"

#include <algorithm>
#include <cmath>
#include <memory>
#include <ostream>
#include <set>
#include <string>
#include <vector>

#include <doctest/doctest.h>

using namespace daw::domain;
using namespace daw::domain::generation;

namespace
{

Note note(int pitch, double start, double length)
{
    Note out{};
    out.id = NoteId::generate();
    out.pitch = pitch;
    out.startBeats = start;
    out.lengthBeats = length;
    return out;
}

// A pattern with a row for « Lead » (or a sampler « Kick », or « Keys »), the
// notes given, and a keys row playing Am | F | G | Am under it.
struct Project
{
    Project(std::string name, std::vector<Note> notes, double length, bool sampler = false)
    {
        Track own{};
        own.id = track;
        own.name = std::move(name);
        if (sampler)
        {
            SampleRef sample{};
            sample.blob = BlobRef{std::string(64, 'a'), 10};
            sample.name = "Kick.wav";
            sample.format = "wav";
            sample.seconds = 0.2;
            own.sample = sample;
        }
        REQUIRE(state.addTrack(own).ok());

        Track keys{};
        keys.id = TrackId::generate();
        keys.name = "Keys";
        REQUIRE(state.addTrack(keys).ok());

        Pattern pattern{};
        pattern.id = patternId;
        pattern.lengthBeats = length;

        Clip row{};
        row.id = ClipId::generate();
        row.trackId = track;
        row.notes = std::move(notes);
        pattern.clips.push_back(row);

        Clip chords{};
        chords.id = ClipId::generate();
        chords.trackId = keys.id;
        const int triads[4][3] = {{57, 60, 64}, {53, 57, 60}, {55, 59, 62}, {57, 60, 64}};
        for (int bar = 0; bar < 4; ++bar)
            for (const auto pitch : triads[bar])
                chords.notes.push_back(note(pitch, bar * 4.0, 4.0));
        pattern.clips.push_back(chords);
        REQUIRE(state.addPattern(pattern).ok());
    }

    [[nodiscard]] SuiteRequest request(double room = 64.0) const
    {
        const auto* pattern = state.findPattern(patternId);
        const auto range = suiteRange(pattern->findClipForTrack(track)->notes, 4.0, room);
        REQUIRE(range.has_value());
        auto built = suiteRequest(state, patternId, track, *range);
        REQUIRE(built.ok());
        return built.value();
    }

    ProjectState state;
    TrackId track{TrackId::generate()};
    PatternId patternId{PatternId::generate()};
};

// Two bars of a melody in A minor, eighths and quarters.
std::vector<Note> twoBars()
{
    return {note(69, 0.0, 0.5),
            note(72, 0.5, 0.5),
            note(71, 1.0, 1.0),
            note(69, 2.0, 1.0),
            note(67, 3.0, 1.0),
            note(65, 4.0, 1.0),
            note(64, 5.0, 0.5),
            note(65, 5.5, 0.5),
            note(67, 6.0, 1.5)};
}

// A bar of a kit on General MIDI's keys: kick, snare, hats in eighths.
std::vector<Note> kitBar()
{
    std::vector<Note> hits{
        note(36, 0.0, 0.25), note(38, 1.0, 0.25), note(36, 2.0, 0.25), note(38, 3.0, 0.25)};
    for (int eighth = 0; eighth < 8; ++eighth)
        hits.push_back(note(42, eighth * 0.5, 0.25));
    return hits;
}

const StyleModel& model()
{
    static const auto fallback = StyleModel::fallback();
    return fallback;
}

} // namespace

TEST_CASE("suiteBars: one to four bars, towards an even phrase")
{
    CHECK(suiteBars(1) == 1);
    CHECK(suiteBars(2) == 2);
    CHECK(suiteBars(3) == 1);
    CHECK(suiteBars(4) == 4);
    CHECK(suiteBars(5) == 1);
    CHECK(suiteBars(6) == 2);
    CHECK(suiteBars(7) == 1);
    CHECK(suiteBars(8) == 4);
    CHECK(suiteBars(12) == 4);
}

TEST_CASE("suiteRequest: a channel whose card waits for its keeping is not heard by the suite")
{
    const Project project{"Lead", twoBars(), 16.0};
    TrackId keys{};
    for (const auto& track : project.state.tracks())
        if (track.name == "Keys")
            keys = track.id;
    REQUIRE_FALSE(keys.isNil());
    const auto* pattern = project.state.findPattern(project.patternId);
    const auto range = suiteRange(pattern->findClipForTrack(project.track)->notes, 4.0, 64.0);
    REQUIRE(range.has_value());

    CHECK_FALSE(project.request().context.harmony.empty());
    const auto unkept = suiteRequest(project.state, project.patternId, project.track, *range, {keys});
    REQUIRE(unkept.ok());
    CHECK(unkept.value().context.harmony.empty());
}

TEST_CASE("suiteRange: from the bar line after the last note, as long as the unit, cut by the room")
{
    const auto range = suiteRange(twoBars(), 4.0, 64.0);
    REQUIRE(range.has_value());
    CHECK(range->unitFromBeats == doctest::Approx(0.0));
    CHECK(range->fromBeats == doctest::Approx(8.0));
    CHECK(range->toBeats == doctest::Approx(16.0));
    CHECK(range->unitBars == 2);
    CHECK(range->unitsWritten == 1);

    // Written from the second bar, ending on a bar line: one bar, then one.
    const auto late = suiteRange({note(60, 4.0, 2.0), note(62, 6.0, 2.0)}, 4.0, 64.0);
    REQUIRE(late.has_value());
    CHECK(late->unitFromBeats == doctest::Approx(4.0));
    CHECK(late->fromBeats == doctest::Approx(8.0));
    CHECK(late->toBeats == doctest::Approx(12.0));

    // Three bars: one bar, the fourth of the phrase.
    const auto three = suiteRange({note(60, 0.0, 1.0), note(62, 9.0, 1.0)}, 4.0, 64.0);
    REQUIRE(three.has_value());
    CHECK(three->unitBars == 1);
    CHECK(three->unitsWritten == 3);
    CHECK(three->fromBeats == doctest::Approx(12.0));

    // The next block at beat 10: the suite stops there; at the suite's start, none.
    const auto cut = suiteRange(twoBars(), 4.0, 10.0);
    REQUIRE(cut.has_value());
    CHECK(cut->toBeats == doctest::Approx(10.0));
    CHECK_FALSE(suiteRange(twoBars(), 4.0, 8.0).has_value());
    CHECK_FALSE(suiteRange({}, 4.0, 64.0).has_value());
}

TEST_CASE("suiteLetter: the default form one unit further, then B and A' in turn")
{
    CHECK(suiteLetter(Role::melody, 1, 0) == Letter::aVaried); // AA'
    CHECK(suiteLetter(Role::melody, 2, 0) == Letter::b);       // AAB
    CHECK(suiteLetter(Role::melody, 3, 0) == Letter::aReturn); // AABA
    CHECK(suiteLetter(Role::bass, 3, 0) == Letter::b);         // AAAB
    CHECK(suiteLetter(Role::rhythm, 1, 0) == Letter::a);       // a loop
    CHECK(suiteLetter(Role::chords, 2, 0) == Letter::a);
    CHECK(suiteLetter(Role::melody, 1, 1) == Letter::b);
    CHECK(suiteLetter(Role::melody, 1, 2) == Letter::aVaried);
}

TEST_CASE("continueRow: a melody's suite is in its range, in the key, and the same on every draw")
{
    const Project project{"Lead", twoBars(), 8.0}; // the suite is past the pattern's end
    const auto request = project.request();
    CHECK(request.context.fromBeats == doctest::Approx(0.0));
    CHECK(request.context.toBeats == doctest::Approx(16.0));
    CHECK(request.constraints.role.value == Role::melody);
    CHECK(request.constraints.key.value == Key{9, Mode::minor});

    const auto suite = continueRow(request, model());
    REQUIRE_FALSE(suite.empty());
    for (const auto& ghost : suite)
    {
        CHECK(ghost.startBeats >= 8.0 - 1e-9);
        CHECK(ghost.startBeats + ghost.lengthBeats <= 16.0 + 1e-9);
        CHECK(isLegal(ghost.pitch, request.constraints.key.value));
    }
    CHECK(continueRow(request, model()) == suite);

    // Other variants: other notes, each in the range too.
    std::set<std::vector<int>> distinct;
    for (int variant = 0; variant < 4; ++variant)
    {
        auto other = request;
        other.variant = variant;
        std::vector<int> pitches;
        for (const auto& ghost : continueRow(other, model()))
        {
            CHECK(ghost.startBeats >= 8.0 - 1e-9);
            pitches.push_back(ghost.pitch * 1000 + static_cast<int>(std::lround(ghost.startBeats * 4.0)));
        }
        distinct.insert(pitches);
    }
    CHECK(distinct.size() > 1);
}

TEST_CASE("continueRow: a drum loop's first suite is the unit again, a bar later")
{
    const std::vector<Note> hits{note(36, 0.0, 0.25), note(36, 1.5, 0.25), note(36, 2.5, 0.25)};
    const Project project{"Kick", hits, 4.0, true};
    const auto request = project.request();
    CHECK(request.constraints.role.value == Role::rhythm);
    CHECK(request.range.fromBeats == doctest::Approx(4.0));

    const auto suite = continueRow(request, model());
    REQUIRE(suite.size() == hits.size());
    for (std::size_t i = 0; i < hits.size(); ++i)
    {
        CHECK(suite[i].startBeats == doctest::Approx(hits[i].startBeats + 4.0));
        CHECK(suite[i].pitch == 36);
    }

    // Another draw stays on the key played, not on the channel's own (60).
    auto other = request;
    other.variant = 1;
    for (const auto& ghost : continueRow(other, model()))
        CHECK(ghost.pitch == 36);

    // A sample played on several keys is one sound: its second half on one key, none kept under it.
    const Project tuned{
        "Kick", {note(36, 0.0, 0.5), note(36, 1.0, 0.5), note(39, 2.0, 0.5), note(41, 3.0, 0.5)}, 4.0, true};
    other = tuned.request();
    other.variant = 1;
    for (const auto& ghost : continueRow(other, model()))
        CHECK(ghost.pitch == 36);
}

TEST_CASE("continueRow: a kit on a channel without a sample is continued on its own keys")
{
    const auto startsOf = [](const std::vector<GhostNote>& notes, int pitch)
    {
        std::set<double> starts;
        for (const auto& ghost : notes)
            if (ghost.pitch == pitch)
                starts.insert(ghost.startBeats);
        return starts;
    };

    for (const auto* name : {"Piste 1", "Batterie"})
    {
        CAPTURE(name);
        const Project project{name, kitBar(), 4.0};
        const auto request = project.request();
        CHECK(request.constraints.role.value == Role::rhythm);

        // First the bar again, hit by hit.
        const auto again = continueRow(request, model());
        CHECK(again.size() == kitBar().size());
        CHECK(startsOf(again, 36) == std::set<double>{4.0, 6.0});
        CHECK(startsOf(again, 38) == std::set<double>{5.0, 7.0});
        CHECK(startsOf(again, 42) == std::set<double>{4.0, 4.5, 5.0, 5.5, 6.0, 6.5, 7.0, 7.5});

        // Then a B: the kick's second half drawn again, its first half and the other keys kept.
        auto other = request;
        other.variant = 1;
        const auto contrast = continueRow(other, model());
        CHECK(startsOf(contrast, 38) == startsOf(again, 38));
        CHECK(startsOf(contrast, 42) == startsOf(again, 42));
        const auto kicks = startsOf(contrast, 36);
        CHECK(kicks != startsOf(again, 36));
        CHECK(kicks.count(4.0) == 1);
        CHECK(std::count_if(kicks.begin(), kicks.end(), [](double start) { return start < 6.0; }) == 1);

        // Whatever the draw, never a key the person did not play.
        for (int variant = 0; variant < 8; ++variant)
        {
            other.variant = variant;
            for (const auto& ghost : continueRow(other, model()))
                CHECK((ghost.pitch == 36 || ghost.pitch == 38 || ghost.pitch == 42));
        }
    }

    // A bass on the kit's own keys moves, it never hits together.
    const Project bass{"Piste 1", {note(36, 0.0, 1.0), note(39, 1.0, 1.0), note(43, 2.0, 1.0)}, 4.0};
    CHECK(bass.request().constraints.role.value == Role::bass);

    // A channel made on the built-in synth: its name says no role.
    const Project synth{"Synth", kitBar(), 4.0};
    CHECK(synth.request().constraints.role.value == Role::rhythm);

    // The suite's words for a name come first: a kick for the rack, a bass here.
    const Project named{"Kick 808", kitBar(), 4.0};
    CHECK(named.request().constraints.role.value == Role::bass);

    // The role the person chose decides, not the notes.
    Project chosen{"Piste 1", kitBar(), 4.0};
    REQUIRE(chosen.state.setTrackRole(chosen.track, MixRole::bass).ok());
    CHECK(chosen.request().constraints.role.value == Role::bass);
}

TEST_CASE("continueRow: a kit stays a kit once its suite is written, whatever the draw")
{
    for (const int bars : {1, 4})
    {
        for (int variant = 0; variant < 8; ++variant)
        {
            CAPTURE(bars);
            CAPTURE(variant);
            std::vector<Note> written;
            for (int bar = 0; bar < bars; ++bar)
                for (auto hit : kitBar())
                {
                    hit.startBeats += bar * 4.0;
                    written.push_back(hit);
                }
            const Project before{"Piste 1", written, 16.0};
            auto request = before.request();
            request.variant = variant;
            const auto suite = continueRow(request, model());
            REQUIRE_FALSE(suite.empty());
            for (const auto& ghost : suite)
                written.push_back(note(ghost.pitch, ghost.startBeats, ghost.lengthBeats));
            const Project after{"Piste 1", written, 32.0};
            CHECK(after.request().constraints.role.value == Role::rhythm);
        }
    }
}

TEST_CASE("continueRow: a kit's A' moves or accents one hit, and no more")
{
    // Room before a hit to move it, and long hits on two keys before it: only its own key's is cut.
    const Project project{"Piste 1",
                          {note(36, 0.0, 1.0),
                           note(42, 0.0, 1.0),
                           note(36, 1.0, 0.25),
                           note(38, 2.0, 0.25),
                           note(42, 3.5, 0.25)},
                          4.0};
    auto request = project.request();
    REQUIRE(request.constraints.role.value == Role::rhythm);
    const auto again = continueRow(request, model());
    REQUIRE(again.size() == 5);

    std::set<std::size_t> moved;
    for (int variant = 2; variant < 80; variant += 2)
    {
        CAPTURE(variant);
        request.variant = variant;
        const auto suite = continueRow(request, model());
        REQUIRE(suite.size() == again.size());
        auto changed = 0;
        for (std::size_t i = 0; i < suite.size(); ++i)
        {
            CHECK(suite[i].pitch == again[i].pitch);
            CHECK(suite[i].lengthBeats <= again[i].lengthBeats);
            const auto moves = suite[i].startBeats != doctest::Approx(again[i].startBeats);
            if (moves)
                moved.insert(i);
            if (moves || suite[i].velocity != again[i].velocity)
                ++changed;
        }
        CHECK(changed == 1);
        // The first kick ends where the second starts, at the latest; the first hat as before.
        CHECK(suite[0].startBeats + suite[0].lengthBeats <= suite[2].startBeats + 1e-9);
        CHECK(suite[1].startBeats + suite[1].lengthBeats == doctest::Approx(5.0));
    }
    CHECK(moved.count(2) == 1);
}

TEST_CASE("continueRow: a kit's new kick never opens on a half-time snare")
{
    // Half time: the snare on the third beat, where the kick is not.
    std::vector<Note> hits{note(36, 0.0, 0.25), note(36, 3.5, 0.25), note(38, 2.0, 0.25)};
    for (int eighth = 0; eighth < 8; ++eighth)
        hits.push_back(note(42, eighth * 0.5, 0.25));
    const Project project{"Piste 1", hits, 4.0};
    auto request = project.request();
    for (int variant = 1; variant < 80; variant += 2)
    {
        CAPTURE(variant);
        request.variant = variant;
        for (const auto& ghost : continueRow(request, model()))
            CHECK_FALSE((ghost.pitch == 36 && ghost.startBeats == doctest::Approx(6.0)));
    }
}

TEST_CASE("Context::of: a kit on one channel says nothing of the key")
{
    const Project project{"Piste 1", kitBar(), 16.0};
    TrackId keys{};
    for (const auto& track : project.state.tracks())
        if (track.name == "Keys")
            keys = track.id;

    const auto context = Context::of(project.state, project.patternId, keys, 0.0, 16.0);
    REQUIRE(context.ok());
    CHECK(context.value().harmony.empty());
    CHECK(context.value().project.size() == 12); // the four triads
}

TEST_CASE("continueRow: chords keep their rhythm, and past the first variant their chords move in the key")
{
    std::vector<Note> written;
    for (const auto pitch : {57, 60, 64})
    {
        written.push_back(note(pitch, 0.0, 1.5));
        written.push_back(note(pitch, 2.0, 1.5));
    }
    const Project project{"Chords", written, 4.0};
    auto request = project.request();
    CHECK(request.constraints.role.value == Role::chords);

    const auto loop = continueRow(request, model());
    REQUIRE(loop.size() == written.size());
    std::set<int> starts;
    for (const auto& ghost : loop)
        starts.insert(static_cast<int>(std::lround(ghost.startBeats * 4.0)));
    CHECK(starts == std::set<int>{16, 24});

    auto moved = false;
    for (int variant = 1; variant < 6; ++variant)
    {
        request.variant = variant;
        const auto other = continueRow(request, model());
        REQUIRE(other.size() == loop.size());
        for (std::size_t i = 0; i < other.size(); ++i)
        {
            CHECK(other[i].startBeats == doctest::Approx(loop[i].startBeats));
            CHECK(other[i].lengthBeats == doctest::Approx(loop[i].lengthBeats));
            CHECK(isLegal(other[i].pitch, request.constraints.key.value));
            moved = moved || other[i].pitch != loop[i].pitch;
        }
    }
    CHECK(moved);
}

TEST_CASE("Suite notes as a process of notes sends them: read back the same, refused out of range")
{
    const std::vector<GhostNote> notes{{60, 100, 8.0, 0.5}, {64, 90, 8.5, 1.0}};
    const auto read = ghostsFromValue(toValue(notes));
    REQUIRE(read.ok());
    CHECK(read.value() == notes);

    CHECK_FALSE(ghostsFromValue(toValue({{200, 100, 8.0, 0.5}})).ok());
    CHECK_FALSE(ghostsFromValue(toValue({{60, 0, 8.0, 0.5}})).ok());
    CHECK_FALSE(ghostsFromValue(toValue({{60, 100, 8.0, 0.0}})).ok());
    CHECK_FALSE(ghostsFromValue(Value{"pas une liste"}).ok());
}

TEST_CASE("SuiteRequest::toValue: what a process of notes receives")
{
    const Project project{"Lead", twoBars(), 8.0};
    const auto value = project.request().toValue();
    CHECK(value.find("row")->size() == twoBars().size());
    CHECK(value.find("harmony")->size() == 12);
    CHECK(value.doubleAt("fromBeats").value() == doctest::Approx(8.0));
    CHECK(value.intAt("unitBars").value() == 2);
    CHECK(value.find("constraints")->stringAt("role").value() == "melody");
}

TEST_CASE("SuiteRequest::fromValue reads back what toValue writes: the bench replays the suite of Proof")
{
    const Project project{"Lead", twoBars(), 8.0};
    auto request = project.request();
    CHECK(request.bpm == doctest::Approx(120.0));
    CHECK(request.toValue().doubleAt("patternLength").value() == doctest::Approx(8.0));

    for (int variant = 0; variant < 4; ++variant)
    {
        request.variant = variant;
        const auto read = SuiteRequest::fromValue(request.toValue());
        REQUIRE(read.ok());
        CHECK(read.value().toValue() == request.toValue());
        CHECK(continueRow(read.value(), model()) == continueRow(request, model()));
    }

    auto missing = Value::Object{};
    const auto whole = request.toValue();
    for (const auto& [key, member] : *whole.asObject())
        if (key != "bpm")
            missing.emplace_back(key, member);
    CHECK_FALSE(SuiteRequest::fromValue(Value::object(std::move(missing))).ok());
    CHECK_FALSE(SuiteRequest::fromValue(Value{"pas une demande"}).ok());
}

TEST_CASE("MarkovSource answers before returning, the notes of continueRow")
{
    const Project project{"Lead", twoBars(), 8.0};
    const auto request = project.request();
    MarkovSource source{std::make_shared<const StyleModel>(StyleModel::fallback())};
    CHECK(source.name() == "markov");

    auto answered = false;
    source.suite(request,
                 [&](Result<std::vector<GhostNote>> notes)
                 {
                     answered = true;
                     REQUIRE(notes.ok());
                     CHECK(notes.value() == continueRow(request, model()));
                 });
    CHECK(answered);
}

TEST_CASE("The count of suites: by source and role, written and read back as the machine keeps it")
{
    namespace suite = daw::ui::suite;
    CHECK(suite::keyOf("markov", Role::melody) == "markov.melody");
    CHECK(suite::keyOf("notes", Role::chords) == "notes.chords");

    suite::Counts counts;
    suite::add(counts, suite::keyOf("markov", Role::melody), suite::Outcome::shown);
    suite::add(counts, suite::keyOf("markov", Role::melody), suite::Outcome::shown);
    suite::add(counts, suite::keyOf("markov", Role::melody), suite::Outcome::kept);
    suite::add(counts, suite::keyOf("markov", Role::melody), suite::Outcome::refused);
    suite::add(counts, suite::keyOf("markov", Role::bass), suite::Outcome::shown);
    CHECK(counts.at("markov.melody") == suite::Count{2, 1, 1});
    CHECK(counts.at("markov.bass") == suite::Count{1, 0, 0});

    const auto written = suite::write(counts);
    CHECK(written == "markov.bass=1/0/0;markov.melody=2/1/1");
    CHECK(suite::read(written) == counts);
    CHECK(suite::read("").empty());
}

TEST_CASE("The count of suites: a pair that does not read is left out, the others kept")
{
    namespace suite = daw::ui::suite;
    const auto counts =
        suite::read("markov.melody=3/1/2;=1/1/1;markov.bass=1/0;markov.chords=a/0/0;markov.rhythm=-1/0/0;"
                    "notes.melody=4/2/1/;notes.bass=5/2/3");
    CHECK(counts.size() == 2);
    CHECK(counts.at("markov.melody") == suite::Count{3, 1, 2});
    CHECK(counts.at("notes.bass") == suite::Count{5, 2, 3});
}
