// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "TestSupport.h"
#include "daw/domain/commands/NoteCommands.h"
#include "daw/domain/commands/PatternCommands.h"
#include "daw/domain/copilot/NotesWriting.h"
#include "daw/domain/copilot/Tools.h"
#include "daw/domain/serialization/Json.h"
#include "daw/ui/model/CopilotRequest.h"

#include <algorithm>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include <doctest/doctest.h>

using namespace daw::domain;
using namespace daw::domain::copilot;
namespace request = daw::ui::copilot;

namespace
{

struct Written
{
    double start;
    double length;
    int pitch;
    int velocity{100};
};

// A song written by its commands, channels named as a person names them (the roles come from the names).
struct Song
{
    daw::testing::Harness harness;
    std::map<std::string, TrackId> channels;
    std::map<std::string, ClipId> rows; // « pattern/channel »

    void channel(const std::string& name)
    {
        const auto track = TrackId::generate();
        REQUIRE(harness.bus.execute(std::make_unique<AddTrack>(track, name)).ok());
        channels[name] = track;
    }

    PatternId pattern(const std::string& name, double lengthBeats)
    {
        const auto id = PatternId::generate();
        REQUIRE(harness.bus.execute(std::make_unique<CreatePattern>(id, name, lengthBeats)).ok());
        return id;
    }

    ClipId row(PatternId pattern, const std::string& channelName, const std::vector<Written>& notes)
    {
        const auto clip = ClipId::generate();
        REQUIRE(
            harness.bus.execute(std::make_unique<AddPatternTrack>(pattern, clip, channels.at(channelName)))
                .ok());
        for (const auto& written : notes)
        {
            Note note{};
            note.id = NoteId::generate();
            note.pitch = written.pitch;
            note.velocity = written.velocity;
            note.startBeats = written.start;
            note.lengthBeats = written.length;
            REQUIRE(harness.bus.execute(std::make_unique<AddNote>(clip, note)).ok());
        }
        return clip;
    }

    // Bars counted from 1.
    void place(PatternId pattern, int bar)
    {
        REQUIRE(harness.bus
                    .execute(std::make_unique<PlacePattern>(
                        PlacementId::generate(), pattern, static_cast<double>(bar - 1) * 4.0))
                    .ok());
    }

    [[nodiscard]] const ProjectState& state() const { return harness.state; }
};

// La mineur, four bars: Am, F, C, E, each triad held a bar. The sol sharp of the last one leaves no doubt
// with do majeur, which Am, F, C, G would be read as.
std::vector<Written> chordRows()
{
    const std::vector<std::vector<int>> triads{{57, 60, 64}, {53, 57, 60}, {48, 52, 55}, {52, 56, 59}};
    std::vector<Written> notes;
    for (std::size_t bar = 0; bar < triads.size(); ++bar)
        for (const auto pitch : triads[bar])
            notes.push_back({static_cast<double>(bar) * 4.0, 4.0, pitch});
    return notes;
}

Value noteOf(const Written& written)
{
    return Value::array({Value{written.start},
                         Value{written.length},
                         Value{static_cast<std::int64_t>(written.pitch)},
                         Value{static_cast<std::int64_t>(written.velocity)}});
}

Value payloadOf(ClipId clip, const std::vector<Written>& notes, const std::string& role = "melody")
{
    Value::Array items;
    for (const auto& written : notes)
        items.push_back(noteOf(written));
    return Value::object({{"clipId", Value{clip.toString()}},
                          {"role", Value{role}},
                          {"notes", Value::array(std::move(items))}});
}

// One line alone in a pattern of `lengthBeats`.
struct Line
{
    explicit Line(double lengthBeats = 16.0)
    {
        song.channel("Lead");
        pattern = song.pattern("Lead", lengthBeats);
        clip = song.row(pattern, "Lead", {});
    }

    Song song;
    PatternId pattern{};
    ClipId clip{};
};

std::string refusalOf(const ProjectState& state, const Value& payload)
{
    const auto read = readWrittenNotes(state, payload);
    REQUIRE_FALSE(read.ok());
    return read.error().message;
}

bool says(const std::string& text, const std::string& part)
{
    return text.find(part) != std::string::npos;
}

} // namespace

