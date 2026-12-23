// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "TestSupport.h"
#include "daw/domain/commands/AddNote.h"
#include "daw/domain/commands/LaneCommands.h"
#include "daw/domain/commands/PatternCommands.h"
#include "daw/domain/commands/SampleCommands.h"
#include "daw/domain/commands/TrackCommands.h"
#include "daw/domain/copilot/SongReading.h"
#include "daw/domain/serialization/Json.h"

#include <algorithm>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include <doctest/doctest.h>

using namespace daw::domain;
using namespace daw::domain::copilot;

namespace
{

// A song written by its commands, channels named as a person names them (the roles come from the names).
struct Song
{
    daw::testing::Harness harness;
    std::map<std::string, TrackId> channels;

    TrackId channel(const std::string& name)
    {
        const auto track = TrackId::generate();
        REQUIRE(harness.bus.execute(std::make_unique<AddTrack>(track, name)).ok());
        channels[name] = track;
        return track;
    }

    // One row per channel: its pitches, one per beat from the start, each a beat long.
    PatternId
    pattern(const std::string& name, double lengthBeats, const std::map<std::string, std::vector<int>>& rows)
    {
        const auto id = PatternId::generate();
        REQUIRE(harness.bus.execute(std::make_unique<CreatePattern>(id, name, lengthBeats)).ok());
        for (const auto& [channelName, pitches] : rows)
        {
            const auto clip = ClipId::generate();
            REQUIRE(harness.bus.execute(std::make_unique<AddPatternTrack>(id, clip, channels.at(channelName)))
                        .ok());
            for (std::size_t index = 0; index < pitches.size(); ++index)
            {
                Note note{};
                note.id = NoteId::generate();
                note.pitch = pitches[index];
                note.startBeats = static_cast<double>(index);
                note.lengthBeats = 1.0;
                REQUIRE(harness.bus.execute(std::make_unique<AddNote>(clip, note)).ok());
            }
        }
        return id;
    }

    // Drum hits, a quarter of a beat each: (pitch, beat) per channel, several at one beat allowed.
    PatternId hits(const std::string& name,
                   double lengthBeats,
                   const std::map<std::string, std::vector<std::pair<int, double>>>& rows)
    {
        const auto id = PatternId::generate();
        REQUIRE(harness.bus.execute(std::make_unique<CreatePattern>(id, name, lengthBeats)).ok());
        for (const auto& [channelName, notes] : rows)
        {
            const auto clip = ClipId::generate();
            REQUIRE(harness.bus.execute(std::make_unique<AddPatternTrack>(id, clip, channels.at(channelName)))
                        .ok());
            for (const auto& [pitch, beat] : notes)
            {
                Note note{};
                note.id = NoteId::generate();
                note.pitch = pitch;
                note.startBeats = beat;
                note.lengthBeats = 0.25;
                REQUIRE(harness.bus.execute(std::make_unique<AddNote>(clip, note)).ok());
            }
        }
        return id;
    }

    // Bars counted from 1.
    void place(PatternId pattern, int bar)
    {
        REQUIRE(harness.bus
                    .execute(std::make_unique<PlacePattern>(
                        PlacementId::generate(), pattern, static_cast<double>(bar - 1) * 4.0))
                    .ok());
    }

    // The part of a pattern that a cut leaves.
    void placePart(PatternId pattern, int bar, double offsetBeats, double lengthBeats)
    {
        REQUIRE(harness.bus
                    .execute(std::make_unique<PlacePattern>(PlacementId::generate(),
                                                            pattern,
                                                            static_cast<double>(bar - 1) * 4.0,
                                                            LaneId{},
                                                            offsetBeats,
                                                            lengthBeats))
                    .ok());
    }

