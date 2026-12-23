// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "daw/domain/Ids.h"
#include "daw/domain/Result.h"
#include "daw/domain/Value.h"
#include "daw/domain/copilot/Tools.h"
#include "daw/domain/generation/Constraints.h"
#include "daw/domain/generation/Generator.h"
#include "daw/domain/project/ProjectState.h"

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace daw::domain::copilot
{

// What notes.write (Tools.h) carries, checked, and the read that goes with it. Pure reads of the project:
// the ui layer draws the identifiers and builds the commands (CopilotRequest).

// The bounds a written line is held to. A hand can do more; a model that writes past them has lost its way.
inline constexpr int writtenNotesLimit = 512;
inline constexpr int writtenBarsLimit = 32;
inline constexpr double writtenShortestBeats = 1.0 / 16.0;

// What notes.write asked, read and checked against the project. Nothing of it is in the project yet.
struct WrittenNotes
{
    ClipId clipId{};
    PatternId patternId{};
    generation::Role role{generation::Role::melody};
    bool replace{true};
    std::vector<generation::GhostNote> notes; // in time, then by pitch
    // The pattern's length once the line is in it: whole bars up to the end of its last note, never
    // shorter than it was; a length the person fixed is not moved.
    double lengthBeats{0.0};

    // « 14 notes, de do2 à sol3, 4 mesures » for the model's next turn: what Proof wrote, not what was meant.
    [[nodiscard]] Value toValue(double beatsPerBar) const;
};

// Every note holds or none is written: four numbers each (start, length, pitch, velocity), a pitch and a
// velocity MIDI knows, a length that can be heard, a start inside the pattern or the bars it may grow to,
// no note twice. The refusal names the note and what to change, for the model to correct.
[[nodiscard]] Result<WrittenNotes> readWrittenNotes(const ProjectState& state, const Value& payload);

// The same checks for a drum line (the MCP door's drums.write): `payload` is {clipId, notes,
// replace?}, the role is rhythm.
[[nodiscard]] Result<WrittenNotes> readWrittenHits(const ProjectState& state, const Value& payload);

// Notes as a model reads and writes them: [[start, length, pitch, velocity]], times to the thousandth of
// a beat.
[[nodiscard]] Value notesValue(const std::vector<generation::GhostNote>& notes);

// What plays where a line will sound, read by the rules for the model: it composes on numbers, never on a
// sound. In song time when the pattern is laid (its first block that plays, every other pattern over it
// unfolded: the chords of another pattern are heard, which Context::of's harmony does not do); the
// pattern's own rows otherwise; the song from its start when no pattern is named or nothing plays in it.
struct NotesContext
{
    struct Bar
    {
        int bar{1};               // counted from 1, in the range
        std::vector<int> classes; // pitch classes that sound, the longest first, four at most
        std::optional<int> bass;  // the class of the lowest pitch that sounds
        std::optional<int> root;  // the triad of the key that covers most of it (detectChord)
    };

    struct Line
    {
        std::string name;
        std::string role; // « kick », « basse », « accords »
        int notes{0};
        int lowest{0};
        int highest{0};
    };

    double bpm{120.0};
    double beatsPerBar{4.0};
    std::optional<generation::Key> key;
    double lengthBeats{16.0}; // the range read, from its start
    bool laid{false};         // read in song time, over the pattern's block
    std::vector<Bar> bars;
    std::vector<double> kick;               // its hits, beats from the start of the range
    std::vector<Line> lines;                // what plays in the range, the line being written left out
    std::vector<generation::GhostNote> own; // the line as it is, when one is named

    [[nodiscard]] Value toValue() const;
};

// `clip`: the line that will be rewritten, left out of what is heard. `pattern`: where a new line will go.
// `unkept`: channels whose card still waits for « Garder », as everywhere.
[[nodiscard]] NotesContext notesContext(const ProjectState& state,
                                        std::optional<ClipId> clip,
                                        std::optional<PatternId> pattern,
                                        const std::vector<TrackId>& unkept = {});

// The same, from the read's payload ({clipId?, patternId?}); an identifier the project does not hold is
// refused, never read as « the whole song ».
[[nodiscard]] Result<NotesContext>
notesContext(const ProjectState& state, const Value& payload, const std::vector<TrackId>& unkept = {});

} // namespace daw::domain::copilot
