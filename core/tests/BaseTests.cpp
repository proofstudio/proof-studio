// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "TestSupport.h"
#include "daw/domain/base/Base.h"
#include "daw/domain/generation/Harmony.h"
#include "daw/domain/mix/Decision.h"
#include "daw/domain/serialization/Json.h"

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include <doctest/doctest.h>

using namespace daw::domain;

// The front door's base: the preparer,
// pure, from a song read into numbers to one group of existing commands.

namespace
{

// Identifiers from a counter: the same request gives the same identifiers.
// Above the fixed ones (the origin tempo point is 1, the master 2).
struct Counter
{
    std::uint64_t next{1000};
    Ulid operator()()
    {
        std::array<std::uint8_t, 16> bytes{};
        for (std::size_t index = 0; index < 8; ++index)
            bytes[15 - index] = static_cast<std::uint8_t>(next >> (8 * index));
        ++next;
        return Ulid{bytes};
    }
};

SampleRef sampleNamed(const std::string& name, char digit)
{
    SampleRef sample;
    sample.blob = BlobRef{std::string(BlobRef::digestLength, digit), 1000};
    sample.name = name;
    sample.format = "wav";
    sample.seconds = 0.5;
    return sample;
}

// 140 BPM, A minor, a bar is 12/7 s: an intro of drums alone (4 bars), a verse
// (8 bars), a chorus everything plays in (8 bars), the verse again.
base::Request songRequest(std::uint64_t seed = 0)
{
    base::Request request;
    auto& reading = request.reading;
    reading.name = "Chanson.wav";
    reading.digest = std::string(64, 'f');
    reading.bpm = 140.2;
    reading.key = generation::Key{9, generation::Mode::minor};
    const auto bar = 4.0 * 60.0 / 140.2;
    const auto section =
        [&](double fromBar, double toBar, char label, std::array<double, 4> activity, double db)
    {
        direction::Section made;
        made.fromSeconds = fromBar * bar;
        made.toSeconds = toBar * bar;
        made.label = label;
        made.activity = activity;
        made.loudnessDb = db;
        reading.sections.push_back(made);
    };
    section(0, 4, 'A', {0.0, 1.0, 0.0, 0.0}, -14.0);
    section(4, 12, 'B', {1.0, 1.0, 1.0, 0.2}, -10.0);
    section(12, 20, 'C', {1.0, 1.0, 1.0, 1.0}, -8.0);
    section(20, 28, 'B', {1.0, 1.0, 1.0, 0.2}, -10.0);
    reading.seconds = 28 * bar;

    request.projectBpm = 120.0;
    request.kit = {{kit::Role::bass808, sampleNamed("808 Mi.wav", '1'), 4}, // E: a fifth above A
                   {kit::Role::kick, sampleNamed("Kick.wav", '2'), -1},
                   {kit::Role::clap, sampleNamed("Clap.wav", '3'), -1},
                   {kit::Role::closedHat, sampleNamed("Charley.wav", '4'), -1},
                   {kit::Role::openHat, sampleNamed("Ouvert.wav", '5'), -1},
                   {kit::Role::percussion, sampleNamed("Perc.wav", '6'), -1}};
    request.seed = seed;
    return request;
}

std::vector<generation::GhostNote> chordsOf(const base::Request& request)
{
    const auto asked = base::chordsRequest(request);
    return generation::generate(
        asked.context, asked.constraints, generation::StyleModel::fallback(), asked.variant);
}

std::string written(const base::Base& made)
{
    std::string out;
    for (const auto& command : made.commands)
        out += std::string{command->type()} + json::write(command->payload()) + "\n";
    return out + json::write(made.provenance);
}

base::Base prepared(const base::Request& request)
{
    Counter counter;
    return base::prepare(request, chordsOf(request), "markov", std::ref(counter));
}

// The base, written by a bus on an empty project.
struct Applied
{
    daw::testing::Harness harness;
    base::Base made;

    explicit Applied(const base::Request& request)
        : made{prepared(request)}
    {
        REQUIRE(harness.bus.execute(std::make_unique<RemoveTrack>(harness.trackId)).ok());
        GroupOptions group{};
        group.label = "la base";
        const auto done = harness.bus.executeGroup(std::move(made.commands), group);
        INFO((done.ok() ? std::string{} : done.error().message));
        REQUIRE(done.ok());
    }

