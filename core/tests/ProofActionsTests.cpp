// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "TestSupport.h"
#include "daw/domain/commands/DirectionCommands.h"
#include "daw/domain/commands/MixCommands.h"
#include "daw/domain/commands/NoteCommands.h"
#include "daw/domain/commands/NoteEditCommands.h"
#include "daw/domain/commands/PatternCommands.h"
#include "daw/domain/commands/SampleCommands.h"
#include "daw/domain/commands/TrackCommands.h"
#include "daw/domain/generation/Continuation.h"
#include "daw/ui/model/ProofActions.h"

#include <algorithm>

#include <doctest/doctest.h>

using namespace daw::domain;
using daw::testing::Harness;
namespace proof = daw::ui::proof;
using proof::Action;
using proof::Focus;

namespace
{

// A project with one block of a bass line: four notes in two bars.
struct Song
{
    Song()
    {
        REQUIRE(harness.bus.execute(std::make_unique<RenameTrack>(harness.trackId, "808")).ok());
        REQUIRE(harness.bus.execute(harness.createClip(clipId, 0.0, 8.0)).ok());
        for (const auto pitch : {45, 45, 48, 43})
            REQUIRE(harness.bus.execute(Harness::addNote(clipId, NoteId::generate(), pitch)).ok());
        REQUIRE(harness.bus.execute(std::make_unique<SetTrackRole>(harness.trackId, MixRole::bass)).ok());
    }

    [[nodiscard]] Focus block() const
    {
        Focus focus;
        focus.kind = Focus::Kind::block;
        focus.placement = harness.state.arrangement().front().id;
        return focus;
    }

    Harness harness;
    ClipId clipId{ClipId::generate()};
};

} // namespace

TEST_CASE("proof: nothing chosen offers the song's doors, and arranging only with sections")
{
    Song song;
    const auto actions = proof::candidates(song.harness.state, Focus{});
    CHECK(actions ==
          std::vector<Action>{
              Action::readSong, Action::startFromSong, Action::mixSong, Action::kit, Action::buses});
    CHECK(proof::headline(song.harness.state, Focus{}).title == "Le morceau");
}

TEST_CASE("proof: reading the song stays first whatever was kept, the inserts past the fifth door")
{
    Song song;
    const proof::Kept kept{{"kit", 9}, {"mix_song", 7}};
    auto doors = proof::shown(song.harness.state, Focus{}, kept);
    REQUIRE_FALSE(doors.empty());
    CHECK(doors.front() == Action::readSong);
    CHECK(proof::label(Action::readSong) == "Lire mon morceau");
    CHECK(proof::key(Action::readSong) == "read_song");
    CHECK_FALSE(proof::mixes(Action::readSong));

    // A reference with sections adds « Arranger »: six doors, the inserts not shown.
    auto wanted = song.harness.state.direction();
    direction::Reference read;
    read.reading.name = "reference.wav";
    read.reading.digest = std::string(64, 'f');
    read.reading.seconds = 16.0;
    read.reading.bpm = 120.0;
    direction::Section section;
    section.fromSeconds = 0.0;
    section.toSeconds = 16.0;
    section.activity = {1.0, 1.0, 1.0, 1.0};
    read.reading.sections.push_back(section);
    wanted.references = {read};
    REQUIRE(song.harness.bus.execute(std::make_unique<SetDirection>(wanted)).ok());
    doors = proof::shown(song.harness.state, Focus{}, {});
    CHECK(doors.size() == proof::shownAtMost);
    CHECK(doors.front() == Action::readSong);
    CHECK(std::find(doors.begin(), doors.end(), Action::arrange) != doors.end());
    CHECK(std::find(doors.begin(), doors.end(), Action::buses) == doors.end());
}

TEST_CASE("proof: a song with nothing in it has nothing to read")
{
    const Harness channel;
    const auto doors = proof::candidates(channel.state, Focus{});
    CHECK(std::find(doors.begin(), doors.end(), Action::readSong) == doors.end());
}