    [[nodiscard]] SongReading read(const SongSound* sound = nullptr) const
    {
        return readSong(harness.state, {}, sound);
    }
};

std::vector<int> repeated(const std::vector<int>& bar, int times)
{
    std::vector<int> out;
    for (int index = 0; index < times; ++index)
        out.insert(out.end(), bar.begin(), bar.end());
    return out;
}

// La mineur, four bars of four beats: a, f, c, g.
const std::vector<int> kickRow = repeated({36, 36, 36, 36}, 4);
const std::vector<int> bassRow{33, 33, 33, 33, 29, 29, 29, 29, 36, 36, 36, 36, 31, 31, 31, 31};
const std::vector<int> chordRow{57, 60, 64, 57, 53, 57, 60, 53, 48, 52, 55, 48, 55, 59, 62, 55};
const std::vector<int> leadRow{69, 72, 76, 74, 72, 69, 67, 69, 64, 67, 72, 71, 67, 71, 74, 72};

std::vector<std::string> idsOf(const std::vector<Remark>& remarks)
{
    std::vector<std::string> ids;
    for (const auto& remark : remarks)
        ids.push_back(remark.id);
    return ids;
}

bool has(const std::vector<std::string>& ids, const std::string& wanted)
{
    return std::find(ids.begin(), ids.end(), wanted) != ids.end();
}

void band(Song& song, bool withBass = true)
{
    song.channel("Kick");
    if (withBass)
        song.channel("Bass");
    song.channel("Chords");
    song.channel("Lead");
}

std::map<std::string, std::vector<int>> rowsOf(bool withBass = true)
{
    std::map<std::string, std::vector<int>> rows{{"Kick", kickRow}, {"Chords", chordRow}, {"Lead", leadRow}};
    if (withBass)
        rows["Bass"] = bassRow;
    return rows;
}

} // namespace

TEST_CASE("SongReading: a chorus written as the verse again is one section, said with its patterns")
{
    Song song;
    band(song);
    const auto verse = song.pattern("Couplet", 16.0, rowsOf());
    const auto chorus = song.pattern("Refrain", 16.0, rowsOf());
    for (const int bar : {1, 5})
        song.place(verse, bar);
    for (const int bar : {9, 13})
        song.place(chorus, bar);

    const auto reading = song.read();
    CHECK(reading.bars == 16);
    REQUIRE(reading.key.has_value());
    CHECK(generation::describe(*reading.key) == "La mineur");
    CHECK(reading.summary().find("16 mesures, la mineur, A, le son pas encore mesuré") == 0);
    REQUIRE(reading.sections.size() == 2);
    CHECK(reading.sections[0].label == reading.sections[1].label);
    CHECK(reading.missing.empty());
    const auto remarks = remarksOf(reading);
    REQUIRE(has(idsOf(remarks), "meme-contenu"));
    const auto& sentence = remarks.front().sentence;
    CHECK(sentence.find("« Refrain » rejoue « Couplet »") != std::string::npos);
    CHECK(sentence.find("16 mesures") != std::string::npos);
}

TEST_CASE("SongReading: a chosen remark is the rule's own sentence, anything else says nothing")
{
    const std::vector<Remark> found{{"sans-basse", "Ton morceau n'a pas de basse."},
                                    {"crete", "Le master sature."}};
    CHECK(chosenSentence(found, "crete") == "Le master sature.");
    CHECK(chosenSentence(found, "aucun").empty());
    CHECK(chosenSentence(found, "pont").empty());
    CHECK(chosenSentence(found, "Le master sature.").empty());
    CHECK(chosenSentence(found, "").empty());
    CHECK(chosenSentence({}, "crete").empty());
}

TEST_CASE("SongReading: a silenced line is not in the song that is read")
{
    Song song;
    band(song);
    const auto verse = song.pattern("Couplet", 16.0, rowsOf());
    song.place(verse, 1);
    const auto lane = LaneId::generate();
    REQUIRE(song.harness.bus.execute(std::make_unique<CreateLane>(lane, "Autre", 1)).ok());
    REQUIRE(
        song.harness.bus.execute(std::make_unique<PlacePattern>(PlacementId::generate(), verse, 16.0, lane))
            .ok());
    CHECK(song.read().bars == 8);

    REQUIRE(song.harness.bus.execute(std::make_unique<SetLaneMuted>(lane, true)).ok());
    CHECK(song.read().bars == 4);
}