TEST_CASE("notes.write is offered with its schema and is no command of the registry")
{
    const auto tool = notesTool();
    CHECK(tool.name == "notes.write");
    CHECK(tool.offeredToModel);
    const auto* required = tool.schema.find("required");
    REQUIRE(required != nullptr);
    CHECK(required->size() == 3);
    REQUIRE(tool.schema.find("properties") != nullptr);
    CHECK(tool.schema.find("properties")->find("notes") != nullptr);
    CHECK(tool.schema.find("properties")->find("replace") != nullptr);

    // No verb: the registry does not know it, and the table of the commands does not hold it.
    const auto registry = CommandRegistry::withBuiltinCommands();
    const auto types = registry.types();
    CHECK(std::find(types.begin(), types.end(), std::string{notesToolName}) == types.end());
    for (const auto& builtin : builtinTools())
        CHECK(builtin.name != notesToolName);
}

TEST_CASE("a written line is read whole, in time, before anything is written")
{
    Line line;
    const auto before = json::write(line.song.state().toValue());
    const auto read =
        readWrittenNotes(line.song.state(),
                         payloadOf(line.clip, {{2.0, 1.0, 64, 90}, {0.0, 0.5, 69}, {0.0, 0.5, 60}}, "bass"));
    REQUIRE(read.ok());
    const auto& written = read.value();
    CHECK(written.clipId == line.clip);
    CHECK(written.patternId == line.pattern);
    CHECK(written.role == generation::Role::bass);
    CHECK(written.replace);
    REQUIRE(written.notes.size() == 3);
    CHECK(written.notes[0].pitch == 60);
    CHECK(written.notes[1].pitch == 69);
    CHECK(written.notes[2].pitch == 64);
    CHECK(written.notes[2].velocity == 90);
    CHECK(written.notes[2].startBeats == doctest::Approx(2.0));
    CHECK(written.lengthBeats == doctest::Approx(16.0));
    CHECK(json::write(line.song.state().toValue()) == before);

    // What the model is told it wrote is what was read, not what it meant.
    const auto said = written.toValue(4.0);
    CHECK(said.intAt("written").value() == 3);
    CHECK(said.intAt("lowest").value() == 60);
    CHECK(said.intAt("highest").value() == 69);
    CHECK(said.doubleAt("bars").value() == doctest::Approx(4.0));
}

TEST_CASE("a note the project cannot hold is refused by its rank and nothing is read")
{
    Line line;
    const auto& state = line.song.state();
    const auto one = [&](const Written& bad)
    { return refusalOf(state, payloadOf(line.clip, {{0.0, 1.0, 60}, bad})); };

    CHECK(says(one({1.0, 1.0, 128}), "notes[1]"));
    CHECK(says(one({1.0, 1.0, 128}), "hauteur"));
    CHECK(says(one({1.0, 1.0, -1}), "hauteur"));
    CHECK(says(one({1.0, 1.0, 60, 0}), "vélocité"));
    CHECK(says(one({1.0, 1.0, 60, 128}), "vélocité"));
    CHECK(says(one({1.0, 0.01, 60}), "trop courte"));
    CHECK(says(one({1.0, 0.0, 60}), "trop courte"));
    CHECK(says(one({-0.5, 1.0, 60}), "avant le début"));
    CHECK(says(one({4.0 * writtenBarsLimit, 1.0, 60}), "mesures au plus"));
    CHECK(says(one({0.0, 2.0, 60}), "deux fois"));

    // A pitch between two keys, a note of three numbers, a word where a number goes.
    auto half = payloadOf(line.clip, {});
    REQUIRE(
        half.set("notes", Value::array({Value::array({Value{0.0}, Value{1.0}, Value{60.5}, Value{100}})})));
    CHECK(says(refusalOf(state, half), "hauteur"));
    auto three = payloadOf(line.clip, {});
    REQUIRE(three.set("notes", Value::array({Value::array({Value{0.0}, Value{1.0}, Value{60}})})));
    CHECK(says(refusalOf(state, three), "quatre nombres"));
    auto five = payloadOf(line.clip, {});
    REQUIRE(five.set(
        "notes", Value::array({Value::array({Value{0.0}, Value{1.0}, Value{60}, Value{100}, Value{0.5}})})));
    CHECK(says(refusalOf(state, five), "quatre nombres"));
    auto word = payloadOf(line.clip, {});
    REQUIRE(
        word.set("notes", Value::array({Value::array({Value{0.0}, Value{1.0}, Value{"do"}, Value{100}})})));
    CHECK(says(refusalOf(state, word), "quatre nombres"));

    CHECK(says(refusalOf(state, payloadOf(line.clip, {})), "vide"));
    CHECK(says(refusalOf(state, payloadOf(line.clip, {{0.0, 1.0, 60}}, "rhythm")), "pattern.generate"));
    CHECK(says(refusalOf(state, payloadOf(ClipId::generate(), {{0.0, 1.0, 60}})), "aucune ligne"));

    std::vector<Written> many;
    for (int index = 0; index <= writtenNotesLimit; ++index)
        many.push_back({index * 0.0625, 0.0625, 60});
    CHECK(says(refusalOf(state, payloadOf(line.clip, many)), "au plus"));
}