TEST_CASE("proof: a song with nothing in it offers nothing to mix, its channel or not")
{
    const Harness channel; // a new project: its « Synth » channel, no block
    REQUIRE_FALSE(channel.state.tracks().empty());
    CHECK(proof::candidates(channel.state, Focus{}) ==
          std::vector<Action>{Action::startFromSong, Action::kit});
    const ProjectState empty;
    CHECK(proof::candidates(empty, Focus{}) == std::vector<Action>{Action::startFromSong, Action::kit});
}

TEST_CASE("proof: a bass block offers the suite first, then four reworks, the chords below third")
{
    Song song;
    const auto actions = proof::shown(song.harness.state, song.block(), {});
    CHECK(actions ==
          std::vector<Action>{
              Action::suite, Action::variation, Action::chordsBelow, Action::darker, Action::humanize});

    const auto said = proof::headline(song.harness.state, song.block());
    CHECK(said.title == "Bloc « Pattern 1 »"); // unnamed: as the canvas names it
    CHECK(said.detail.find("2 mesures") == 0);
    CHECK(said.detail.find("basse") != std::string::npos);
}

TEST_CASE("proof: what was kept most comes first after the suite, once five were kept in all")
{
    Song song;
    proof::Kept kept{{"brighter", 3}, {"humanize", 1}};
    CHECK(proof::shown(song.harness.state, song.block(), kept)[1] == Action::variation);

    kept["humanize"] = 2;
    const auto actions = proof::shown(song.harness.state, song.block(), kept);
    CHECK(actions ==
          std::vector<Action>{
              Action::suite, Action::brighter, Action::humanize, Action::variation, Action::chordsBelow});
}

TEST_CASE("proof: a sample channel plays a rhythm, offers its suite first, and is never darker")
{
    Song song;
    auto sample = SampleRef{};
    sample.blob = BlobRef{std::string(64, 'a'), 10};
    sample.name = "Hat.wav";
    sample.format = "wav";
    sample.seconds = 0.2;
    REQUIRE(song.harness.bus.execute(std::make_unique<SetTrackSample>(song.harness.trackId, sample)).ok());
    CHECK(proof::shown(song.harness.state, song.block(), {}) ==
          std::vector<Action>{
              Action::suite, Action::variation, Action::busier, Action::calmer, Action::humanize});
    CHECK(proof::headline(song.harness.state, song.block()).detail.find("4 coups") != std::string::npos);
}

TEST_CASE("proof: an empty block, or several, offers nothing")
{
    Harness harness;
    const auto clipId = ClipId::generate();
    REQUIRE(harness.bus.execute(harness.createClip(clipId, 0.0, 4.0)).ok());
    Focus focus;
    focus.kind = Focus::Kind::block;
    focus.placement = harness.state.arrangement().front().id;
    CHECK(proof::candidates(harness.state, focus).empty());
    const auto said = proof::headline(harness.state, focus);
    CHECK(said.title == "Bloc « Pattern 1 »");
    CHECK(said.detail == "1 mesure · vide");

    Focus several;
    several.kind = Focus::Kind::several;
    several.count = 3;
    CHECK(proof::candidates(harness.state, several).empty());
    CHECK(proof::headline(harness.state, several).title == "3 blocs choisis");
}

TEST_CASE("proof: notes chosen are reworked on their range only")
{
    Song song;
    Focus focus;
    focus.kind = Focus::Kind::notes;
    focus.placement = song.harness.state.arrangement().front().id;
    focus.track = song.harness.trackId;
    focus.fromBeats = 4.0;
    focus.toBeats = 8.0;
    focus.count = 2;
    // The four notes start at beat 0: none in the second bar.
    CHECK(proof::candidates(song.harness.state, focus).empty());
    focus.fromBeats = 0.0;
    CHECK(!proof::candidates(song.harness.state, focus).empty());
    const auto target = proof::targetOf(song.harness.state, focus);
    REQUIRE(target.has_value());
    CHECK(target->toBeats == doctest::Approx(8.0));
    CHECK(proof::headline(song.harness.state, focus).title == "2 notes · 808");
}

