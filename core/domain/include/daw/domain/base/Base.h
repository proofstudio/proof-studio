// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "daw/domain/Ids.h"
#include "daw/domain/Value.h"
#include "daw/domain/command/Command.h"
#include "daw/domain/direction/Direction.h"
#include "daw/domain/generation/Continuation.h"
#include "daw/domain/kit/Features.h"
#include "daw/domain/project/ProjectState.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace daw::domain::base
{

// The front door: a song the
// person loves, read into numbers, and a base made from them — the tempo, the
// key, a kit from their samples, drums, an 808 on the tonic, chords, laid along
// the song's sections. Never the main melody, never the voice: the matter,
// never the finished song.

// --- the starting drums -------------------------------------------------------

enum class Family : std::uint8_t
{
    trap,
    drill,
    boomBap,
    afro,
    pop,
    lofi,
    // Offered only by the MCP door's drums.style: the departures keep the six above.
    drillFr,
    reggaeton
};

[[nodiscard]] std::string_view nameOf(Family family) noexcept; // « trap », « boom bap »…

// A starting pattern, written by hand, never drawn. Each row in sixteenths,
// one character a step, bars split by '|': 'x' an accent, 'o' a hit, '-' a
// ghost, 'r' two thirty-seconds, 't' three thirty-seconds in a triplet, '.'
// nothing. An empty row plays nothing. Every row of a pattern has as many bars
// as its kick.
struct DrumPattern
{
    Family family{Family::trap};
    std::string_view name;
    double fromBpm{0.0};
    double toBpm{0.0};
    double swing{0.0}; // the share of a sixteenth the off-sixteenths are late
    std::string_view kick;
    std::string_view snare;
    std::string_view hat;
    std::string_view openHat;
    std::string_view percussion;
    std::string_view source; // where it comes from, in French
};

[[nodiscard]] const std::vector<DrumPattern>& startingDrums();

// The styles only the MCP door's drums.style offers, written by hand as the table above: the
// French drill and the reggaeton. Never in drumsFor, so the departures do not change.
[[nodiscard]] const std::vector<DrumPattern>& doorDrums();

// The patterns of the families whose range holds the tempo, in the table's
// order; when none holds it, those of the family nearest to it.
[[nodiscard]] std::vector<const DrumPattern*> drumsFor(double bpm);

struct Hit
{
    double beat{0.0};
    int velocity{100};
    double length{0.25};

    friend bool operator==(const Hit& lhs, const Hit& rhs) = default;
};

// How many bars a row holds; 0 for an empty one.
[[nodiscard]] int barsOf(std::string_view row) noexcept;

// A row read, repeated over `bars` bars of four beats. `step` is a sixteenth; a sixteenth triplet (1/6 of
// a beat) reads a row of 24 steps a bar, as drums.write's 1/16T grid does.
[[nodiscard]] std::vector<Hit> hitsOf(std::string_view row, double swing, int bars, double step = 0.25);

// --- the preparer -------------------------------------------------------------

// What of the song serves as the model: each box of the card.
struct Uses
{
    bool tempo{true};
    bool key{true};
    bool sound{true};
    bool structure{true};

    friend bool operator==(const Uses& lhs, const Uses& rhs) = default;
};

// One sound of the kit, already in the project's store; the 808's measured
// pitch class (0 is C), -1 when it has none.
struct Sound
{
    kit::Role role{kit::Role::kick};
    SampleRef sample;
    int pitchClass{-1};
};

// The drum rows of the base, in the order of the rack: a role, a channel name, a level.
struct DrumRow
{
    kit::Role role;
    const char* name;
    double volumeDb;
    std::string_view DrumPattern::*row;
};

[[nodiscard]] const std::vector<DrumRow>& drumRows();

// The kit's sound of a role; a clap when the kit has no snare; nullptr when none.
[[nodiscard]] const Sound* soundOf(const std::vector<Sound>& kit, kit::Role role);

struct Request
{
    direction::Reading reading; // the song: numbers, a name and a digest, never its audio or its path
    Uses uses;
    direction::Direction direction; // the project's, before
    double projectBpm{120.0};
    std::vector<Sound> kit; // a role without a sound has no channel; the 808 plays on 4OSC
    std::uint64_t seed{0};
    std::vector<std::string> patternNames; // the project's, as shownNames() gives them: the base's are free
};

inline constexpr double patternBeats = 16.0; // four bars of four beats, every pattern of the base

// What the base is, decided from the request alone.
struct Plan
{
    double bpm{120.0};
    generation::Key key{};
    // Where the key comes from, said beside it (« La mineur » came from nowhere the person
    // could see): the song read sure, its first candidate, the Direction, or Proof's own default.
    enum class KeyFrom
    {
        song,
        candidate,
        direction,
        fallback
    };
    KeyFrom keyFrom{KeyFrom::song};
    const DrumPattern* drums{nullptr};
    std::vector<direction::Section> sections; // empty: eight bars, no structure
    std::vector<direction::GridSection> grid;
};

[[nodiscard]] Plan plan(const Request& request);

// The chords the source of notes is asked for: four bars in the key of the
// plan, nothing under them, a variant drawn from the seed.
[[nodiscard]] generation::RangeRequest chordsRequest(const Request& request);

struct Base
{
    std::vector<std::unique_ptr<Command>> commands; // one group, in this order
    Value provenance;
    std::string said;                  // « 140 BPM · la mineur · trap 1 · 6 canaux · 24 mesures »
    std::vector<std::string> sections; // a sentence per section, as the arrangement says it
    Plan plan;
    int channels{0};
    int bars{0};
};

// The group. `chords` is what the source answered to chordsRequest(), and
// `chordsSource` its name; `nextId` gives every identifier, drawn in an order
// fixed here: the same request, chords and identifiers give the same group,
// byte for byte.
[[nodiscard]] Base prepare(const Request& request,
                           const std::vector<generation::GhostNote>& chords,
                           std::string_view chordsSource,
                           const std::function<Ulid()>& nextId);

// « Partir d'un kit »: the kit laid
// down, a channel a sound (« Poser le kit »), and the starting drums
// of the tempo on it: a pattern of four bars, named by freePatternName() after
// `patternNames` (the project's, as shownNames() gives them), a row a channel the
// drums play, two blocks. The 808 has its channel and no note: without a song,
// no tonic. The drums are those of the tempo the seed picks, as for the base;
// one group, every identifier from `nextId`, in an order fixed here.
[[nodiscard]] Base drumsOnKit(const std::vector<Sound>& kit,
                              double bpm,
                              std::uint64_t seed,
                              const std::vector<std::string>& patternNames,
                              const std::function<Ulid()>& nextId);

// « Fais-moi une batterie »:
// what the source of notes is asked for one drum row, `role` among kick, snare and closed hat. Four bars of a
// sample channel, the rhythm imposed, each row its own density and resolution so that the three do not
// strike alike; the variant drawn from the seed and the row.
[[nodiscard]] generation::RangeRequest drumRequest(kit::Role role, std::uint64_t seed);

// The rows the generator wrote, each on its sound: a channel a sound at the levels of drumRows(), one
// pattern of four bars, a row a channel, two blocks. A row without its sound in `kit`, or without notes, is
// left out. One group, every identifier from `nextId`, in an order fixed here; in a started project as in
// an empty one.
struct DrumLine
{
    kit::Role role;
    std::vector<generation::GhostNote> notes;
};
// The sounds of « Fais-moi une batterie »: the person's (`own`, chosen from their library, empty without
// one), and Proof's for each row (kick, snare or clap, closed hat) they have no sound for. `proofs` is
// asked only then. `from` says where they come from, in the words Proof answers with.
struct DrumSounds
{
    std::vector<Sound> sounds;
    std::string from; // « tes sons », « les sons de Proof », « tes sons et ceux de Proof »
};
[[nodiscard]] DrumSounds drumSounds(std::vector<Sound> own,
                                    const std::function<std::vector<Sound>()>& proofs);

[[nodiscard]] Base drumsWritten(const std::vector<Sound>& kit,
                                const std::vector<DrumLine>& lines,
                                const std::vector<std::string>& patternNames,
                                const std::function<Ulid()>& nextId);

// The note that plays the tonic on an 808 sampled at `pitchClass` (its own
// pitch at the channel's 60), within -6..+5 semitones; on 4OSC (pitchClass
// -1 and no sample), the tonic in the first octave.
[[nodiscard]] int bassNote(int tonic, int pitchClass, bool sampled) noexcept;

} // namespace daw::domain::base