TEST_CASE("SongReading: an audio clip is heard where it plays, its content is not read")
{
    Song song;
    band(song);
    song.place(song.pattern("Couplet", 16.0, rowsOf()), 1);
    const auto loop = song.channel("Boucle");
    SampleRef sample{};
    sample.blob.digest = std::string(BlobRef::digestLength, 'a');
    sample.blob.byteCount = 96000;
    sample.name = "boucle.wav";
    sample.format = "wav";
    sample.seconds = 16.0;
    REQUIRE(
        song.harness.bus.execute(std::make_unique<PlaceAudio>(AudioClipId::generate(), loop, sample, 16.0))
            .ok());

    // The clip alone after the verse: the reading says it is an audio clip there, so that nobody calls that
    // part frozen or empty from notes it does not have.
    const auto reading = song.read();
    REQUIRE(reading.sections.size() == 2);
    CHECK(reading.sections[0].audio.empty());
    REQUIRE(reading.sections[1].audio.size() == 1);
    CHECK(reading.sections[1].audio.front() == loop);
    CHECK(reading.sections[1].notesPerBar.empty());
    const auto channel = std::find_if(reading.channels.begin(),
                                      reading.channels.end(),
                                      [](const ChannelReading& one) { return one.name == "Boucle"; });
    REQUIRE(channel != reading.channels.end());
    CHECK(channel->audio);
    CHECK_FALSE(reading.channels.front().audio);
    const auto text = json::write(reading.toValue());
    CHECK(text.find("\"audio\":[\"Boucle\"]") != std::string::npos);
    CHECK(text.find("\"audio\":true") != std::string::npos);
}

TEST_CASE("SongReading: a clip inside a section marks it, a clip on a silenced line plays nowhere")
{
    Song song;
    band(song);
    const auto verse = song.pattern("Couplet", 16.0, rowsOf());
    for (const int bar : {1, 5, 9, 13})
        song.place(verse, bar);
    const auto voice = song.channel("Voix");
    const auto lead = song.channels.at("Lead");
    SampleRef sample{};
    sample.blob.digest = std::string(BlobRef::digestLength, 'a');
    sample.blob.byteCount = 96000;
    sample.name = "prise.wav";
    sample.format = "wav";
    sample.seconds = 8.0; // four bars at 120
    const auto lay = [&song, &sample](TrackId track, double beats, LaneId lane = {})
    {
        REQUIRE(
            song.harness.bus
                .execute(std::make_unique<PlaceAudio>(AudioClipId::generate(), track, sample, beats, lane))
                .ok());
    };
    lay(voice, 0.0);
    // The lead's own take over its notes, from bar 9: the section that began at bar 5 does not change.
    lay(lead, 32.0);
    // Another take of the voice, on a silenced line, bars 9 to 12: not in the song that is read.
    const auto line = LaneId::generate();
    REQUIRE(song.harness.bus.execute(std::make_unique<CreateLane>(line, "Autre", 1)).ok());
    lay(voice, 32.0, line);
    REQUIRE(song.harness.bus.execute(std::make_unique<SetLaneMuted>(line, true)).ok());

    const auto reading = song.read();
    REQUIRE(reading.sections.size() == 2);
    CHECK(reading.sections[0].audio == std::vector<TrackId>{voice});
    CHECK(reading.sections[1].fromBar == 5);
    CHECK(reading.sections[1].toBar == 16);
    CHECK(reading.sections[1].audio == std::vector<TrackId>{lead});
}

TEST_CASE("SongReading: a chorus that differs makes two letters and no remark")
{
    Song song;
    band(song);
    const auto verse = song.pattern("Couplet", 16.0, rowsOf());
    auto other = rowsOf();
    other["Lead"] = {76, 74, 72, 74, 72, 72, 69, 69, 67, 69, 72, 72, 71, 71, 67, 69};
    const auto chorus = song.pattern("Refrain", 16.0, other);
    for (const int bar : {1, 5})
        song.place(verse, bar);
    for (const int bar : {9, 13})
        song.place(chorus, bar);

    const auto reading = song.read();
    REQUIRE(reading.sections.size() == 2);
    CHECK(reading.sections[0].label == 'A');
    CHECK(reading.sections[1].label == 'B');
    CHECK(remarksOf(reading).empty());
}

