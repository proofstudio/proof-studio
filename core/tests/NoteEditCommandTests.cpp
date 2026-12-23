// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "TestSupport.h"
#include "daw/domain/commands/NoteEditCommands.h"
#include "daw/domain/serialization/Json.h"

#include <memory>
#include <vector>

#include <doctest/doctest.h>

using namespace daw::domain;
using daw::testing::Harness;

namespace
{

// A clip with three notes, deliberately off the grid and in a chord shape, so
// quantizing and transposing both have something to change.
struct Phrase
{
    ClipId clipId{ClipId::generate()};
    std::vector<NoteId> noteIds;

    void record(Harness& harness, std::vector<double> starts, std::vector<int> pitches)
    {
        REQUIRE(harness.bus.execute(harness.createClip(clipId, 0.0, 8.0)).ok());

        for (std::size_t index = 0; index < starts.size(); ++index)
        {
            Note note{};
            note.id = NoteId::generate();
            note.pitch = pitches[index];
            note.velocity = 100;
            note.startBeats = starts[index];
            note.lengthBeats = 0.5;
            REQUIRE(harness.bus.execute(std::make_unique<AddNote>(clipId, note)).ok());
            noteIds.push_back(note.id);
        }
    }

    [[nodiscard]] const Note& note(const Harness& harness, std::size_t index) const
    {
        const auto* clip = harness.state.findClip(clipId);
        REQUIRE(clip != nullptr);
        REQUIRE(clip->notes.size() > index);
        return clip->notes[index];
    }
};

} // namespace

TEST_CASE("a velocity is edited, not only read")
{
    Harness harness;
    Phrase phrase;
    phrase.record(harness, {0.0}, {60});

    REQUIRE(
        harness.bus.execute(std::make_unique<SetNoteVelocity>(phrase.clipId, phrase.noteIds[0], 40)).ok());
    CHECK(phrase.note(harness, 0).velocity == 40);

    REQUIRE(harness.bus.undo().ok());
    CHECK(phrase.note(harness, 0).velocity == 100);

    CHECK(harness.bus.execute(std::make_unique<SetNoteVelocity>(phrase.clipId, phrase.noteIds[0], 0))
              .error()
              .code == ErrorCode::invalidArgument);
    CHECK(harness.bus.execute(std::make_unique<SetNoteVelocity>(phrase.clipId, phrase.noteIds[0], 128))
              .error()
              .code == ErrorCode::invalidArgument);
}

TEST_CASE("a velocity drag is one entry, and two notes stay two")
{
    Harness harness;
    Phrase phrase;
    phrase.record(harness, {0.0, 1.0}, {60, 64});

    const auto before = harness.bus.undoDepth();

    const auto gesture = harness.bus.beginGesture("vélocité");
    for (int step = 100; step > 60; --step)
        REQUIRE(harness.bus
                    .execute(std::make_unique<SetNoteVelocity>(phrase.clipId, phrase.noteIds[0], step),
                             ExecuteOptions{gesture})
                    .ok());
    REQUIRE(harness.bus
                .execute(std::make_unique<SetNoteVelocity>(phrase.clipId, phrase.noteIds[1], 20),
                         ExecuteOptions{gesture})
                .ok());
    REQUIRE(harness.bus.endGesture(gesture).ok());

    CHECK(harness.bus.undoDepth() == before + 2);

    REQUIRE(harness.bus.undo().ok());
    CHECK(phrase.note(harness, 1).velocity == 100);
    CHECK(phrase.note(harness, 0).velocity == 61);
}

TEST_CASE("quantizing snaps starts onto the grid and leaves lengths alone")
{
    Harness harness;
    Phrase phrase;
    phrase.record(harness, {0.07, 0.98, 2.13}, {60, 62, 64});

    REQUIRE(harness.bus.execute(std::make_unique<QuantizeNotes>(phrase.clipId, phrase.noteIds, 0.5)).ok());

    CHECK(phrase.note(harness, 0).startBeats == doctest::Approx(0.0));
    CHECK(phrase.note(harness, 1).startBeats == doctest::Approx(1.0));
    CHECK(phrase.note(harness, 2).startBeats == doctest::Approx(2.0));

    // Lengths untouched: quantizing starts and quantizing durations are two
    // different musical decisions.
    CHECK(phrase.note(harness, 0).lengthBeats == doctest::Approx(0.5));

    REQUIRE(harness.bus.undo().ok());
    CHECK(phrase.note(harness, 0).startBeats == doctest::Approx(0.07));
    CHECK(phrase.note(harness, 2).startBeats == doctest::Approx(2.13));
}

