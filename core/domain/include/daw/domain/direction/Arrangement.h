// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "daw/domain/Ids.h"
#include "daw/domain/command/Command.h"
#include "daw/domain/direction/Direction.h"

#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace daw::domain
{
class ProjectState;
}

namespace daw::domain::direction
{

// « Arranger comme la référence »:
// the project's patterns laid along the reference's sections, by rules on its
// numbers, never a model — the same split as the kit.
//
// A pattern belongs to the stem of its channel's role (the mix's guess:
// kick, snare, hats and percussion are drums; bass is bass; chords and
// melody are the rest). It plays in a section when that stem plays there half
// the time or more. Sections of the same letter get the same choice, read
// from their mean. A section more than 6 dB under the loudest keeps half of
// its patterns, the lowest taken off first (the bass, then the drums). The
// reference's voice arranges nothing: vocal and effect patterns stay where
// they are. Each section is filled with whole blocks of its patterns, the
// last one cut at the section's end: a block never runs past its pattern.
//
// What a person keeps besides is left out:
// a
// pattern without a note, and one on a channel whose card still waits for
// « Garder » (a transcription, stems: `unkept`, which only the screen knows).
// One drum pattern plays at a time: the one with the most notes a bar, the
// first in the project's order on a tie. The rest of a stem may sound
// together (chords under a melody). When the reference's tempo is not the
// project's, a last sentence says so: its sections keep their bars, not its
// seconds, and its audio laid under the song does not follow them.

struct Laying
{
    PatternId pattern;
    double startBeats{0.0};
    std::optional<double> lengthBeats; // a last block cut at the section's end

    friend bool operator==(const Laying& lhs, const Laying& rhs) = default;
};

struct ArrangedSection
{
    GridSection section;
    std::vector<PatternId> patterns; // what plays there, in the project's order
    bool quieter{false};             // more than 6 dB under the loudest: half kept
};

struct Arrangement
{
    std::vector<ArrangedSection> sections;
    std::vector<PlacementId> removed; // the arranged patterns' blocks, before
    std::vector<Laying> laid;
    std::vector<std::string> said; // French, one sentence per section
    std::string refused;           // why nothing can be arranged; empty when it can
};

inline constexpr double playsFrom = 0.5; // share of a section a stem plays to count there
inline constexpr double quieterDb = 6.0;

// The stems a pattern can follow, indexes in stemNames.
inline constexpr std::size_t drumsStem = 1;
inline constexpr std::size_t bassStem = 2;
inline constexpr std::size_t otherStem = 3;

// A pattern to lay: the stem it follows, and the name its sentence says.
struct Arranged
{
    PatternId pattern;
    double lengthBeats{16.0};
    std::size_t stem{otherStem};
    std::string name;
};

[[nodiscard]] Arrangement arrangeLikeReference(const ProjectState& state,
                                               const std::vector<TrackId>& unkept = {});

// The tempos further apart than this are said to differ.
inline constexpr double tempoSaidFrom = 0.5;

// The rules alone: these patterns along these sections (the reference's, and
// the same on the project's grid, one for one). What arrangeLikeReference and
// the base of the front door both lay; nothing is removed.
[[nodiscard]] Arrangement arrange(const std::vector<Section>& sections,
                                  const std::vector<GridSection>& grid,
                                  const std::vector<Arranged>& patterns);

// What writes it, for one group: the removals, then a pattern.place per
// laying, each with an identifier made here, by the caller of the bus
// (none is made in apply()). Existing verbs only: no schema.
[[nodiscard]] std::vector<std::unique_ptr<Command>> commandsOf(const Arrangement& arrangement);

} // namespace daw::domain::direction