    [[nodiscard]] const Track& named(const std::string& name) const
    {
        for (const auto& track : harness.state.tracks())
            if (track.name == name)
                return track;
        FAIL("no channel " << name);
        return harness.state.tracks().front();
    }

    [[nodiscard]] std::vector<Note> notesOf(const std::string& channel) const
    {
        const auto& track = named(channel);
        std::vector<Note> out;
        for (const auto& pattern : harness.state.patterns())
            for (const auto& clip : pattern.clips)
                if (clip.trackId == track.id)
                    out.insert(out.end(), clip.notes.begin(), clip.notes.end());
        return out;
    }
};

} // namespace

TEST_CASE("The base: the same request gives the same group, byte for byte")
{
    const auto first = written(prepared(songRequest(3)));
    const auto second = written(prepared(songRequest(3)));
    CHECK(first == second);
    CHECK(first.find("\"seed\":3") != std::string::npos);
}

TEST_CASE("The base: another seed gives another group, from the same numbers")
{
    const auto one = prepared(songRequest(0));
    const auto two = prepared(songRequest(1));
    CHECK(written(one) != written(two));
    CHECK(one.plan.bpm == two.plan.bpm);
    CHECK(one.plan.key == two.plan.key);
    CHECK(one.plan.drums != two.plan.drums); // 140 BPM: trap 1, then trap 2
}

TEST_CASE("The base: the tempo rounded, the key, the drums of the tempo")
{
    const auto made = prepared(songRequest());
    CHECK(made.plan.bpm == 140.0);
    CHECK(made.plan.key == generation::Key{9, generation::Mode::minor});
    const auto family = made.plan.drums->family;
    CHECK((family == base::Family::trap || family == base::Family::drill));
    CHECK(made.said.find("140 BPM · La mineur") == 0);
}

// The base said « La mineur » when nothing had read a key, and the card said « non lue ».
TEST_CASE("The base says where its key comes from when the song did not give it surely")
{
    auto request = songRequest();
    CHECK(prepared(request).said.find("La mineur ·") != std::string::npos); // read sure: nothing added

    request.reading.key.reset();
    request.reading.keyCandidates = {generation::Key{2, generation::Mode::minor},
                                     generation::Key{5, generation::Mode::major}};
    const auto candidate = prepared(request);
    CHECK(candidate.plan.keyFrom == base::Plan::KeyFrom::candidate);
    CHECK(candidate.said.find("Ré mineur (la plus proche, pas sûre)") != std::string::npos);

    request.reading.keyCandidates.clear();
    request.reading.keyNearest = {generation::Key{2, generation::Mode::minor}}; // never a key for Proof
    const auto fallback = prepared(request);
    CHECK(fallback.plan.keyFrom == base::Plan::KeyFrom::fallback);
    CHECK(fallback.plan.key == generation::Key{9, generation::Mode::minor});
    CHECK(fallback.said.find("La mineur (par défaut : aucune tonalité lue)") != std::string::npos);
}

TEST_CASE("The base writes no main melody and no voice: drums, an 808, chords")
{
    const Applied applied{songRequest()};
    const auto& state = applied.harness.state;
    std::set<std::string> names;
    for (const auto& track : state.tracks())
    {
        names.insert(track.name);
        const auto guess = mix::guessRole(state, track.id, nullptr);
        CHECK(guess.role != MixRole::melody);
        CHECK(guess.role != MixRole::vocal);
    }
    // Trap 1 has no open hat and no percussion; the kit has no snare: its clap.
    CHECK(names == std::set<std::string>{"Kick", "Clap", "Charley", "808", "Accords"});
    for (const auto& note : applied.notesOf("Accords"))
    {
        CHECK(note.pitch >=
              generation::registerRange(generation::Role::chords, generation::Register::mid).first);
        CHECK(note.pitch <=
              generation::registerRange(generation::Role::chords, generation::Register::mid).second);
        CHECK(generation::inScale(note.pitch, generation::Key{9, generation::Mode::minor}));
    }
    CHECK(!applied.notesOf("Accords").empty());
}