TEST_CASE("SongReading: one long pattern laid once is not a loop")
{
    Song song;
    band(song);
    std::map<std::string, std::vector<int>> rows;
    for (const auto& [name, row] : rowsOf())
        rows[name] = repeated(row, 8);
    song.place(song.pattern("Tout", 128.0, rows), 1);

    const auto reading = song.read();
    CHECK(reading.bars == 32);
    REQUIRE(reading.sections.size() == 1);
    CHECK(reading.sections[0].laid == 1);
    CHECK(remarksOf(reading).empty());
}

TEST_CASE("SongReading: one long pattern cut in two is not a loop, its half laid twice is")
{
    Song song;
    band(song);
    std::map<std::string, std::vector<int>> rows;
    for (const auto& [name, row] : rowsOf())
        rows[name] = repeated(row, 4);
    const auto pattern = song.pattern("Tout", 64.0, rows);
    song.placePart(pattern, 1, 0.0, 32.0);
    song.placePart(pattern, 9, 32.0, 32.0);
    const auto cut = song.read();
    REQUIRE(cut.sections.size() == 1);
    CHECK(cut.sections[0].laid == 1);
    CHECK(remarksOf(cut).empty());

    song.placePart(pattern, 17, 0.0, 32.0);
    CHECK(has(idsOf(remarksOf(song.read())), "meme-contenu"));
}

TEST_CASE("SongReading: a loop under an audio clip is not said frozen")
{
    Song song;
    band(song);
    const auto loop = song.pattern("Boucle", 16.0, rowsOf());
    for (const int bar : {1, 5, 9, 13})
        song.place(loop, bar);
    REQUIRE(has(idsOf(remarksOf(song.read())), "meme-contenu"));

    SampleRef sample{};
    sample.blob.digest = std::string(BlobRef::digestLength, 'a');
    sample.blob.byteCount = 96000;
    sample.name = "voix.wav";
    sample.format = "wav";
    sample.seconds = 32.0; // sixteen bars at 120
    REQUIRE(
        song.harness.bus
            .execute(std::make_unique<PlaceAudio>(AudioClipId::generate(), song.channel("Voix"), sample, 0.0))
            .ok());
    CHECK_FALSE(has(idsOf(remarksOf(song.read())), "meme-contenu"));
}

TEST_CASE("SongReading: a song without a bass says it, with what it has")
{
    Song song;
    band(song, false);
    const auto loop = song.pattern("Boucle", 16.0, rowsOf(false));
    const auto other =
        song.pattern("Suite",
                     16.0,
                     []
                     {
                         auto rows = rowsOf(false);
                         rows["Lead"] = {76, 74, 72, 74, 72, 72, 69, 69, 67, 69, 72, 72, 71, 71, 67, 69};
                         return rows;
                     }());
    song.place(loop, 1);
    song.place(other, 5);

    const auto reading = song.read();
    CHECK(reading.missing == std::vector<std::string>{"basse"});
    const auto remarks = remarksOf(reading);
    REQUIRE(idsOf(remarks) == std::vector<std::string>{"sans-basse"});
    CHECK(
        remarks.front().sentence.find("une batterie, des accords et une mélodie sur 8 mesures, rien sous les "
                                      "accords.") != std::string::npos);
    auto bare = reading;
    bare.missing = {"basse", "accords"};
    CHECK(remarksOf(bare).front().sentence ==
          "Ton morceau n'a pas de basse : une batterie et une mélodie sur 8 mesures.");
}