TEST_CASE("a written line grows its pattern by whole bars and never moves a length set by hand")
{
    {
        Line line{4.0}; // one bar, as a pattern is born
        const auto read =
            readWrittenNotes(line.song.state(), payloadOf(line.clip, {{0.0, 1.0, 60}, {13.0, 1.0, 62}}));
        REQUIRE(read.ok());
        CHECK(read.value().lengthBeats == doctest::Approx(16.0));

        // A last note that rings past its bar does not make a fifth bar.
        const auto ringing =
            readWrittenNotes(line.song.state(), payloadOf(line.clip, {{0.0, 1.0, 60}, {15.5, 2.0, 62}}));
        REQUIRE(ringing.ok());
        CHECK(ringing.value().lengthBeats == doctest::Approx(16.0));
    }
    {
        Line line{32.0}; // never shorter than it was
        const auto read = readWrittenNotes(line.song.state(), payloadOf(line.clip, {{0.0, 1.0, 60}}));
        REQUIRE(read.ok());
        CHECK(read.value().lengthBeats == doctest::Approx(32.0));
    }
    {
        Line line{4.0};
        REQUIRE(
            line.song.harness.bus.execute(std::make_unique<SetPatternLength>(line.pattern, 6.0, true)).ok());
        const auto inside = readWrittenNotes(line.song.state(), payloadOf(line.clip, {{5.0, 1.0, 60}}));
        REQUIRE(inside.ok());
        CHECK(inside.value().lengthBeats == doctest::Approx(6.0));
        CHECK(says(refusalOf(line.song.state(), payloadOf(line.clip, {{6.0, 1.0, 60}})), "fixés à la main"));
    }
}

TEST_CASE("notes.write reaches the bus as existing commands only, in one entry that one undo takes back")
{
    Line line{4.0};
    auto& harness = line.song.harness;
    Note old{};
    old.id = NoteId::generate();
    old.pitch = 48;
    old.startBeats = 1.0;
    old.lengthBeats = 1.0;
    REQUIRE(harness.bus.execute(std::make_unique<AddNote>(line.clip, old)).ok());
    const auto before = json::write(harness.state.toValue());
    const auto depth = harness.bus.undoDepth();

    const std::vector<Written> asked{{0.0, 0.5, 69, 96}, {0.5, 0.5, 72, 80}, {9.0, 2.0, 76, 110}};
    const std::vector<CommandQueue::Step> steps{{std::string{notesToolName}, payloadOf(line.clip, asked)}};
    const auto expansion =
        request::expand(harness.state, harness.registry, steps, generation::StyleModel::fallback());
    REQUIRE(expansion.ok());
    CHECK(json::write(harness.state.toValue()) == before); // tried on a copy

    // What the model is told back: the step it came from, and the pattern as Proof made it.
    REQUIRE(expansion.written.size() == 1);
    CHECK(expansion.written.front().first == 0);
    CHECK(expansion.written.front().second.intAt("written").value() == 3);
    CHECK(expansion.written.front().second.doubleAt("lengthBeats").value() == doctest::Approx(12.0));

    std::map<std::string, int> types;
    std::vector<std::unique_ptr<Command>> commands;
    for (const auto& step : expansion.steps)
    {
        ++types[step.type];
        auto created = harness.registry.create(step.type, step.payload);
        REQUIRE(created.ok());
        commands.push_back(std::move(created).value());
    }
    CHECK(types.size() == 3);
    CHECK(types[std::string{SetPatternLength::commandType}] == 1);
    CHECK(types[std::string{RemoveNote::commandType}] == 1);
    CHECK(types[std::string{AddNote::commandType}] == 3);

    GroupOptions group{};
    group.label = "une melodie";
    group.origin.actor = Actor::copilot;
    REQUIRE(harness.bus.executeGroup(std::move(commands), group).ok());
    CHECK(harness.bus.undoDepth() == depth + 1);

    // What was asked is what is there: the old note gone, the three written, the pattern three bars long.
    const auto* row = harness.state.findClip(line.clip);
    REQUIRE(row != nullptr);
    REQUIRE(row->notes.size() == asked.size());
    for (const auto& wanted : asked)
    {
        const auto found = std::find_if(row->notes.begin(),
                                        row->notes.end(),
                                        [&wanted](const Note& note)
                                        {
                                            return note.pitch == wanted.pitch &&
                                                   note.velocity == wanted.velocity &&
                                                   note.startBeats == doctest::Approx(wanted.start) &&
                                                   note.lengthBeats == doctest::Approx(wanted.length);
                                        });
        CHECK(found != row->notes.end());
    }
    CHECK(harness.state.findPattern(line.pattern)->lengthBeats == doctest::Approx(12.0));

    REQUIRE(harness.bus.undo().ok());
    CHECK(json::write(harness.state.toValue()) == before);
}

