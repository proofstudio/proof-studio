// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "TestSupport.h"
#include "daw/domain/base/Beat.h"
#include "daw/domain/serialization/Json.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <fstream>
#include <iterator>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include <doctest/doctest.h>

using namespace daw::domain;

// « Fais-moi un beat »: from a plan, pure, to groups of
// existing commands, a step a group.

namespace
{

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

Value planValue(const std::string& family = "trap",
                double bpm = 140.0,
                const std::string& form = "standard",
                const std::string& tonic = "A",
                const std::string& mode = "minor")
{
    return Value::object(
        {{"family", Value{family}},
         {"bpm", Value{bpm}},
         {"tonic", Value{tonic}},
         {"mode", Value{mode}},
         {"form", Value{form}},
         {"words", Value::array({Value{std::string{"dark"}}})},
         {"lyrics", Value::array({Value{std::string{"cold night"}}, Value{std::string{"no light"}}})},
         {"sentence", Value{std::string{"un beat trap sombre à 140"}}}});
}

beat::Request requestOf(const Value& plan, std::uint64_t seed = 0)
{
    beat::Request request;
    auto read = beat::Plan::fromValue(plan);
    REQUIRE(read.ok());
    request.plan = read.value();
    request.kit = {{kit::Role::bass808, sampleNamed("808.wav", '1'), 9},
                   {kit::Role::kick, sampleNamed("Kick.wav", '2'), -1},
                   {kit::Role::snare, sampleNamed("Snare.wav", '3'), -1},
                   {kit::Role::closedHat, sampleNamed("Hat.wav", '4'), -1}};
    request.seed = seed;
    return request;
}

std::vector<generation::GhostNote> notesFor(const generation::RangeRequest& asked)
{
    return generation::generate(
        asked.context, asked.constraints, generation::StyleModel::fallback(), asked.variant);
}

beat::Song composed(const beat::Request& request)
{
    Counter counter;
    return beat::compose(request,
                         notesFor(beat::chordsRequest(request)),
                         notesFor(beat::melodyRequest(request)),
                         std::ref(counter));
}

std::string written(const beat::Song& song)
{
    std::string out;
    for (const auto& step : song.steps)
    {
        out += step.label + "\n";
        for (const auto& command : step.commands)
            out += std::string{command->type()} + json::write(command->payload()) + "\n";
    }
    return out + json::write(song.provenance);
}

struct Applied
{
    daw::testing::Harness harness;
    beat::Song song;
    std::size_t groups{0};