TEST_CASE("quantizing names its notes, and touches no other")
{
    Harness harness;
    Phrase phrase;
    phrase.record(harness, {0.07, 0.98}, {60, 62});

    REQUIRE(harness.bus
                .execute(std::make_unique<QuantizeNotes>(
                    phrase.clipId, std::vector<NoteId>{phrase.noteIds[0]}, 1.0))
                .ok());

    CHECK(phrase.note(harness, 0).startBeats == doctest::Approx(0.0));
    CHECK(phrase.note(harness, 1).startBeats == doctest::Approx(0.98));
}

TEST_CASE("a quantize that names an absent note moves nothing at all")
{
    Harness harness;
    Phrase phrase;
    phrase.record(harness, {0.07, 0.98}, {60, 62});

    const auto before = harness.state.toValue();

    auto refused = harness.bus.execute(std::make_unique<QuantizeNotes>(
        phrase.clipId, std::vector<NoteId>{phrase.noteIds[0], NoteId::generate()}, 1.0));
    CHECK(refused.error().code == ErrorCode::notFound);

    // All-or-nothing: the first note did not move either.
    CHECK(harness.state.toValue() == before);
    CHECK(harness.bus.undoDepth() == 3);

    CHECK(harness.bus.execute(std::make_unique<QuantizeNotes>(phrase.clipId, phrase.noteIds, 0.0))
              .error()
              .code == ErrorCode::invalidArgument);
}

TEST_CASE("transposing moves every named note by the same interval")
{
    Harness harness;
    Phrase phrase;
    phrase.record(harness, {0.0, 0.0, 0.0}, {60, 64, 67});

    REQUIRE(harness.bus.execute(std::make_unique<TransposeNotes>(phrase.clipId, phrase.noteIds, 5)).ok());

    CHECK(phrase.note(harness, 0).pitch == 65);
    CHECK(phrase.note(harness, 1).pitch == 69);
    CHECK(phrase.note(harness, 2).pitch == 72);
    CHECK(phrase.note(harness, 0).startBeats == doctest::Approx(0.0));

    REQUIRE(harness.bus.undo().ok());
    CHECK(phrase.note(harness, 0).pitch == 60);
    CHECK(phrase.note(harness, 2).pitch == 67);
}

TEST_CASE("a transposition that would leave the keyboard is refused whole")
{
    Harness harness;
    Phrase phrase;
    phrase.record(harness, {0.0, 0.0}, {60, 125});

    const auto before = harness.state.toValue();

    auto refused = harness.bus.execute(std::make_unique<TransposeNotes>(phrase.clipId, phrase.noteIds, 6));
    CHECK(refused.error().code == ErrorCode::invalidArgument);

    // Not clamped: a transposition down and back up would otherwise give back
    // a chord the user never played, and undo would stop being the inverse.
    CHECK(harness.state.toValue() == before);
}

TEST_CASE("the editing verbs are rebuilt from their payloads alone")
{
    Harness harness;
    Phrase phrase;
    phrase.record(harness, {0.07, 0.98, 2.13}, {60, 64, 67});

    REQUIRE(harness.bus.execute(std::make_unique<QuantizeNotes>(phrase.clipId, phrase.noteIds, 0.25)).ok());
    REQUIRE(harness.bus.execute(std::make_unique<TransposeNotes>(phrase.clipId, phrase.noteIds, -12)).ok());
    REQUIRE(
        harness.bus.execute(std::make_unique<SetNoteVelocity>(phrase.clipId, phrase.noteIds[1], 30)).ok());

    std::vector<std::string> lines;
    for (const auto& envelope : harness.bus.journal())
        lines.push_back(json::write(envelope));

    ProjectState replayed;
    const auto registry = CommandRegistry::withBuiltinCommands();
    CommandBus bus{replayed, registry};
    REQUIRE(bus.execute(std::make_unique<AddTrack>(harness.trackId, "Piste 1", 0.0)).ok());

    for (const auto& line : lines)
    {
        const auto envelope = json::read(line);
        REQUIRE(envelope.ok());
        REQUIRE(bus.executeSerialized(envelope.value()).ok());
    }

    CHECK(replayed == harness.state);
}