namespace
{

// By its id: the harness's project already has a channel named « Piste 1 ».
const ChannelReading& channelNamed(const Song& song, const SongReading& reading, const std::string& name)
{
    const auto id = song.channels.at(name);
    const auto found = std::find_if(reading.channels.begin(),
                                    reading.channels.end(),
                                    [id](const ChannelReading& channel) { return channel.id == id; });
    REQUIRE(found != reading.channels.end());
    return *found;
}

bool isDrumRole(MixRole role)
{
    return role == MixRole::kick || role == MixRole::snare || role == MixRole::hats ||
           role == MixRole::percussion;
}

std::vector<std::pair<int, double>> onBeats(int pitch, const std::vector<double>& beats)
{
    std::vector<std::pair<int, double>> out;
    for (const auto beat : beats)
        out.emplace_back(pitch, beat);
    return out;
}

} // namespace

TEST_CASE("SongReading: a drum on channels named Piste 1 is a drum, and roles from notes are not sure")
{
    Song song;
    for (const auto* name : {"Piste 1", "Piste 2", "Piste 3", "Piste 4", "Piste 5", "Piste 6"})
        song.channel(name);
    auto hats = onBeats(42, {0.0, 0.5, 1.0, 1.5, 2.0, 2.5, 3.0, 3.5});
    const auto open = onBeats(46, {0.5, 1.5, 2.5, 3.5});
    hats.insert(hats.end(), open.begin(), open.end());
    const auto drums = song.hits("Batterie",
                                 4.0,
                                 {{"Piste 1", onBeats(36, {0.0, 1.0, 2.0, 3.0})},
                                  {"Piste 2", onBeats(38, {1.0, 3.0})},
                                  {"Piste 3", hats}});
    const auto music =
        song.pattern("Musique", 16.0, {{"Piste 4", bassRow}, {"Piste 5", chordRow}, {"Piste 6", leadRow}});
    for (const int bar : {1, 2, 3, 4, 5, 6, 7, 8})
        song.place(drums, bar);
    song.place(music, 1);
    song.place(music, 5);

    const auto reading = song.read();
    CHECK(channelNamed(song, reading, "Piste 1").role == MixRole::kick);
    CHECK(channelNamed(song, reading, "Piste 2").role == MixRole::snare);
    CHECK(channelNamed(song, reading, "Piste 3").role == MixRole::hats);
    // A bass that goes under the drum keys (33, 29, 31) stays a bass; one held on 36 or 38 would not (said).
    CHECK(channelNamed(song, reading, "Piste 4").role == MixRole::bass);
    CHECK(channelNamed(song, reading, "Piste 1").because.find("General MIDI") != std::string::npos);
    for (const auto& channel : reading.channels)
    {
        CAPTURE(channel.name);
        CHECK_FALSE(channel.roleKnown);
    }
    CHECK(reading.missing.empty());
    CHECK(remarksOf(reading).empty());
}

TEST_CASE("SongReading: a whole kit on one unnamed channel is a drum, an 808 named so stays a bass")
{
    Song song;
    song.channel("Piste 1");
    song.channel("808");
    auto kit = onBeats(36, {0.0, 2.0});
    for (const auto& hit : onBeats(42, {0.0, 1.0, 2.0, 3.0}))
        kit.push_back(hit);
    kit.emplace_back(38, 1.0);
    // Humanized: the hats 20 ms after the kick at 120 BPM (Humanize's most), never on the same tick.
    song.channel("Piste 2");
    auto loose = onBeats(36, {0.0, 2.0});
    for (const auto& hit : onBeats(42, {0.04, 1.0, 2.04, 3.0}))
        loose.push_back(hit);
    // Low chords stabbed short (do 36-40-43, ré 38-42-45): no kit, though kick, snare and hats keys sound
    // together.
    song.channel("Piste 3");
    std::vector<std::pair<int, double>> stabs;
    for (const auto pitch : {36, 40, 43})
        for (const auto& hit : onBeats(pitch, {0.0, 2.0}))
            stabs.push_back(hit);
    for (const auto pitch : {38, 42, 45})
        for (const auto& hit : onBeats(pitch, {1.0, 3.0}))
            stabs.push_back(hit);
    const auto loop = song.hits("Boucle",
                                4.0,
                                {{"Piste 1", kit},
                                 {"Piste 2", loose},
                                 {"Piste 3", stabs},
                                 {"808", onBeats(36, {0.0, 1.0, 2.0, 3.0})}});
    song.place(loop, 1);

    const auto reading = song.read();
    CHECK(channelNamed(song, reading, "Piste 1").role == MixRole::percussion);
    CHECK_FALSE(channelNamed(song, reading, "Piste 1").roleKnown);
    CHECK(channelNamed(song, reading, "Piste 2").role == MixRole::percussion);
    CHECK_FALSE(isDrumRole(channelNamed(song, reading, "Piste 3").role));
    CHECK(channelNamed(song, reading, "808").role == MixRole::bass);
    CHECK(channelNamed(song, reading, "808").roleKnown);
}