    explicit Applied(const beat::Request& request)
        : song{composed(request)}
    {
        REQUIRE(harness.bus.execute(std::make_unique<RemoveTrack>(harness.trackId)).ok());
        for (auto& step : song.steps)
        {
            GroupOptions group{};
            group.label = step.label;
            const auto done = harness.bus.executeGroup(std::move(step.commands), group);
            INFO((done.ok() ? std::string{} : done.error().message));
            REQUIRE(done.ok());
            ++groups;
        }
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

bool inKey(int pitch, const generation::Key& key)
{
    static const std::set<int> minor{0, 2, 3, 5, 7, 8, 10};
    static const std::set<int> major{0, 2, 4, 5, 7, 9, 11};
    const auto degree = ((pitch - key.tonic) % 12 + 12) % 12;
    return (key.mode == generation::Mode::minor ? minor : major).contains(degree);
}

} // namespace

TEST_CASE("Beat: the same plan gives the same groups, byte for byte, and the seed changes the notes")
{
    CHECK(written(composed(requestOf(planValue(), 3))) == written(composed(requestOf(planValue(), 3))));
    CHECK(written(composed(requestOf(planValue(), 3))) != written(composed(requestOf(planValue(), 4))));
}

TEST_CASE("Beat: a plan out of its lists is refused, never built")
{
    CHECK(!beat::Plan::fromValue(planValue("dubstep")).ok());
    CHECK(!beat::Plan::fromValue(planValue("trap", 300.0)).ok());
    CHECK(!beat::Plan::fromValue(planValue("trap", 140.0, "longue")).ok());
    CHECK(beat::Plan::fromValue(planValue()).ok());
}

TEST_CASE("Beat: four steps, each its group, the tempo and key as the direction's corrections")
{
    Applied applied{requestOf(planValue("drill", 142.0))};
    CHECK(applied.groups == 4);
    CHECK(applied.song.steps.front().label == "Fais-moi un beat : le tempo");
    const auto& direction = applied.harness.state.direction();
    CHECK(direction.references.empty());
    REQUIRE(direction.corrections.bpm.has_value());
    CHECK(*direction.corrections.bpm == 142.0);
    CHECK(direction.corrections.key == generation::Key{9, generation::Mode::minor});
}

TEST_CASE("Beat: every section of the form is laid, and the song lasts the form")
{
    for (const auto* form : {"standard", "courte"})
    {
        Applied applied{requestOf(planValue("trap", 140.0, form))};
        int bars = 0;
        for (const auto& section :
             beat::formOf(std::string{form} == "courte" ? beat::Length::shortForm : beat::Length::standard))
            bars += section.bars;
        CHECK(applied.song.bars == bars);
        double end = 0.0;
        for (const auto& placement : applied.harness.state.arrangement())
            end = std::max(end, placement.startBeats + placement.lengthBeats.value_or(beat::patternBeats));
        CHECK(end == bars * 4.0);
        for (const auto& pattern : applied.harness.state.patterns())
        {
            INFO(pattern.name);
            bool anyNote = false;
            for (const auto& clip : pattern.clips)
                anyNote = anyNote || !clip.notes.empty();
            CHECK(anyNote);
        }
    }
}

TEST_CASE("Beat: the 808, the chords and the melody stay in the plan's key")
{
    for (const auto* mode : {"minor", "major"})
    {
        const auto request = requestOf(planValue("pop", 110.0, "standard", "Eb", mode));
        Applied applied{request};
        for (const auto* channel : {"Accords", "Mélodie"})
        {
            const auto notes = applied.notesOf(channel);
            CHECK(!notes.empty());
            for (const auto& note : notes)
                CHECK(inKey(note.pitch, request.plan.key));
        }
        for (const auto& note : applied.notesOf("808"))
            CHECK(((note.pitch - base::bassNote(3, 9, true)) % 12) == 0);
    }
}

TEST_CASE("Beat: the melody plays in the choruses, the drums never in the intro, the 808 out before a chorus")
{
    Applied applied{requestOf(planValue())};
    const auto& state = applied.harness.state;
    const auto patternNamed = [&](const std::string& name)
    {
        for (const auto& pattern : state.patterns())
            if (pattern.name == name)
                return pattern.id;
        FAIL("no pattern " << name);
        return PatternId{};
    };
    const auto melody = patternNamed("Mélodie");
    const auto bass = patternNamed("808");
    const auto& form = beat::formOf(beat::Length::standard);
    const auto introBeats = form.front().bars * 4.0;
    bool cut = false;
    for (const auto& placement : state.arrangement())
    {
        if (placement.patternId == melody)
            CHECK(placement.startBeats >= introBeats);
        if (placement.startBeats < introBeats)
            CHECK((placement.patternId != bass && placement.patternId != melody));
        if (placement.patternId == bass && placement.lengthBeats.has_value())
            cut = cut || *placement.lengthBeats == beat::patternBeats - 4.0;
    }
    CHECK(cut);
    CHECK(state.lanes().size() == 4);
}

TEST_CASE("Beat: as many undos as steps bring the empty project back")
{
    Applied applied{requestOf(planValue("boom bap", 90.0))};
    for (std::size_t index = 0; index < applied.groups; ++index)
        REQUIRE(applied.harness.bus.undo().ok());
    const auto& state = applied.harness.state;
    CHECK(state.tracks().empty());
    CHECK(state.patterns().empty());
    CHECK(state.arrangement().empty());
    CHECK(state.lanes().empty());
    CHECK(state.direction().empty());
}

TEST_CASE("Beat: the lyrics laid on the melody, a syllable a note, the rest held")
{
    Applied applied{requestOf(planValue())};
    auto plan = requestOf(planValue()).plan;
    plan.lyrics = {"Count-ing pa-pers", "cold"};
    const auto notes = applied.notesOf("Mélodie");
    REQUIRE(notes.size() > 5);
    auto laid = beat::lyricsOn(plan, applied.song.melodyClip, notes);
    REQUIRE(laid != nullptr);
    REQUIRE(applied.harness.bus.execute(std::move(laid)).ok());
    auto sung = applied.notesOf("Mélodie");
    std::stable_sort(sung.begin(),
                     sung.end(),
                     [](const Note& a, const Note& b) {
                         return a.startBeats != b.startBeats ? a.startBeats < b.startBeats
                                                             : a.pitch < b.pitch;
                     });
    CHECK(sung[0].lyric == "Count-");
    CHECK(sung[1].lyric == "ing");
    CHECK(sung[4].lyric == "cold");
    CHECK(sung[5].lyric == "-");
    CHECK(applied.song.firstChorusBeats == 20.0 * 4.0);

    plan.lyrics.clear();
    CHECK(beat::lyricsOn(plan, applied.song.melodyClip, notes) == nullptr);
}

TEST_CASE("Beat: the plan, its sentence and the kit kept in the provenance")
{
    const auto song = composed(requestOf(planValue()));
    const auto text = json::write(song.provenance);
    CHECK(text.find("\"porte\":\"beat\"") != std::string::npos);
    CHECK(text.find("cold night") != std::string::npos);
    CHECK(text.find("Kick.wav") != std::string::npos);
}

// --- the sentence read by rules, without a key ---

TEST_CASE("Beat: the rules read the frozen bench as before, every sentence but the six that ask for lyrics")
{
    std::ifstream file{DAW_BEAT_BENCH, std::ios::binary};
    REQUIRE(file.good());
    const auto bench =
        json::read(std::string{std::istreambuf_iterator<char>{file}, std::istreambuf_iterator<char>{}});
    REQUIRE(bench.ok());
    std::set<std::string> missed;
    std::size_t read{0};
    for (const auto& sentence : *bench.value().find("phrases")->asArray())
    {
        ++read;
        const auto id = sentence.stringAt("id").value();
        const auto& wanted = *sentence.find("attendu");
        const auto plan = beat::readSentence(sentence.stringAt("phrase").value());
        const auto got = plan.toValue();
        CHECK(beat::Plan::fromValue(got).ok()); // a full plan, every field in its list
        const auto same = [&](const char* asked, const char* field) {
            return wanted.find(asked) == nullptr ||
                   wanted.stringAt(asked).value() == got.stringAt(field).value();
        };
        auto right = same("famille", "family") && same("tonique", "tonic") && same("mode", "mode") &&
                     same("forme", "form") &&
                     (wanted.find("bpm") == nullptr || wanted.doubleAt("bpm").value() == plan.bpm);
        if (const auto* words = wanted.find("mots"); words != nullptr)
            for (const auto& word : *words->asArray())
                right = right && std::find(plan.words.begin(), plan.words.end(), word.asString().value()) !=
                                     plan.words.end();
        if (wanted.find("paroles") != nullptr)
            right = right && !plan.lyrics.empty();
        if (wanted.find("bpm_borne") != nullptr)
            right = right && plan.bpm == beat::mostBpm;
        if (!right)
            missed.insert(id);
    }
    CHECK(read == 40);
    CHECK(missed == std::set<std::string>{"n03", "n08", "n15", "n19", "n24", "r03"});
}

TEST_CASE("Beat: what a sentence asks for, in words")
{
    CHECK(beat::asksForBeat("Fais-moi un beat"));
    CHECK(beat::asksForBeat("  proof, fais moi un morceau triste"));
    CHECK(beat::asksForBeat("Fais-moi une prod drill"));
    CHECK(beat::asksForBeat("fais-moi un son entier"));
    CHECK(beat::asksForBeat("Proof : fais-moi  un beat")); // as the copilot reads it (test_beat.py)
    CHECK(!beat::asksForBeat("fais-moi un son de kick"));
    CHECK(!beat::asksForBeat("un beat trap"));
    CHECK(!beat::asksForBeat("montre-moi comment faire un beat"));
    CHECK(!beat::asksForBeat(""));
}

TEST_CASE("Beat: drums alone, asked for in words")
{
    CHECK(beat::asksForDrums("Fais-moi une batterie"));
    CHECK(beat::asksForDrums("proof, fais moi un rythme"));
    CHECK(beat::asksForDrums("Fais-moi une rythmique."));
    CHECK(beat::asksForDrums("fais-moi des drums s'il te plaît"));
    CHECK(beat::asksForDrums("fais-moi une batterie stp"));
    // More than drums: the copilot reads it, nothing dropped in silence.
    CHECK(!beat::asksForDrums("Fais-moi une batterie et une 808"));
    CHECK(!beat::asksForDrums("fais-moi une batterie avec une 808"));
    CHECK(!beat::asksForDrums("fais-moi un rythme puis une basse"));
    CHECK(!beat::asksForDrums("fais-moi un rythme trap à 140"));
    CHECK(!beat::asksForDrums("la batterie manque de pêche"));
    CHECK(!beat::asksForDrums("supprime la batterie"));
    CHECK(!beat::asksForDrums("crée un bus Batterie"));
    CHECK(!beat::asksForDrums("Fais-moi un beat"));
    CHECK(!beat::asksForDrums("montre-moi comment faire une batterie"));
    CHECK(!beat::asksForDrums(""));
}

TEST_CASE("Beat: a number is a tempo only when it is one")
{
    // Nothing said: trap's own 140.
    for (const auto* sentence : {"une trap avec une grosse 808",
                                 "trap, des vibes 2024",
                                 "une trap de 10 minutes",
                                 "une trap de 2 min 30",
                                 "une intro trap de 120 secondes",
                                 "une trap de 64 mesures",
                                 "une trap des années 90",
                                 "une trap avec 2 couplets"})
    {
        INFO(sentence);
        CHECK(beat::readSentence(sentence).bpm == 140.0);
    }
    CHECK(beat::readSentence("une trap 808 à 150").bpm == 150.0);
    CHECK(beat::readSentence("trap 150bpm").bpm == 150.0);
    CHECK(beat::readSentence("trap 150 mineur").bpm == 150.0);
    CHECK(beat::readSentence("trap mineur 150").bpm == 150.0);
    CHECK(beat::readSentence("trap 300").bpm == beat::mostBpm);
    CHECK(beat::readSentence("trap 40").bpm == beat::leastBpm);
}

TEST_CASE("Beat: a note is a key only beside a mode or after en, accents typed any way")
{
    using generation::Key;
    using generation::Mode;
    CHECK(beat::readSentence("un son pour la salle de sport").key == Key{9, Mode::minor});
    CHECK(beat::readSentence("trap en si bémol").key == Key{10, Mode::minor});
    CHECK(beat::readSentence("RÉ DIÈSE MINEUR").key == Key{3, Mode::minor});
    CHECK(beat::readSentence("re\xcc\x81 majeur").key == Key{2, Mode::major}); // the accent apart
    CHECK(beat::readSentence("en fa# majeur").key == Key{6, Mode::major});
    CHECK(beat::readSentence("do bémol majeur").key == Key{11, Mode::major});
    CHECK(beat::readSentence("joyeux en sol mineur").key == Key{7, Mode::minor}); // said wins over the mood
}

TEST_CASE("Beat: the card says what was read and what Proof chose")
{
    CHECK(beat::readSentence("drill sombre 142").reading ==
          "Lu : drill, 142 BPM, sombre. Choisi par Proof : la mineur.");
    CHECK(beat::readSentence("afro en fa").reading == "Lu : afro, fa. Choisi par Proof : 104 BPM, mineur.");
    CHECK(beat::readSentence("boom bap 90 ré mineur court").reading ==
          "Lu : boom bap, 90 BPM, ré mineur, court.");
    CHECK(beat::readSentence("trap à 300").reading ==
          "Lu : trap, 300 BPM, ramenés à 180 BPM. Choisi par Proof : la mineur.");
    CHECK(beat::readSentence("un truc qui bouge").reading ==
          "Rien reconnu dans ta phrase. Choisi par Proof : trap, 140 BPM, la mineur. Essaie un genre (trap, "
          "drill, boom bap, afro, pop, lo-fi), un tempo, sombre ou joyeux.");
    CHECK(beat::readSentence("Fais-moi un beat").reading.empty()); // says nothing more: « Ton beat : … »
    CHECK(beat::readSentence("Fais-moi un beat drill").sentence == "Fais-moi un beat drill");
}
