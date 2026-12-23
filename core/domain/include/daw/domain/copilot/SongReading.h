// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "daw/domain/Ids.h"
#include "daw/domain/Value.h"
#include "daw/domain/generation/Constraints.h"
#include "daw/domain/mix/Measurement.h"
#include "daw/domain/project/ProjectState.h"

#include <map>
#include <optional>
#include <string>
#include <vector>

namespace daw::domain::copilot
{

// « Lire le morceau »: what Proof already knows of the
// song, read for the copilot in numbers. Measuring is not deciding: everything here is local and
// deterministic, the same project and the same measure give the same reading; a model only reads it.
//
// Two floors. The notes, at once, from the project alone: the role of each channel, the key and what plays
// out of it, the sections, what plays where and how densely, what is missing. The sound, when a render of
// the song was measured for this very project (the mix's measure, MixRender): the level of each section,
// each channel as it is heard (its faders applied), the master's peak and loudness, what masks what.

// What the render measured, by the domain track's id text; the master as it leaves.
struct SongSound
{
    std::map<std::string, mix::StreamMeasure> tracks;
    mix::StreamMeasure master;
};

struct ChannelReading
{
    TrackId id{};
    std::string name;
    MixRole role{MixRole::fx};
    bool roleKnown{false};
    std::string because; // « d'après le nom « Kick » »
    bool muted{false};
    // Plays an audio clip: its level is read, never what it holds (drums, changes).
    bool audio{false};
    int notes{0}; // played in the song, every block unfolded
    int lowest{0};
    int highest{0};
    // Played notes whose pitch class is out of the song's key; never counted for drums.
    int outOfKey{0};
    std::vector<int> outOfKeyClasses; // pitch classes, 0 = do
    std::vector<int> outOfKeyBars;    // counted from 1, the first ones
    // As heard: the measure through its own fader and its insert's, LUFS; nothing without a sound.
    std::optional<double> heardLufs;
    std::optional<double> peakDb;
};

struct SectionReading
{
    int fromBar{1}; // counted from 1
    int toBar{1};   // the last bar, included
    char label{'A'};
    std::vector<std::string> patterns; // names, as the canvas writes them
    int laid{0};                       // the blocks of its most laid part of a pattern that start in it
    std::vector<TrackId> playing;
    // Those of `playing` heard here by an audio clip, whose content is not read: a section they carry alone
    // is never « frozen » nor « empty » for the reading, which cannot tell.
    std::vector<TrackId> audio;
    std::map<TrackId, double> notesPerBar;
    std::optional<double> loudnessLufs; // the master over the section, ungated
};

struct OverlapReading
{
    TrackId first{};
    TrackId second{};
    std::string band; // « 250 Hz »
    double share{0.0};
};

struct ReferenceReading
{
    std::string name;
    std::optional<double> bpm;
    std::optional<generation::Key> key;
    std::string form; // « A B C B D C A »
    std::optional<double> loudnessLufs;
    // A part heard once, between the first and the last section: what a person calls a bridge.
    std::optional<char> bridge;
};

struct SongReading
{
    double bpm{120.0};
    double beatsPerBar{4.0};
    int bars{0};
    double seconds{0.0};
    std::optional<generation::Key> key;
    std::vector<ChannelReading> channels;
    std::vector<SectionReading> sections;
    // The parts a song is made of that nothing plays: « batterie », « basse », « accords », « mélodie »; said
    // only when every channel's role is known.
    std::vector<std::string> missing;
    bool sound{false};
    std::optional<double> loudnessLufs;
    std::optional<double> truePeakDb;
    std::vector<OverlapReading> overlaps;
    std::optional<double> kickOverBassDb;
    std::optional<ReferenceReading> reference;
    std::optional<char> bridge; // the song's own, the same rule as the reference's

    [[nodiscard]] Value toValue() const;
    // « Lu : 36 mesures, la mineur, A B B B B, -14,2 LUFS » : what the DAW writes under an answer that read
    // it.
    [[nodiscard]] std::string summary() const;
};

// `unkept`: the channels whose card still waits for « Garder », left out (a transcription not kept is not
// the song). `sound`: the measure of this project's render, or nothing.
[[nodiscard]] SongReading readSong(const ProjectState& state,
                                   const std::vector<TrackId>& unkept = {},
                                   const SongSound* sound = nullptr);

// What Proof says first, unasked: a defect it is sure of, with its
// number. Rules, never a model. `id` names the defect where it is: what a model chooses it by.
struct Remark
{
    std::string id;       // « sans-basse », « hors-tonalite:<track> »
    std::string sentence; // French, with its number
};
[[nodiscard]] std::vector<Remark> remarksOf(const SongReading& reading);
// The sentence of the remark a model chose by its id, empty when it names none of these.
[[nodiscard]] std::string chosenSentence(const std::vector<Remark>& remarks, const std::string& id);

// The thresholds of the remarks, read by the tests.
inline constexpr int remarkLeastBars = 8;  // a sketch shorter than this is not judged
inline constexpr int sameContentBars = 16; // the same thing this long, repeated, is « une seule section »
inline constexpr double outOfKeyShare = 0.15;      // of a channel's notes
inline constexpr double outOfKeyMostShare = 0.5;   // beyond, another key, not wrong notes
inline constexpr int outOfKeyLeast = 4;            // notes
inline constexpr double hiddenUnderDb = 6.0;       // a melody this far under the chords
inline constexpr double clippingPeakDb = 0.0;      // dBTP
inline constexpr double overlapWorthNaming = 0.25; // share of the shared time

} // namespace daw::domain::copilot