TEST_CASE("proof: a strip mixes itself, the master mixes the song")
{
    Song song;
    const auto bus = TrackId::generate();
    REQUIRE(song.harness.bus.execute(std::make_unique<AddBus>(bus, "Batterie")).ok());
    Focus focus;
    focus.kind = Focus::Kind::strip;
    focus.track = bus;
    CHECK(proof::candidates(song.harness.state, focus) == std::vector<Action>{Action::mixStrip});
    focus.track = song.harness.state.master().id;
    CHECK(proof::candidates(song.harness.state, focus) == std::vector<Action>{Action::mixSong});
    CHECK(proof::mixes(Action::mixStrip));
    CHECK(!proof::mixes(Action::darker));
}

TEST_CASE("proof: the chords channel is the one whose role says so")
{
    Song song;
    CHECK(proof::chordsChannel(song.harness.state, song.harness.trackId) == TrackId{});
    const auto keys = TrackId::generate();
    REQUIRE(song.harness.bus.execute(std::make_unique<AddTrack>(keys, "Piste 2")).ok());
    REQUIRE(song.harness.bus.execute(std::make_unique<SetTrackRole>(keys, MixRole::chords)).ok());
    CHECK(proof::chordsChannel(song.harness.state, song.harness.trackId) == keys);
}

TEST_CASE("proof: a rework is counted under the transformation's own name")
{
    for (const auto action : {Action::darker, Action::otherRhythm})
    {
        const auto transform = proof::transformOf(action);
        REQUIRE(transform.has_value());
        CHECK(proof::key(action) == daw::domain::generation::nameOf(*transform));
    }
    // « Humaniser » is the trial of Ctrl+H, no rework of the generation; counted under its old name.
    CHECK_FALSE(proof::transformOf(Action::humanize).has_value());
    CHECK(proof::key(Action::humanize) == "humanize");
}

TEST_CASE("proof: a block aims at its own row, not at the chords laid below it")
{
    Song song;
    const auto patternId = song.harness.state.arrangement().front().patternId;
    const auto keys = TrackId::generate();
    const auto chords = ClipId::generate();
    REQUIRE(song.harness.bus.execute(std::make_unique<AddTrack>(keys, "Accords")).ok());
    REQUIRE(song.harness.bus.execute(std::make_unique<AddPatternTrack>(patternId, chords, keys)).ok());
    for (const auto pitch : {57, 60, 64, 55, 59, 62}) // more notes than the bass
        REQUIRE(song.harness.bus.execute(Harness::addNote(chords, NoteId::generate(), pitch)).ok());

    const auto target = proof::targetOf(song.harness.state, song.block());
    REQUIRE(target.has_value());
    CHECK(target->track == song.harness.trackId);
}

TEST_CASE("proof: a channel reworks the pattern on screen when it plays there")
{
    Song song;
    const auto own = song.harness.state.arrangement().front().patternId;
    const auto other = PatternId::generate();
    REQUIRE(song.harness.bus.execute(std::make_unique<CreatePattern>(other, "Couplet", 4.0)).ok());
    Focus focus;
    focus.kind = Focus::Kind::channel;
    focus.track = song.harness.trackId;
    focus.pattern = other; // on screen, but without a row of this channel
    auto target = proof::targetOf(song.harness.state, focus);
    REQUIRE(target.has_value());
    CHECK(target->pattern == own);

    const auto row = ClipId::generate();
    REQUIRE(
        song.harness.bus.execute(std::make_unique<AddPatternTrack>(other, row, song.harness.trackId)).ok());
    REQUIRE(song.harness.bus.execute(Harness::addNote(row, NoteId::generate(), 40)).ok());
    target = proof::targetOf(song.harness.state, focus);
    REQUIRE(target.has_value());
    CHECK(target->pattern == other);
}

