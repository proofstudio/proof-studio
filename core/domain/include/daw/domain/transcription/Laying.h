// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "daw/domain/Ids.h"
#include "daw/domain/Result.h"
#include "daw/domain/command/Command.h"
#include "daw/domain/project/ProjectState.h"

#include <array>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace daw::domain::transcription
{

// « En faire des notes »: the
// notes `daw-services transcrire` heard in an audio clip, laid in the project.
//
// A melody or a bass goes on a new channel, « <clip> · notes », on its own
// insert, playing the instrument of a new channel; a drum loop on three, Kick,
// Caisse claire and Charley, each on its insert, playing Proof's sounds. One
// new pattern holds them, as long as the clip, laid at the beat the clip
// starts. The clip is left as it is. Nothing is quantised: the notes are where
// they were heard, as a take. Every command exists — track.add, track.set_sample,
// pattern.create, pattern.add_track, note.add, pattern.place —, executed as
// one group: one Ctrl+Z takes it all back. No new verb, no schema.
//
// Pure: the caller engenders every identifier before, as every command asks.

enum class Role
{
    melody,
    bass,
    drums
};

// A note as heard, in seconds from the start of the clip's sound; for a drum
// hit, its pitch is a General MIDI key (36 kick, 38 snare, 42 hat).
struct Heard
{
    double onsetSeconds{0.0};
    double offsetSeconds{0.0};
    int pitch{60};
    int velocity{100};
};

struct Laying
{
    AudioClipId clip;
    Role role{Role::melody};
    std::vector<Heard> notes;
    double clipSeconds{0.0}; // the length of the clip's sound as it plays
    std::string clipName;    // "voix.wav", for the channel's and the pattern's names

    // Engendered by the caller: a melody or a bass uses the first track and
    // insert, drums all three (kick, snare, hat); a note an identifier, in
    // the order of `notes`.
    std::array<TrackId, 3> tracks{};
    std::array<TrackId, 3> inserts{};
    // The piano of Proof a melody's channel plays; nil: none (a caller of before).
    PluginId instrument{};
    PatternId pattern;
    std::array<ClipId, 3> rows{};
    PlacementId placement;
    std::vector<NoteId> noteIds;

    // Proof's kick, snare and hat, already in the content store: drums only.
    std::array<SampleRef, 3> drumSounds{};
};

// The commands that lay `laying` in `state`, in order. Fails, touching
// nothing, on a clip that is not there, an identifier already in the project
// or missing, or a laying with no note.
[[nodiscard]] Result<std::vector<std::unique_ptr<Command>>> commandsFor(const ProjectState& state,
                                                                        const Laying& laying);

// "En faire des notes : voix.wav", the history's label for the group.
[[nodiscard]] std::string groupLabel(const Laying& laying);

// The name of the channel of a melody or a bass: « voix · notes ».
[[nodiscard]] std::string channelName(const std::string& clipName);

// The role a stem laid by Proof is, by its name (« Basse — Chanson.wav », stems::label): the voice and the
// rest a melody, the bass a bass, the drums drums. Nothing for any other clip: it is separated first.
[[nodiscard]] std::optional<Role> roleOfStem(const std::string& sampleName);

} // namespace daw::domain::transcription