TEST_CASE("The base: the 808 plays the tonic, with every kick")
{
    const Applied applied{songRequest()};
    const auto bass = applied.notesOf("808");
    REQUIRE(!bass.empty());
    for (const auto& note : bass)
        // Its sample is an E (4) at the channel's 60: A is 5 semitones above.
        CHECK(((note.pitch - 60 + 4) % 12 + 12) % 12 == 9);
    CHECK(bass.size() == applied.notesOf("Kick").size());

    CHECK(base::bassNote(9, 4, true) == 65);
    CHECK(base::bassNote(9, 9, true) == 60);
    CHECK(base::bassNote(9, 2, true) == 55); // D: down a fifth... up 7 is past +5, so down 5
    CHECK(base::bassNote(9, -1, true) == 60);
    CHECK(base::bassNote(9, -1, false) == 33); // A1, on 4OSC
}

TEST_CASE("The base's patterns last four bars and follow their notes, as every pattern")
{
    const Applied applied{songRequest()};
    REQUIRE(applied.harness.state.patterns().size() == 3);
    for (const auto& pattern : applied.harness.state.patterns())
    {
        CHECK(pattern.lengthBeats == base::patternBeats);
        CHECK(!pattern.lengthFixed); // it follows its notes
    }
}

TEST_CASE("Starting from a kit: a channel a sound, the starting drums on them, two blocks, one group")
{
    const auto kit = songRequest().kit;
    const auto made = [&kit]
    {
        Counter counter;
        return base::drumsOnKit(kit, 140.0, 0, {"Pattern 1", "Couplet"}, std::ref(counter));
    };
    CHECK(written(made()) == written(made()));

    daw::testing::Harness harness;
    REQUIRE(harness.bus.execute(std::make_unique<RemoveTrack>(harness.trackId)).ok());
    auto group = made();
    CHECK(group.plan.drums == base::drumsFor(140.0).front());
    const auto said = group.said;
    GroupOptions options{};
    options.label = "partir d'un kit";
    const auto done = harness.bus.executeGroup(std::move(group.commands), options);
    INFO((done.ok() ? std::string{} : done.error().message));
    REQUIRE(done.ok());
    const auto& state = harness.state;
    CHECK(state.tracks().size() == kit.size());
    REQUIRE(state.patterns().size() == 1);
    const auto& pattern = state.patterns().front();
    CHECK(pattern.name == "Pattern 2"); // the smallest number the project leaves free
    CHECK(!pattern.lengthFixed);
    // Trap 1 at 140 BPM: a kick, a snare (the kit's clap), a hat; the 808 has no note.
    std::set<std::string> rows;
    for (const auto& clip : pattern.clips)
    {
        CHECK(!clip.notes.empty());
        for (const auto& track : state.tracks())
            if (track.id == clip.trackId)
                rows.insert(track.name);
    }
    CHECK(rows == std::set<std::string>{"Kick", "Clap", "Charley"});
    CHECK(state.arrangement().size() == 2);
    CHECK(said ==
          "140 BPM · " + std::string{base::drumsFor(140.0).front()->name} + " · 6 canaux · 8 mesures");
}

TEST_CASE("The base: its blocks fall on the song's sections")
{
    const Applied applied{songRequest()};
    const auto& state = applied.harness.state;
    std::set<double> starts;
    for (const auto& placement : state.arrangement())
        starts.insert(placement.startBeats);
    // Sections at bars 0, 4, 12, 20: blocks of four bars from each.
    CHECK(starts == std::set<double>{0.0, 16.0, 32.0, 48.0, 64.0, 80.0, 96.0});

    // The intro: drums alone.
    for (const auto& placement : state.arrangement())
        if (placement.startBeats < 16.0)
            CHECK(state.findPattern(placement.patternId)->name == "Pattern 1");
    CHECK(applied.made.bars == 28);
    CHECK(applied.made.sections.size() == 4);
}

TEST_CASE("The base names its patterns by the smallest numbers the project leaves free")
{
    auto request = songRequest();
    request.patternNames = {"Pattern 2", "Couplet"};
    const Applied applied{request};
    std::vector<std::string> names;
    for (const auto& pattern : applied.harness.state.patterns())
        names.push_back(pattern.name);
    CHECK(names == std::vector<std::string>{"Pattern 1", "Pattern 3", "Pattern 4"});
}