TEST_CASE("a payload naming no note is refused rather than treated as all of them")
{
    const auto registry = CommandRegistry::withBuiltinCommands();
    const auto clipId = ClipId::generate();

    CHECK(registry
              .create(QuantizeNotes::commandType,
                      Value::object({{"clipId", Value{clipId.toString()}},
                                     {"noteIds", Value::array({})},
                                     {"gridBeats", Value{0.25}}}))
              .error()
              .code == ErrorCode::invalidPayload);

    CHECK(registry
              .create(TransposeNotes::commandType,
                      Value::object({{"clipId", Value{clipId.toString()}}, {"semitones", Value{2}}}))
              .error()
              .code == ErrorCode::invalidPayload);
}

TEST_CASE("a phrase gets its lyrics in one entry, and undoing gives back the project to the byte")
{
    Harness harness;
    Phrase phrase;
    phrase.record(harness, {0.0, 1.0, 2.0}, {60, 62, 64});

    const auto before = harness.state.toValue();
    const auto depth = harness.bus.undoDepth();
    // A note that sings nothing is written as it always was: no key at all.
    CHECK_FALSE(phrase.note(harness, 0).toValue().contains("lyric"));

    REQUIRE(
        harness.bus
            .execute(std::make_unique<SetNoteLyrics>(
                phrase.clipId,
                std::vector<SetNoteLyrics::Lyric>{
                    {phrase.noteIds[0], "night"}, {phrase.noteIds[1], "comes"}, {phrase.noteIds[2], "-"}}))
            .ok());
    CHECK(harness.bus.undoDepth() == depth + 1);
    CHECK(phrase.note(harness, 0).lyric == "night");
    CHECK(phrase.note(harness, 2).lyric == "-");

    // The lyric goes through the note's own writing and reading.
    const auto written = phrase.note(harness, 1).toValue();
    CHECK(written.stringAt("lyric").value() == "comes");
    CHECK(Note::fromValue(written).value() == phrase.note(harness, 1));

    // An empty text removes it; the same note named twice keeps the last, and
    // undoing gives back what it sang before the first.
    REQUIRE(harness.bus
                .execute(std::make_unique<SetNoteLyrics>(
                    phrase.clipId,
                    std::vector<SetNoteLyrics::Lyric>{{phrase.noteIds[0], ""}, {phrase.noteIds[0], "down"}}))
                .ok());
    CHECK(phrase.note(harness, 0).lyric == "down");
    REQUIRE(harness.bus.undo().ok());
    CHECK(phrase.note(harness, 0).lyric == "night");

    REQUIRE(harness.bus.undo().ok());
    CHECK(harness.state.toValue() == before);
}

TEST_CASE("lyrics that name an absent note, or hold no syllable, write nothing at all")
{
    Harness harness;
    Phrase phrase;
    phrase.record(harness, {0.0, 1.0}, {60, 62});
    const auto before = harness.state.toValue();
    const auto depth = harness.bus.undoDepth();

    CHECK(harness.bus
              .execute(std::make_unique<SetNoteLyrics>(
                  phrase.clipId,
                  std::vector<SetNoteLyrics::Lyric>{{phrase.noteIds[0], "la"}, {NoteId::generate(), "la"}}))
              .error()
              .code == ErrorCode::notFound);
    CHECK(harness.bus
              .execute(std::make_unique<SetNoteLyrics>(
                  phrase.clipId,
                  std::vector<SetNoteLyrics::Lyric>{
                      {phrase.noteIds[0], "la"},
                      {phrase.noteIds[1], std::string(Note::longestLyric + 1, 'a')}}))
              .error()
              .code == ErrorCode::invalidArgument);
    CHECK(harness.bus
              .execute(std::make_unique<SetNoteLyrics>(
                  phrase.clipId, std::vector<SetNoteLyrics::Lyric>{{phrase.noteIds[0], "la\nla"}}))
              .error()
              .code == ErrorCode::invalidArgument);

    // No note named: refused when applied too, or its undo record could not be read back.
    CHECK(harness.bus
              .execute(std::make_unique<SetNoteLyrics>(phrase.clipId, std::vector<SetNoteLyrics::Lyric>{}))
              .error()
              .code == ErrorCode::invalidArgument);

    CHECK(harness.state.toValue() == before);
    CHECK(harness.bus.undoDepth() == depth);

    const auto registry = CommandRegistry::withBuiltinCommands();
    CHECK(registry
              .create(
                  SetNoteLyrics::commandType,
                  Value::object({{"clipId", Value{phrase.clipId.toString()}}, {"lyrics", Value::array({})}}))
              .error()
              .code == ErrorCode::invalidPayload);
}