TEST_CASE("proof: what is chosen and then removed speaks of the song")
{
    Song song;
    const auto chosen = song.block();
    REQUIRE(song.harness.bus.execute(std::make_unique<RemovePlacement>(chosen.placement)).ok());
    CHECK(proof::headline(song.harness.state, chosen).title == "Le morceau");
    CHECK(proof::candidates(song.harness.state, chosen) == proof::candidates(song.harness.state, Focus{}));

    Focus channel;
    channel.kind = Focus::Kind::channel;
    channel.track = TrackId::generate(); // never there
    CHECK(proof::headline(song.harness.state, channel).title == "Le morceau");
}

TEST_CASE("proof: notes whose row is undone leave their block chosen")
{
    Song song;
    const auto patternId = song.harness.state.arrangement().front().patternId;
    const auto keys = TrackId::generate();
    const auto chords = ClipId::generate();
    REQUIRE(song.harness.bus.execute(std::make_unique<AddTrack>(keys, "Accords")).ok());
    REQUIRE(song.harness.bus.execute(std::make_unique<AddPatternTrack>(patternId, chords, keys)).ok());
    REQUIRE(song.harness.bus.execute(Harness::addNote(chords, NoteId::generate(), 57)).ok());

    auto notes = song.block();
    notes.kind = Focus::Kind::notes;
    notes.track = keys;
    notes.fromBeats = 0.0;
    notes.toBeats = 4.0;
    notes.count = 1;
    for (auto undone = 0; undone < 3; ++undone)
        REQUIRE(song.harness.bus.undo().ok());

    const auto& state = song.harness.state;
    CHECK(proof::headline(state, notes).title == proof::headline(state, song.block()).title);
    CHECK(proof::candidates(state, notes) == proof::candidates(state, song.block()));
    const auto target = proof::targetOf(state, notes);
    REQUIRE(target.has_value());
    CHECK(target->track == song.harness.trackId);
}

TEST_CASE("proof: a sampler channel with a clear pitch offers its tuning first, never without one")
{
    Song song;
    Focus focus;
    focus.kind = Focus::Kind::channel;
    focus.track = song.harness.trackId;
    focus.pitched = true;
    // Without a sample, nothing to tune.
    CHECK(proof::shown(song.harness.state, focus, {}).front() != Action::tune);

    auto sample = SampleRef{};
    sample.blob = BlobRef{std::string(64, 'a'), 10};
    sample.name = "808 D.wav";
    sample.format = "wav";
    sample.seconds = 1.5;
    REQUIRE(song.harness.bus.execute(std::make_unique<SetTrackSample>(song.harness.trackId, sample)).ok());
    proof::Kept kept{{"variation", 5}};
    const auto actions = proof::shown(song.harness.state, focus, kept);
    REQUIRE_FALSE(actions.empty());
    CHECK(actions.front() == Action::tune);
    CHECK(proof::label(Action::tune) == "Accorder en do");
    CHECK(proof::key(Action::tune) == "tune");

    focus.pitched = false;
    const auto unpitched = proof::shown(song.harness.state, focus, {});
    CHECK(std::find(unpitched.begin(), unpitched.end(), Action::tune) == unpitched.end());
}

