// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "daw/domain/Ids.h"
#include "daw/domain/Result.h"
#include "daw/domain/command/Command.h"
#include "daw/domain/project/ProjectState.h"

#include <memory>
#include <string>
#include <vector>

namespace daw::domain::midi
{

// The notes in and out of Proof as MIDI: what a pattern or the whole
// song plays, one track per channel, with the velocity, the tempo and the meter; and a .mid dropped on the
// canvas laid as one new pattern. Pure: the file itself is written and read by the application
// (juce::MidiFile). Beats are quarter notes in Proof as in MIDI, so nothing is converted. No new verb, no
// schema.

// What a block plays of a row's notes, in the block's own beats: the notes that start inside its part of the
// pattern, none sounding past its end, the pattern played again while the block lasts when it repeats. The
// rule the engine plays (ProjectProjector's keepPart), here so that what is exported is what is heard.
[[nodiscard]] std::vector<Note> playedNotes(const std::vector<Note>& notes,
                                            double offsetBeats,
                                            double lengthBeats,
                                            double patternBeats,
                                            bool repeats);

struct Track
{
    std::string name;
    std::vector<Note> notes; // in beats from the start of the file, in time order
};

struct Song
{
    std::vector<TempoPoint> tempo; // at least one, the first at beat 0
    TimeSignature signature;
    std::vector<Track> tracks;
};

// A pattern from its start: a track per channel that has notes in it. The tempo where the song starts.
[[nodiscard]] Song ofPattern(const ProjectState& state, PatternId pattern);

// The whole canvas: a track per channel, every block it plays unfolded as the engine plays it.
[[nodiscard]] Song ofSong(const ProjectState& state);

// A .mid laid in the project: a new pattern holding a new channel per track with notes, each on its own
// insert, placed at `atBeats`. The file's tempo and meter are taken only by a project with no note and no
// audio clip yet; otherwise the project keeps its own, and `keepsTempo` says so to the caller.
struct Laying
{
    Song song;
    std::string name; // the file's, without its extension: the pattern's name
    double atBeats{0.0};
    LaneId lane{}; // the line under the pointer; nil: the pattern's own line

    // Engendered by the caller: a channel, an insert and a row per track with notes, a note identifier per
    // note in the order of the tracks then their notes, a tempo point identifier per tempo point after the
    // first.
    std::vector<TrackId> tracks;
    std::vector<TrackId> inserts;
    std::vector<ClipId> rows;
    // A plugin identifier per track, for the piano of Proof its channel plays; a track
    // whose name says a bass or drums keeps the built-in synth, and its identifier is not used. Without
    // them (a caller of before), no channel gets a piano.
    std::vector<PluginId> instruments;
    PatternId pattern;
    PlacementId placement;
    std::vector<NoteId> noteIds;
    std::vector<TempoPointId> tempoIds;
};

// Whether `state` takes the file's tempo and meter: nothing in it plays yet.
[[nodiscard]] bool takesTempo(const ProjectState& state);

// The commands that lay `laying` in `state`, in order, executed as one group. Fails, touching nothing, on a
// file with no note, an identifier missing or already in the project. A tempo point of the file that falls on
// a beat where the project already has one sets that one's tempo instead of failing.
[[nodiscard]] Result<std::vector<std::unique_ptr<Command>>> commandsFor(const ProjectState& state,
                                                                        const Laying& laying);

// "Importer le MIDI : groove.mid", the history's label for the group.
[[nodiscard]] std::string groupLabel(const std::string& fileName);

} // namespace daw::domain::midi