TEST_CASE("The base without the structure: eight bars, two blocks of each pattern")
{
    auto request = songRequest();
    request.uses.structure = false;
    const Applied applied{request};
    CHECK(applied.harness.state.arrangement().size() == 6);
    CHECK(applied.made.bars == 8);
}

TEST_CASE("The base without the song's tempo or key: the project's, and the direction says so")
{
    auto request = songRequest();
    request.uses.tempo = false;
    request.uses.key = false;
    const Applied applied{request};
    const auto& state = applied.harness.state;
    CHECK(state.tempoAt(0.0) == doctest::Approx(120.0));
    const auto& direction = state.direction();
    REQUIRE(direction.references.size() == 1);
    CHECK(direction.references.front().reading.digest == std::string(64, 'f'));
    CHECK(direction.corrections.bpm == 120.0);
    REQUIRE(direction.corrections.key.has_value());
    CHECK(*direction.corrections.key ==
          generation::Key{9, generation::Mode::minor}); // nothing before: A minor
}

TEST_CASE("The base takes the reading's tempo, and keeps the song as its reading alone")
{
    const Applied applied{songRequest()};
    const auto& state = applied.harness.state;
    CHECK(state.tempoAt(0.0) == doctest::Approx(140.0));
    REQUIRE(state.direction().references.size() == 1);
    CHECK(state.direction().references.front().reading == songRequest().reading);
    CHECK(!state.direction().corrections.bpm.has_value());
    CHECK(!state.direction().corrections.key.has_value());
}

TEST_CASE("The base on a direction corrected before: the song's tempo and key replace the corrections")
{
    auto request = songRequest();
    request.direction.corrections.bpm = 95.0;
    request.direction.corrections.key = generation::Key{2, generation::Mode::minor};
    const Applied applied{request};
    const auto& state = applied.harness.state;
    CHECK(state.tempoAt(0.0) == doctest::Approx(140.0));
    CHECK(!state.direction().corrections.bpm.has_value());
    CHECK(!state.direction().corrections.key.has_value());
    const auto combined = direction::combine(state.direction());
    REQUIRE(combined.key.has_value());
    CHECK(*combined.key == generation::Key{9, generation::Mode::minor}); // the 808 and the chords
}

// « Fais-moi une batterie » was a single C repeated, or rows with no sound.
TEST_CASE("Drums asked for: the generator writes three rows that differ, each on its sound, one group")
{
    std::vector<base::DrumLine> lines;
    for (const auto role : {kit::Role::kick, kit::Role::snare, kit::Role::closedHat})
    {
        const auto asked = base::drumRequest(role, 7);
        lines.push_back(
            {role,
             generation::generate(
                 asked.context, asked.constraints, generation::StyleModel::fallback(), asked.variant)});
    }
    const auto onsets = [](const base::DrumLine& line)
    {
        std::set<double> out;
        for (const auto& note : line.notes)
            out.insert(note.startBeats);
        return out;
    };
    for (const auto& line : lines)
    {
        CHECK(!line.notes.empty());
        for (const auto& note : line.notes)
            CHECK(note.pitch == 60);
    }
    CHECK(onsets(lines[0]) != onsets(lines[1]));
    CHECK(onsets(lines[1]) != onsets(lines[2]));
    CHECK(onsets(lines[0]) != onsets(lines[2]));
    CHECK(onsets(lines[2]).size() > onsets(lines[0]).size()); // the hat busier than the kick

    // In a started project: its channel stays. The kit's clap plays the snare.
    const auto kit = songRequest().kit;
    const auto made = [&kit, &lines]
    {
        Counter counter;
        return base::drumsWritten(kit, lines, {"Pattern 1"}, std::ref(counter));
    };
    CHECK(written(made()) == written(made()));
    daw::testing::Harness harness;
    const auto before = harness.state.tracks().size();
    auto group = made();
    CHECK(group.channels == 3);
    CHECK(group.said == "kick, clap et charley · 8 mesures"); // what was written, the clap named a clap
    GroupOptions options{};
    options.label = "fais-moi une batterie";
    const auto done = harness.bus.executeGroup(std::move(group.commands), options);
    INFO((done.ok() ? std::string{} : done.error().message));
    REQUIRE(done.ok());
    const auto& state = harness.state;
    CHECK(state.tracks().size() == before + 3);
    REQUIRE(state.patterns().size() == 1);
    std::set<std::string> rows;
    for (const auto& clip : state.patterns().front().clips)
        for (const auto& track : state.tracks())
            if (track.id == clip.trackId)
            {
                rows.insert(track.name);
                CHECK(track.sample.has_value());
                CHECK(!clip.notes.empty());
            }
    CHECK(rows == std::set<std::string>{"Kick", "Clap", "Charley"});
    CHECK(state.arrangement().size() == 2);
    CHECK(harness.bus.undoDepth() == 1);

    // A row without its sound is left out; nothing at all without a sound.
    Counter counter;
    REQUIRE(kit.at(1).role == kit::Role::kick);
    const std::vector<base::Sound> kickOnly{kit.at(1)};
    CHECK(base::drumsWritten(kickOnly, lines, {}, std::ref(counter)).channels == 1);
    CHECK(base::drumsWritten({}, lines, {}, std::ref(counter)).commands.empty());
}