TEST_CASE("proof: a sampler channel offers another sound after its tuning, kept there whatever was kept")
{
    Song song;
    Focus focus;
    focus.kind = Focus::Kind::channel;
    focus.track = song.harness.trackId;
    // Without a sample, nothing to replace.
    const auto bare = proof::candidates(song.harness.state, focus);
    CHECK(std::find(bare.begin(), bare.end(), Action::replace) == bare.end());

    auto sample = SampleRef{};
    sample.blob = BlobRef{std::string(64, 'b'), 10};
    sample.name = "Clap 03.wav";
    sample.format = "wav";
    sample.seconds = 0.4;
    REQUIRE(song.harness.bus.execute(std::make_unique<SetTrackSample>(song.harness.trackId, sample)).ok());
    // Many reworks kept: the order they learnt never pushes it out.
    proof::Kept kept{{"variation", 9}, {"busier", 9}, {"calmer", 9}, {"humanize", 9}, {"suite", 9}};
    const auto actions = proof::shown(song.harness.state, focus, kept);
    REQUIRE_FALSE(actions.empty());
    CHECK(actions.front() == Action::replace);
    CHECK(proof::label(Action::replace) == "Remplacer ce son");
    CHECK(proof::key(Action::replace) == "replace");

    focus.pitched = true;
    const auto pitched = proof::shown(song.harness.state, focus, kept);
    REQUIRE(pitched.size() >= 2);
    CHECK(pitched[0] == Action::tune);
    CHECK(pitched[1] == Action::replace);
}

TEST_CASE("proof: a block, its suite and the song say the same key, the chords that play with it heard")
{
    // The demonstration said « Do majeur » on the Lead block and « Mi mineur » on its
    // suite. Its Am | F | C | G in a pattern of their own, its lead in another, laid together.
    ProjectState state;
    Track chords{};
    chords.id = TrackId::generate();
    chords.name = "Accords";
    Track lead{};
    lead.id = TrackId::generate();
    lead.name = "Lead";
    REQUIRE(state.addTrack(chords).ok());
    REQUIRE(state.addTrack(lead).ok());
    const auto note = [](int pitch, double start, double length)
    {
        Note out{};
        out.id = NoteId::generate();
        out.pitch = pitch;
        out.velocity = 90;
        out.startBeats = start;
        out.lengthBeats = length;
        return out;
    };
    std::vector<Note> triads;
    const int voicings[4][3] = {{57, 60, 64}, {57, 60, 65}, {55, 60, 64}, {55, 59, 62}};
    for (int bar = 0; bar < 4; ++bar)
        for (const auto pitch : voicings[bar])
            triads.push_back(note(pitch, bar * 4.0, 4.0));
    REQUIRE(state.addSingleTrackPattern(chords.id, ClipId::generate(), 0.0, 16.0, triads).ok());
    std::vector<Note> phrase;
    for (const auto& [pitch, start] : std::vector<std::pair<int, double>>{
             {76, 0.0}, {74, 0.75}, {72, 1.5}, {69, 2.5}, {72, 4.0}, {74, 4.75}, {76, 5.5}})
        phrase.push_back(note(pitch, start, 0.75));
    const auto leadClip = ClipId::generate();
    REQUIRE(state.addSingleTrackPattern(lead.id, leadClip, 0.0, 8.0, phrase).ok());

    const auto patternId = ProjectState::patternIdForClip(leadClip);
    const auto range = generation::suiteRange(phrase, 4.0, 64.0);
    REQUIRE(range.has_value());
    const auto request = generation::suiteRequest(state, patternId, lead.id, *range);
    REQUIRE(request.ok());
    const auto suiteKey = generation::describe(request.value().constraints.key.value);

    Focus block;
    block.kind = Focus::Kind::block;
    block.placement = ProjectState::placementIdForClip(leadClip);
    const auto onBlock = proof::headline(state, block).detail;
    const auto onSong = proof::headline(state, Focus{}).detail;
    INFO("the suite: " << suiteKey << ", the block: " << onBlock << ", the song: " << onSong);
    CHECK(onBlock.find(suiteKey) != std::string::npos);
    CHECK(onSong.find(suiteKey) != std::string::npos);
}