TEST_CASE("SongReading: notes out of the key are counted and placed, never for drums")
{
    Song song;
    band(song);
    auto rows = rowsOf();
    rows["Bass"] = {33, 33, 33, 33, 25, 25, 25, 25, 36, 36, 36, 36, 31, 31, 31, 31}; // do# where fa was
    rows["Kick"] = repeated({37, 37, 37, 37}, 4);                                    // a rim, out of key
    const auto loop = song.pattern("Boucle", 16.0, rows);
    auto second = rows;
    second["Lead"] = {76, 74, 72, 74, 72, 72, 69, 69, 67, 69, 72, 72, 71, 71, 67, 69};
    const auto other = song.pattern("Suite", 16.0, second);
    song.place(loop, 1);
    song.place(other, 5);

    const auto reading = song.read();
    const auto bass = std::find_if(reading.channels.begin(),
                                   reading.channels.end(),
                                   [](const ChannelReading& channel) { return channel.name == "Bass"; });
    REQUIRE(bass != reading.channels.end());
    CHECK(bass->outOfKey == 8);
    CHECK(bass->outOfKeyClasses == std::vector<int>{1});
    CHECK(bass->outOfKeyBars == std::vector<int>{2, 6});
    const auto ids = idsOf(remarksOf(reading));
    CHECK(has(ids, "hors-tonalite:" + song.channels.at("Bass").toString()));
    CHECK_FALSE(has(ids, "hors-tonalite:" + song.channels.at("Kick").toString()));
}

TEST_CASE("SongReading: out of key is said of a few wrong notes, never when most notes are out")
{
    Song song;
    band(song);
    song.channel("Second");
    song.channel("Pad");
    auto rows = rowsOf();
    rows["Second"] = {69, 72, 76, 61, 72, 69, 67, 61, 64, 67, 72, 61, 67, 71, 74, 61}; // a quarter out
    rows["Pad"] = repeated({61, 66, 68, 70}, 4);                                       // all out
    const auto loop = song.pattern("Boucle", 16.0, rows);
    auto second = rows;
    second["Lead"] = {76, 74, 72, 74, 72, 72, 69, 69, 67, 69, 72, 72, 71, 71, 67, 69};
    song.place(loop, 1);
    song.place(song.pattern("Suite", 16.0, second), 5);

    const auto reading = song.read();
    REQUIRE(reading.key.has_value());
    CHECK(generation::describe(*reading.key) == "La mineur");
    const auto counted = [&reading](const std::string& name)
    {
        for (const auto& channel : reading.channels)
            if (channel.name == name)
                return channel.outOfKey;
        return -1;
    };
    CHECK(counted("Second") == 8);
    CHECK(counted("Pad") == 32);
    const auto ids = idsOf(remarksOf(reading));
    CHECK(has(ids, "hors-tonalite:" + song.channels.at("Second").toString()));
    CHECK_FALSE(has(ids, "hors-tonalite:" + song.channels.at("Pad").toString()));

    // The copilot reads the same rule: the Pad's 32 out of 32 never reach song.read.
    const auto text = json::write(reading.toValue());
    std::size_t said = 0;
    for (auto at = text.find("\"outOfKey\""); at != std::string::npos; at = text.find("\"outOfKey\"", at + 1))
        ++said;
    CHECK(said == 1);
    CHECK(text.find("\"count\":8") != std::string::npos);
    CHECK(text.find("\"count\":32") == std::string::npos);
}

