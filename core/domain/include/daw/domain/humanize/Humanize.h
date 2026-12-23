// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "daw/domain/command/Command.h"
#include "daw/domain/project/ProjectState.h"

#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

namespace daw::domain::humanize
{

// « Humaniser avec Proof »: notes
// written with the mouse moved off the grid and their velocities shaded as a musician would play
// them, by rules on the role of the notes. Local rules, no model: measuring is not deciding.
//
// The chance is drawn by the caller, a seed per trial; this is a pure function of the notes, the
// feel, the amount and the seed. What reaches the bus are the values it gives (note.move,
// note.set_velocity): apply() draws nothing, and a replay gives the same project.

// How the notes are played: the role of the row (the mix role the person gave its channel, else
// generation::roleOfRow), as the person may correct it.
enum class Feel : std::uint8_t
{
    chords,    // notes struck together are spread, low to high; a low hand apart is struck first
    melody,    // a phrase that breathes: accents on the strong beats, its end softer and later
    bass,      // tight on the beat, the off-beats a little behind
    kick,      // tight
    snare,     // laid back, its ghost notes a little ahead
    hats,      // the off-beat sixteenths behind, strong, weak, medium, weak
    percussion // a little of each, no pattern
};

// The bounds, at the full amount.
constexpr double maxMilliseconds = 20.0;
constexpr int maxVelocityChange = 12;
// « un peu ··· beaucoup », where the slider starts.
constexpr double defaultAmount = 0.25;

struct Settings
{
    Feel feel{Feel::melody};
    double amount{defaultAmount}; // 0 to 1
    std::uint64_t seed{0};
    double beatsPerSecond{2.0}; // the tempo at the notes: 120 BPM
    int beatsPerBar{4};
    // A note that ended within the pattern still does: its length does not grow by a few
    // milliseconds of a late last note. One that ends with the pattern keeps its start: the length
    // read from the notes would shrink at the next edit by hand. None when zero.
    double patternLength{0.0};
};

// A note's new start and velocity; its length and pitch do not change.
struct Moved
{
    NoteId id{};
    double startBeats{0.0};
    int velocity{100};

    friend bool operator==(const Moved&, const Moved&) = default;
};

// The feel of a row: the mix role the person gave its channel; else the role the rule reads in its
// notes (generation::roleOfRow); a rhythm row (a sampler, a row of one pitch) by a word of its name
// (kick, snare or clap, hat), else percussion.
[[nodiscard]] Feel feelOf(const Track& track, const std::vector<Note>& notes);

// One answer per note, in the order given. Never before the start of the pattern, never past another
// note of the same pitch, never more than the bounds from where the note was.
[[nodiscard]] std::vector<Moved> plan(const std::vector<Note>& notes, const Settings& settings);

// The note.move and note.set_velocity that humanize the notes `picked` of a row (all of them when empty), as
// Ctrl+H writes them and the MCP door's notes.humanize too: the feel given, or the row's; the
// tempo at the pattern's first block; the pattern's length never touched. `shown` gets the feel used.
// Nothing for a row that is not in a pattern.
[[nodiscard]] std::vector<std::unique_ptr<Command>> rowCommands(const ProjectState& state,
                                                                ClipId row,
                                                                const std::vector<NoteId>& picked,
                                                                std::optional<Feel> feel,
                                                                double amount,
                                                                std::uint64_t seed,
                                                                std::optional<Feel>* shown = nullptr);

} // namespace daw::domain::humanize