TEST_CASE("a line written beside what is there keeps it, and a refused line stops the request at its rank")
{
    Line line;
    auto& harness = line.song.harness;
    Note old{};
    old.id = NoteId::generate();
    old.pitch = 48;
    old.lengthBeats = 1.0;
    REQUIRE(harness.bus.execute(std::make_unique<AddNote>(line.clip, old)).ok());

    auto beside = payloadOf(line.clip, {{2.0, 1.0, 60}});
    REQUIRE(beside.set("replace", Value{false}));
    const auto read = readWrittenNotes(harness.state, beside);
    REQUIRE(read.ok());
    const auto kept = request::writeCommands(harness.state, read.value());
    REQUIRE(kept.size() == 1);
    CHECK(kept.front()->type() == AddNote::commandType);

    const auto before = json::write(harness.state.toValue());
    const auto tempo = harness.state.tempoPoints().front().id.toString();
    const std::vector<CommandQueue::Step> steps{
        {"tempo.set_bpm", Value::object({{"pointId", Value{tempo}}, {"beatsPerMinute", Value{90.0}}})},
        {std::string{notesToolName}, payloadOf(line.clip, {{0.0, 1.0, 60}, {1.0, 1.0, 200}})},
    };
    const auto expansion =
        request::expand(harness.state, harness.registry, steps, generation::StyleModel::fallback());
    REQUIRE_FALSE(expansion.ok());
    CHECK(expansion.refusal->index == 1);
    CHECK(says(expansion.refusal->message, "notes[1]"));
    CHECK(json::write(harness.state.toValue()) == before);
}

TEST_CASE("the context hears the chords of another pattern laid over the line")
{
    Song song;
    song.channel("Chords");
    song.channel("Lead");
    const auto chords = song.pattern("Accords", 16.0);
    song.row(chords, "Chords", chordRows());
    const auto lead = song.pattern("Lead", 16.0);
    const auto line = song.row(lead, "Lead", {});
    // The lead comes in at the fifth bar, with the chords: nothing plays before, and the read starts there.
    song.place(chords, 5);
    song.place(lead, 5);

    // A transcription nobody kept is not the song yet.
    CHECK(notesContext(song.state(), line, std::nullopt, {song.channels.at("Chords")}).bars.empty());

    const auto context = notesContext(song.state(), line, std::nullopt);
    CHECK(context.laid);
    CHECK(context.lengthBeats == doctest::Approx(16.0));
    REQUIRE(context.key.has_value());
    CHECK(context.key->tonic == 9);
    CHECK(context.key->mode == generation::Mode::minor);
    REQUIRE(context.bars.size() == 4);
    const std::vector<int> basses{9, 5, 0, 4}; // la, fa, do, mi
    for (std::size_t bar = 0; bar < basses.size(); ++bar)
    {
        CAPTURE(bar);
        CHECK(context.bars[bar].bar == static_cast<int>(bar) + 1);
        CHECK(context.bars[bar].classes.size() == 3);
        CHECK(context.bars[bar].bass == basses[bar]);
        CHECK(context.bars[bar].root.has_value());
    }
    REQUIRE(context.lines.size() == 1);
    CHECK(context.lines.front().name == "Chords");
    CHECK(context.lines.front().notes == 12);
    CHECK(context.own.empty());

    const auto value = context.toValue();
    const auto* bars = value.find("bars")->asArray();
    REQUIRE(bars != nullptr);
    const std::vector<std::string> names{"Am", "F", "C", "E"};
    for (std::size_t bar = 0; bar < names.size(); ++bar)
        CHECK((*bars)[bar].stringAt("chord").value() == names[bar]);
    CHECK(value.find("key")->stringAt("tonic").value() == "A");
    CHECK(value.find("key")->stringAt("mode").value() == "minor");
    CHECK(value.boolAt("inSong").value());
    CHECK(value.find("line") == nullptr);
}