TEST_CASE("notes glide in one entry, and undoing gives back the project to the byte")
{
    Harness harness;
    Phrase phrase;
    phrase.record(harness, {0.0, 1.0, 2.0}, {37, 44, 37});

    const auto before = harness.state.toValue();
    const auto depth = harness.bus.undoDepth();
    // A note that does not glide is written as it always was: no key at all.
    CHECK_FALSE(phrase.note(harness, 1).toValue().contains("glide"));

    REQUIRE(harness.bus
                .execute(std::make_unique<SetNoteGlide>(
                    phrase.clipId, std::vector<NoteId>{phrase.noteIds[1], phrase.noteIds[2]}, true))
                .ok());
    CHECK(harness.bus.undoDepth() == depth + 1);
    CHECK_FALSE(phrase.note(harness, 0).glide);
    CHECK(phrase.note(harness, 1).glide);
    CHECK(phrase.note(harness, 2).glide);

    // The glide goes through the note's own writing and reading, note.add's payload with it.
    const auto written = phrase.note(harness, 1).toValue();
    CHECK(written.boolAt("glide").value());
    CHECK(Note::fromValue(written).value() == phrase.note(harness, 1));

    // One stops gliding, one already did not: undoing gives back each as it was.
    REQUIRE(harness.bus
                .execute(std::make_unique<SetNoteGlide>(
                    phrase.clipId, std::vector<NoteId>{phrase.noteIds[0], phrase.noteIds[2]}, false))
                .ok());
    CHECK_FALSE(phrase.note(harness, 2).glide);
    REQUIRE(harness.bus.undo().ok());
    CHECK_FALSE(phrase.note(harness, 0).glide);
    CHECK(phrase.note(harness, 2).glide);

    REQUIRE(harness.bus.undo().ok());
    CHECK(harness.state.toValue() == before);
}

TEST_CASE("a glide that names an absent note, or none, changes nothing at all")
{
    Harness harness;
    Phrase phrase;
    phrase.record(harness, {0.0, 1.0}, {37, 44});
    const auto before = harness.state.toValue();
    const auto depth = harness.bus.undoDepth();

    CHECK(harness.bus
              .execute(std::make_unique<SetNoteGlide>(
                  phrase.clipId, std::vector<NoteId>{phrase.noteIds[1], NoteId::generate()}, true))
              .error()
              .code == ErrorCode::notFound);
    CHECK(harness.bus.execute(std::make_unique<SetNoteGlide>(phrase.clipId, std::vector<NoteId>{}, true))
              .error()
              .code == ErrorCode::invalidArgument);
    CHECK(harness.state.toValue() == before);
    CHECK(harness.bus.undoDepth() == depth);

    const auto registry = CommandRegistry::withBuiltinCommands();
    CHECK_FALSE(registry
                    .create(SetNoteGlide::commandType,
                            Value::object({{"clipId", Value{phrase.clipId.toString()}},
                                           {"noteIds", Value::array({Value{phrase.noteIds[0].toString()}})},
                                           {"glide", Value{std::string{"oui"}}}}))
                    .ok());
    // A glide that is not a truth, in a note: refused, not read as false.
    auto noted = phrase.note(harness, 0).toValue();
    static_cast<void>(noted.set("glide", Value{std::int64_t{1}}));
    CHECK_FALSE(Note::fromValue(noted).ok());
}