TEST_CASE("proof: an audio clip offers its notes after its stems")
{
    Song song;
    auto sample = SampleRef{};
    sample.blob = BlobRef{std::string(64, 'c'), 10};
    sample.name = "voix.wav";
    sample.format = "wav";
    sample.seconds = 4.0;
    const auto clip = AudioClipId::generate();
    REQUIRE(
        song.harness.bus.execute(std::make_unique<PlaceAudio>(clip, song.harness.trackId, sample, 0.0)).ok());
    Focus focus;
    focus.kind = Focus::Kind::audioClip;
    focus.audio = clip;
    const auto actions = proof::shown(song.harness.state, focus, {});
    REQUIRE(actions.size() == 4);
    CHECK(actions[0] == Action::separateStems);
    CHECK(actions[1] == Action::transcribe);
    CHECK(proof::label(Action::transcribe) == "En faire des notes");
    CHECK(proof::key(Action::transcribe) == "notes");
}

TEST_CASE("proof: a block whose notes have lyrics offers to sing them, first")
{
    Song song;
    const auto without = proof::candidates(song.harness.state, song.block());
    CHECK(std::find(without.begin(), without.end(), Action::sing) == without.end());

    const auto first = song.harness.state.findClip(song.clipId)->notes.front().id;
    REQUIRE(song.harness.bus
                .execute(std::make_unique<SetNoteLyrics>(song.clipId,
                                                         std::vector<SetNoteLyrics::Lyric>{{first, "night"}}))
                .ok());
    const auto actions = proof::shown(song.harness.state, song.block(), {});
    REQUIRE_FALSE(actions.empty());
    CHECK(actions.front() == Action::sing);
    CHECK(actions.size() == proof::shownAtMost);
    CHECK(proof::label(Action::sing) == "Chanter");
    CHECK(proof::key(Action::sing) == "sing");
    CHECK_FALSE(proof::mixes(Action::sing));
}

TEST_CASE("proof cards: a project with no music starts with the beat and the first beat, then its doors")
{
    const Harness channel;
    using Kind = proof::Prompt::Kind;
    const auto cards = proof::prompts(channel.state, Focus{}, {});
    REQUIRE(cards.size() == 4);
    CHECK(cards[0].kind == Kind::beat);
    CHECK(cards[1].kind == Kind::firstBeat);
    CHECK(cards[2] == proof::Prompt{Kind::door, Action::startFromSong, "Partir d'un morceau", {}});
    CHECK(cards[3].door == Action::kit);
}

TEST_CASE("proof cards: the song asks for a bass only when it has none")
{
    Song song; // its 808 plays the bass
    const auto withBass = proof::prompts(song.harness.state, Focus{}, {});
    CHECK(std::none_of(withBass.begin(),
                       withBass.end(),
                       [](const proof::Prompt& card) { return card.kind == proof::Prompt::Kind::ask; }));
    REQUIRE(
        song.harness.bus.execute(std::make_unique<SetTrackRole>(song.harness.trackId, MixRole::melody)).ok());
    const auto asking = proof::prompts(song.harness.state, Focus{}, {});
    REQUIRE(asking.size() == proof::promptsAtMost);
    CHECK(asking.front().kind == proof::Prompt::Kind::ask);
    CHECK(asking.front().title == "Ajoute une basse");
}

TEST_CASE("proof cards: a melody's block asks the AI for a melody on its own channel, a drum for nothing")
{
    Song song;
    REQUIRE(
        song.harness.bus.execute(std::make_unique<SetTrackRole>(song.harness.trackId, MixRole::melody)).ok());
    const auto cards = proof::prompts(song.harness.state, song.block(), {});
    REQUIRE(cards.size() == proof::promptsAtMost);
    // The sentence card first: a short panel hides the last cards.
    CHECK(cards.front().title == "Écris une mélodie ici");
    CHECK(cards.front().sentence == "Écris une mélodie sur le canal « 808 ».");
    CHECK(cards[1].door == Action::suite);
    REQUIRE(
        song.harness.bus.execute(std::make_unique<SetTrackRole>(song.harness.trackId, MixRole::kick)).ok());
    const auto drum = proof::prompts(song.harness.state, song.block(), {});
    CHECK(std::none_of(drum.begin(),
                       drum.end(),
                       [](const proof::Prompt& card) { return card.kind == proof::Prompt::Kind::ask; }));
}