// A library of kicks alone wrote a kick alone, and said three rows.
TEST_CASE("Drums asked for: a row the person has no sound for is played by Proof's, and said so")
{
    const auto proofs = songRequest().kit; // stands for the sounds shipped with Proof
    REQUIRE(proofs.at(1).role == kit::Role::kick);
    auto mine = proofs.at(1);
    mine.sample.name = "Mon kick.wav";
    int asked = 0;
    const auto shipped = [&]
    {
        ++asked;
        return proofs;
    };

    const auto chosen = base::drumSounds({mine}, shipped);
    CHECK(asked == 1);
    CHECK(chosen.from == "tes sons et ceux de Proof");
    std::vector<base::DrumLine> lines;
    for (const auto role : {kit::Role::kick, kit::Role::snare, kit::Role::closedHat})
    {
        const auto request = base::drumRequest(role, 7);
        lines.push_back(
            {role,
             generation::generate(
                 request.context, request.constraints, generation::StyleModel::fallback(), request.variant)});
    }
    Counter counter;
    const auto made = base::drumsWritten(chosen.sounds, lines, {}, std::ref(counter));
    CHECK(made.channels == 3);
    std::vector<std::string> samples;
    for (const auto& command : made.commands)
        if (command->type() == "track.set_sample")
        {
            const auto payload = command->payload();
            const auto* sample = payload.find("sample");
            REQUIRE(sample != nullptr);
            samples.push_back(sample->stringAt("name").value());
        }
    REQUIRE(samples.size() == 3);
    CHECK(samples[0] == "Mon kick.wav"); // the kick stays the person's
    CHECK(samples[1] != "Mon kick.wav");
    CHECK(samples[2] != "Mon kick.wav");

    // A full kit of their own: Proof's never asked for; none at all: Proof's alone.
    asked = 0;
    CHECK(base::drumSounds(proofs, shipped).from == "tes sons");
    CHECK(asked == 0);
    CHECK(base::drumSounds({}, shipped).from == "les sons de Proof");
}

TEST_CASE("The base: a kit without sounds still has an 808 on 4OSC and chords, and no drums")
{
    auto request = songRequest();
    request.kit.clear();
    const Applied applied{request};
    CHECK(applied.harness.state.tracks().size() >= 2);
    CHECK(!applied.named("808").sample.has_value());
    for (const auto& note : applied.notesOf("808"))
        CHECK(note.pitch == 33);
    // The 808's and the chords': « Pattern 1 », « Pattern 2 », none for drums.
    CHECK(applied.harness.state.patterns().size() == 2);
}