TEST_CASE("SongReading: a sketch under eight bars is not judged")
{
    Song song;
    band(song, false);
    song.place(song.pattern("Boucle", 16.0, rowsOf(false)), 1);
    const auto reading = song.read();
    CHECK(reading.bars == 4);
    CHECK_FALSE(reading.missing.empty());
    CHECK(remarksOf(reading).empty());
}

TEST_CASE("SongReading: the kick over the bass is read where the kick is, as the mixing reads it")
{
    Song song;
    band(song);
    song.place(song.pattern("Couplet", 16.0, rowsOf()), 1);

    // The demonstration: a kick that is loud at 125 Hz and quiet at 63 Hz, over an 808 that
    // is loud at 63 Hz. At 63 Hz alone the reading said 9.4 dB under, where the mixing said 17.8 dB over.
    const auto heard = [](float at63, float at125)
    {
        mix::StreamMeasure measure{};
        measure.integratedLufs = -14.0;
        measure.bandsDb.fill(mix::silenceDb);
        measure.bandsDb[1] = at63;
        measure.bandsDb[2] = at125;
        std::array<float, mix::bandCount> bands{};
        bands.fill(-120.0f);
        bands[1] = at63;
        bands[2] = at125;
        measure.hopBands.assign(10, bands);
        measure.hopActive.assign(10, true);
        return measure;
    };
    SongSound sound;
    sound.tracks[song.channels.at("Kick").toString()] = heard(-30.0f, -12.0f);
    sound.tracks[song.channels.at("Bass").toString()] = heard(-20.0f, -30.0f);
    sound.master = heard(-14.0f, -14.0f);

    const auto reading = song.read(&sound);
    REQUIRE(reading.kickOverBassDb.has_value());
    CHECK(*reading.kickOverBassDb == doctest::Approx(18.0));
}

TEST_CASE("SongReading: the sound, when measured, says the master's peak and a hidden melody")
{
    Song song;
    band(song);
    const auto verse = song.pattern("Couplet", 16.0, rowsOf());
    auto other = rowsOf();
    other["Lead"] = {
        64, 67, 60, 62, 60, 57, 55, 57, 52, 55, 60, 59, 55, 59, 62, 60}; // in the chords' register
    const auto chorus = song.pattern("Refrain", 16.0, other);
    song.place(verse, 1);
    song.place(chorus, 5);

    const auto heard = [](double lufs)
    {
        mix::StreamMeasure measure{};
        measure.integratedLufs = lufs;
        measure.truePeakDb = lufs + 10.0;
        return measure;
    };
    SongSound sound;
    sound.tracks[song.channels.at("Kick").toString()] = heard(-14.0);
    sound.tracks[song.channels.at("Bass").toString()] = heard(-15.0);
    sound.tracks[song.channels.at("Chords").toString()] = heard(-12.0);
    sound.tracks[song.channels.at("Lead").toString()] = heard(-20.0);
    sound.master = heard(-9.0);

    const auto reading = song.read(&sound);
    CHECK(reading.sound);
    REQUIRE(reading.truePeakDb.has_value());
    CHECK(*reading.truePeakDb == doctest::Approx(1.0));
    const auto ids = idsOf(remarksOf(reading));
    CHECK(has(ids, "crete"));
    CHECK(has(ids, "melodie-cachee:" + song.channels.at("Lead").toString()));
    CHECK(reading.summary().find("le son pas encore mesuré") == std::string::npos);

    sound.master = heard(-14.0);
    sound.tracks[song.channels.at("Lead").toString()] = heard(-13.0);
    const auto fixed = remarksOf(song.read(&sound));
    CHECK(fixed.empty());
}