TEST_CASE("the context gives the kick its hits and keeps drums and the line itself out of the chords")
{
    Song song;
    song.channel("Kick");
    song.channel("Drums");
    song.channel("Chords");
    song.channel("Lead");
    const auto beat = song.pattern("Beat", 16.0);
    song.row(beat, "Kick", {{0.0, 0.25, 36}, {0.75, 0.25, 36}, {2.5, 0.25, 36}, {4.0, 0.25, 36}});
    // A kit on one channel: its bass drum is a kick, its hats (fa sharp, in none of the chords) are not.
    song.row(
        beat, "Drums", {{8.0, 0.25, 35}, {0.5, 0.25, 42}, {1.5, 0.25, 42}, {4.5, 0.25, 42}, {9.5, 0.25, 42}});
    song.row(beat, "Chords", chordRows());
    // The line as it is: a re sharp nobody else plays, which must not become a chord tone.
    const auto line = song.row(beat, "Lead", {{0.0, 4.0, 63}, {4.0, 4.0, 75}});
    song.place(beat, 1);

    const auto context = notesContext(song.state(), line, std::nullopt);
    CHECK(context.kick == std::vector<double>{0.0, 0.75, 2.5, 4.0, 8.0});
    REQUIRE(context.bars.size() == 4);
    for (const auto& bar : context.bars)
    {
        CHECK(bar.classes.size() == 3);
        CHECK(std::find(bar.classes.begin(), bar.classes.end(), 3) == bar.classes.end());
        CHECK(std::find(bar.classes.begin(), bar.classes.end(), 6) == bar.classes.end());
    }
    CHECK(context.lines.size() == 3); // the kick, the kit and the chords, not the line being written
    REQUIRE(context.own.size() == 2);
    CHECK(context.own.front().pitch == 63);
    const auto value = context.toValue();
    REQUIRE(value.find("line") != nullptr);
    CHECK(value.find("line")->size() == 2);
    CHECK(value.find("kick")->size() == context.kick.size());

    // Named by its pattern, for a line that does not exist yet: the lead is then one of what plays.
    const auto fresh = notesContext(song.state(), std::nullopt, beat);
    CHECK(fresh.lines.size() == 4);
    CHECK(fresh.own.empty());
}

TEST_CASE("a pattern laid nowhere is read by its own rows, and no pattern by the song from its start")
{
    Song song;
    song.channel("Chords");
    song.channel("Pad");
    song.channel("Lead");
    const auto laid = song.pattern("Accords", 16.0);
    song.row(laid, "Chords", chordRows());
    song.place(laid, 1);
    const auto apart = song.pattern("Ailleurs", 8.0);
    song.row(apart, "Pad", {{0.0, 4.0, 62}, {0.0, 4.0, 65}, {0.0, 4.0, 69}}); // re mineur, heard nowhere
    const auto line = song.row(apart, "Lead", {{0.0, 2.0, 61}, {2.0, 2.0, 73}});

    const auto alone = notesContext(song.state(), line, std::nullopt);
    CHECK_FALSE(alone.laid);
    CHECK(alone.lengthBeats == doctest::Approx(8.0));
    REQUIRE(alone.bars.size() == 1);
    CHECK(alone.bars.front().bass == 2);
    CHECK(alone.bars.front().classes.size() == 3); // the line being written is not a chord tone here either

    const auto whole = notesContext(song.state(), std::nullopt, std::nullopt);
    CHECK(whole.laid);
    REQUIRE(whole.bars.size() == 4);
    CHECK(whole.bars.front().bass == 9);

    // An empty project: four bars of nothing, said as nothing.
    const Song empty;
    const auto nothing = notesContext(empty.state(), std::nullopt, std::nullopt);
    CHECK_FALSE(nothing.laid);
    CHECK(nothing.bars.empty());
    CHECK(nothing.kick.empty());
    CHECK_FALSE(nothing.key.has_value());
    CHECK(nothing.lengthBeats == doctest::Approx(16.0));
}

TEST_CASE("the read refuses an identifier the project does not hold")
{
    Line line;
    const auto& state = line.song.state();
    CHECK(notesContext(state, Value::object({})).ok());
    CHECK(notesContext(state, Value::object({{"clipId", Value{line.clip.toString()}}})).ok());
    CHECK(notesContext(state, Value::object({{"patternId", Value{line.pattern.toString()}}})).ok());

    const auto ghost = notesContext(state, Value::object({{"clipId", Value{ClipId::generate().toString()}}}));
    REQUIRE_FALSE(ghost.ok());
    CHECK(says(ghost.error().message, "n'existe pas encore"));
    const auto named = notesContext(state, Value::object({{"patternId", Value{"$new:melodie"}}}));
    REQUIRE_FALSE(named.ok());
    CHECK(says(named.error().message, "n'existe pas encore"));
}