TEST_CASE("The starting drums: every row on bars of sixteen steps, as many bars as the kick")
{
    std::set<base::Family> families;
    for (const auto& pattern : base::startingDrums())
    {
        families.insert(pattern.family);
        CHECK(!pattern.source.empty());
        CHECK(pattern.fromBpm < pattern.toBpm);
        const auto bars = base::barsOf(pattern.kick);
        CHECK(bars >= 1);
        for (const auto row : {pattern.kick, pattern.snare, pattern.hat, pattern.openHat, pattern.percussion})
        {
            if (row.empty())
                continue;
            CHECK(base::barsOf(row) == bars);
            std::size_t length = 0;
            for (const auto step : row)
            {
                if (step == '|')
                {
                    CHECK(length == 16);
                    length = 0;
                    continue;
                }
                CHECK(std::string{"xo-rt."}.find(step) != std::string::npos);
                ++length;
            }
            CHECK(length == 16);
        }
        CHECK(!base::hitsOf(pattern.kick, pattern.swing, 4).empty());
        CHECK(!base::hitsOf(pattern.snare, pattern.swing, 4).empty());
    }
    CHECK(families.size() == 6);
}

TEST_CASE("The starting drums: a row read, repeated, swung")
{
    const auto straight = base::hitsOf("x...o.......-..r", 0.0, 2);
    REQUIRE(straight.size() == 10);
    CHECK(straight[0] == base::Hit{0.0, 110, 0.25});
    CHECK(straight[1] == base::Hit{1.0, 90, 0.25});
    CHECK(straight[2] == base::Hit{3.0, 55, 0.25});
    CHECK(straight[3] == base::Hit{3.75, 85, 0.125});
    CHECK(straight[4] == base::Hit{3.875, 75, 0.125});
    CHECK(straight[5].beat == 4.0); // the second bar

    const auto swung = base::hitsOf(".x..............", 0.2, 1);
    REQUIRE(swung.size() == 1);
    CHECK(swung[0].beat == doctest::Approx(0.25 + 0.05));
}

TEST_CASE("The starting drums of a tempo: the families whose range holds it, else the nearest")
{
    for (const auto* pattern : base::drumsFor(140.0))
        CHECK((pattern->family == base::Family::trap || pattern->family == base::Family::drill));
    CHECK(base::drumsFor(140.0).size() == 4);
    for (const auto* pattern : base::drumsFor(40.0))
        CHECK(pattern->family == base::Family::lofi);
    for (const auto* pattern : base::drumsFor(200.0))
        CHECK(pattern->family == base::Family::trap);
}

TEST_CASE("The sections said in words: intro, verse, chorus")
{
    const auto request = songRequest();
    CHECK(direction::sectionNames(request.reading.sections) ==
          std::vector<std::string>{"intro", "couplet", "refrain", "couplet"});
    CHECK(direction::structureOf(request.reading.sections) == "intro, couplet, refrain");
}

namespace
{

// A source that serves suites only, as one written before the range.
class SuitesOnly final : public generation::NoteSource
{
public:
    void suite(const generation::SuiteRequest& /*request*/, Done done) override
    {
        done(std::vector<generation::GhostNote>{});
    }
    [[nodiscard]] std::string_view name() const noexcept override { return "suites"; }
};

} // namespace

TEST_CASE("The base's chords asked of a source of notes: the Markov chain fills the range as generate does")
{
    const auto request = songRequest(7);
    const auto asked = base::chordsRequest(request);
    CHECK(asked.constraints.role.value == generation::Role::chords);
    CHECK(asked.constraints.key.value == generation::Key{9, generation::Mode::minor});
    CHECK(asked.variant == 7);
    CHECK(json::write(asked.toValue()).find("\"variant\":7") != std::string::npos);

    generation::MarkovSource markov{
        std::make_shared<const generation::StyleModel>(generation::StyleModel::fallback())};
    std::optional<Result<std::vector<generation::GhostNote>>> answered;
    markov.range(asked,
                 [&answered](Result<std::vector<generation::GhostNote>> notes)
                 { answered = std::move(notes); });
    REQUIRE(answered.has_value());
    REQUIRE(answered->ok());
    CHECK(answered->value() == chordsOf(request));
    CHECK(!answered->value().empty());

    SuitesOnly suites;
    answered.reset();
    suites.range(asked,
                 [&answered](Result<std::vector<generation::GhostNote>> notes)
                 { answered = std::move(notes); });
    REQUIRE(answered.has_value());
    CHECK(!answered->ok());
}
