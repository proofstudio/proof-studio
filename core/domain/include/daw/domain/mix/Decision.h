// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "daw/domain/Ids.h"
#include "daw/domain/Result.h"
#include "daw/domain/Value.h"
#include "daw/domain/command/Command.h"
#include "daw/domain/command/Provenance.h"
#include "daw/domain/mix/Measurement.h"
#include "daw/domain/project/ProjectState.h"
#include "daw/domain/tidy/Roles.h"

#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace daw::domain::mix
{

// What the mix decides, apart from what it measures.
//
//   The measure  — Measurement.h — is code: it guesses nothing.
//   The decision — a model, or the rules of this file when there is none —
//                  chooses among what is allowed, from numbers only.
//   The guards   — this file — are code too: bounds the decision cannot
//                  cross, checked before anything is tried, and said back.
//
// The same split as the generator's: what is right is decided by rules,
// what is chosen among it may be decided by a model.

// --- roles ---------------------------------------------------------------------

struct RoleGuess
{
    MixRole role{MixRole::fx};
    bool known{false};     // false: nothing said it, it is treated with care
    std::string because;   // « choisi par toi », « d'après le nom « Kick » »
    bool chosen{false};    // the person chose it: it is in the project
    bool fromNotes{false}; // only the notes said it (tidy::Evidence::notes): the song's reading doubts it
};

// In order of trust: the role the person chose; what the names, the preset,
// the sample or the notes say (tidy::classifyTrack); what the sound says
// (the measure: where its energy sits, how it hits). The model never decides
// a role.
[[nodiscard]] RoleGuess guessRole(const ProjectState& state,
                                  TrackId track,
                                  const StreamMeasure* measure,
                                  const tidy::PresetNames& presets = {});

[[nodiscard]] std::string roleLabel(MixRole role); // « kick », « basse », « voix »

// --- the axes ------------------------------------------------------------------

// Continuous, never a list of styles. Each from -1 to +1, 0 is neutral.
struct Axes
{
    double punch{0.0}; // propre (-1) ↔ percutant (+1): compression, drums up
    double focus{0.0}; // voix devant (-1) ↔ instru devant (+1)
    double width{0.0}; // serré (-1) ↔ large (+1): how far the sides are panned

    [[nodiscard]] Value toValue() const;
};

// What a mix aims at, beyond the balance of the roles: the spectral tilt of
// the master (band level minus the mean of the bands, ten values), its crest,
// its width. The axes give one; a reference recording gives another
// (« mixer comme ce morceau »). The decision reads a target, never where it
// came from.
struct Target
{
    std::optional<std::array<double, bandCount>> tilt; // nothing: no spectral aim
    std::optional<double> crestDb;
    std::optional<double> sideShare;
    // Each stem of the reference against its whole, in dB: « vocals », « drums », « bass »,
    // « other », what the direction reads from its four stems. Nothing: no balance to aim at.
    std::map<std::string, double> balanceDb;
    double amount{1.0}; // how far towards it, 0 to 1: the direction's « amount »
    std::string source; // « axes », or the reference's file name

    [[nodiscard]] Value toValue() const;
};

// The stem of the separator a role is heard in: the kick, the snare, the hats
// and the percussion in « drums », the bass in « bass », the voice in
// « vocals », the rest in « other ».
[[nodiscard]] std::string stemOf(MixRole role);

// The spectral tilt of a measure: each band minus the mean of the bands.
[[nodiscard]] std::array<double, bandCount> tiltOf(const StreamMeasure& measure);

// A reference recording, measured like the master, as a target.
[[nodiscard]] Target targetOf(const StreamMeasure& reference, std::string name);

// The axes that move the mix towards a target: more crest than the target
// means more punch wanted down, and so on. `amount` from 0 (the axes given)
// to 1 (all the way to the reference).
[[nodiscard]] Axes towards(const Target& target, const StreamMeasure& master, Axes given, double amount);

// --- the proposal --------------------------------------------------------------

// A measured number a sentence cites. The guards check it against the measure
// it names: a sentence that cites a number the measure does not hold is
// refused like a gain out of bounds.
struct Evidence
{
    std::string measure; // « bands.63 Hz », « lufs », « crest », « overlap.<other>.63 Hz »
    double value{0.0};

    [[nodiscard]] Value toValue() const;
    [[nodiscard]] static Result<Evidence> fromValue(const Value& value);
};

// One change of one strip, with its sentence. Values are targets, not
// differences: the state reached, which is what makes « Mixer » twice idempotent.
struct Change
{
    enum class Kind
    {
        volume,     // value: dB
        pan,        // value: -1..1
        equaliser,  // parameters: the internal equaliser's, in their units
        compressor, // parameters: the internal compressor's
        sidechain,  // parameters: those of a compressor of its own, that listens to `source` (schema 13)
        send,       // parameters: « reverb » and « echo », each a send level in dB, towards the DAW's own
    };

    TrackId track;
    Kind kind{Kind::volume};
    double value{0.0};
    std::map<std::string, double> parameters;

    std::string sentence; // French, plain, says the measure that justifies it
    std::vector<Evidence> evidence;

    TrackId source{}; // a sidechain only: the strip listened to, the kick

    [[nodiscard]] Value toValue() const;
    [[nodiscard]] static Result<Change> fromValue(const Value& value);
};

struct Proposal
{
    std::vector<Change> changes;
    std::string decidedBy; // « règles », or the model's name

    [[nodiscard]] Value toValue() const;
    [[nodiscard]] static Result<Proposal> fromValue(const Value& value);

    // The changes of one track, in order.
    [[nodiscard]] std::vector<const Change*> of(TrackId track) const;
};

// The master brought to a loudness, by the limiter of the DAW: code, never a model.
// The loudness of a released track, measured on 54 masters of 2026 (median -10.3 LUFS;
// the unmastered mixes of the bench stand at -15.7): what is aimed at without a reference.
inline constexpr double genreLoudnessLufs = -11.0;

struct Mastering
{
    double targetLufs{genreLoudnessLufs};
    double gainDb{0.0}; // into the limiter, its ceiling at Bounds::masterCeilingDb
    bool held{false};   // the target asked for more than the peaks may lose: stopped there, and said

    friend bool operator==(const Mastering& lhs, const Mastering& rhs) = default;
};

// What the limiter is asked, from the master as the dry run measured it: the gain that reaches the
// reference's loudness (the genre's without one), as long as the peaks lose 4 dB at most. Nothing when
// the master is within half a dB or louder, when it already holds a limiter of ours, or a plugin of the
// person's (a black box: it may be a limiter).
[[nodiscard]] std::optional<Mastering>
masteringOf(const ProjectState& state, const StreamMeasure& master, std::optional<double> referenceLufs);

// Its sentence: where the mix stood, where it goes, what it cost. `reachedLufs` as measured after.
[[nodiscard]] std::string
masteringSentence(const Mastering& mastering, double beforeLufs, double reachedLufs, bool reference);

// Who signs a kept mix: the copilot when a model decided; the generator when the rules did, with no
// model at all, like everything else made by rules.
[[nodiscard]] Actor authorOf(const Proposal& proposal) noexcept;

// --- what the decision is given --------------------------------------------------

// Everything the decision reads, and nothing else: numbers, roles, chains,
// axes, target, bounds. Never a sample of audio. This is also, as a Value,
// exactly what a model is sent.
struct Brief
{
    struct Strip
    {
        TrackId track;
        std::string name;
        RoleGuess role;
        double volumeDb{0.0};
        double pan{0.0};
        bool muted{false};
        std::vector<std::string> chain;           // names; « daw.eq », « daw.compressor » for ours
        std::map<std::string, double> equaliser;  // current internal one, if any
        std::map<std::string, double> compressor; // current internal one, if any
        TrackId sidechain;                        // the strip its sidechained compressor listens to, if any
        bool toReverb{false};                     // it already sends to a bus that holds a reverb of ours
        bool toEcho{false};                       // or an echo of ours
        StreamMeasure measure;
    };

    std::vector<Strip> strips;
    StreamMeasure master;
    std::vector<Overlap> overlaps; // indices into strips; never a kick with a bass

    // A kick over a bass, where it hits: what the carving of the bass
    // reads and cites, in place of their overlap, which a decaying kick
    // keeps whatever the bass does (see hitMarginDb).
    struct Margin
    {
        std::size_t hit{0};   // the kick, an index into strips
        std::size_t under{0}; // the bass
        std::size_t band{0};  // the octave that carries the kick, 0 to 2
        double marginDb{0.0};
    };
    std::vector<Margin> margins;
    Axes axes;
    Target target;

    [[nodiscard]] const Strip* find(TrackId track) const;
    [[nodiscard]] Value toValue() const; // what a model reads

    // The mix as the stems of a reference are read: each stem's
    // strips summed through their faders, against the sum of all, in dB; a
    // strip of unknown role counts in « other »; nothing for a stem without one.
    [[nodiscard]] std::map<std::string, double> balance() const;
};

[[nodiscard]] Brief briefOf(const ProjectState& state,
                            const std::map<std::string, StreamMeasure>& tracks,
                            const StreamMeasure& master,
                            Axes axes,
                            Target target,
                            const tidy::PresetNames& presets = {});

// Past this many strips the rules decide, a model or not. Measured at the bench on
// the raw multitracks of 30 tracks or more, master tilt against the engineer's mix: the rules
// 2.95 -> 2.61 dB, the model 2.95 -> 3.83 at 32 000 output tokens, and at 12 000 it stops midway from
// 19 strips with a reference, paid for nothing.
inline constexpr std::size_t modelStripLimit = 18;

// --- the guards ----------------------------------------------------------------

struct Bounds
{
    static constexpr double cutDb = -6.0;  // an equaliser band, at most this deep
    static constexpr double boostDb = 4.0; // and at most this high
    static constexpr double minQ = 0.3;
    static constexpr double maxQ = 4.0;
    static constexpr double maxRatio = 6.0;
    static constexpr double minAttackMs = 1.0;
    static constexpr double maxMakeupDb = 6.0;
    static constexpr double maxReductionDb = 6.0;          // estimated gain reduction
    static constexpr double sendMaxDb = -10.0;             // a send to the reverb or the echo, never louder
    static constexpr double sendMinDb = -40.0;             // nor so low that it is nothing
    static constexpr double sidechainMinReleaseMs = 50.0;  // a duck shorter than this clicks
    static constexpr double sidechainMaxReleaseMs = 250.0; // longer, and the bass never comes back
    static constexpr double volumeDownDb = -12.0;          // from where the fader is
    static constexpr double volumeUpDb = 6.0;
    static constexpr double floorDb = -60.0; // a fader never goes under: that is muting
    static constexpr double maxPan = 0.8;
    static constexpr double maxCentredPan = 0.1;        // kick, bass, voice stay in the middle
    static constexpr double masterCeilingDb = -1.0;     // dBTP, after the mix, rendered
    static constexpr double masterMaxReductionDb = 4.0; // what the limiter may take off the peaks
    static constexpr double masterMaxGainDb = 12.0;     // the limiter's own bound

    [[nodiscard]] static double highPassLimit(MixRole role); // Hz
    [[nodiscard]] static Value toValue();
};

struct Refusal
{
    TrackId track;
    std::size_t change{0}; // index in the proposal
    std::string why;       // French, for the model and for the screen

    [[nodiscard]] Value toValue() const;
};

// Every change out of bounds, and every sentence whose evidence the measure
// does not hold. An empty list: the proposal may be tried.
[[nodiscard]] std::vector<Refusal> check(const Brief& brief, const Proposal& proposal);

// The proposal without the refused changes.
[[nodiscard]] Proposal without(const Proposal& proposal, const std::vector<Refusal>& refused);

// --- the rules: a mix without a model ------------------------------------------

// The « mix de base »: deterministic, offline, without a key. Levels by role,
// a high-pass where low energy serves nothing, the kick and the bass carved
// apart where they overlap, the voice given room in the chords, compression
// where the crest is far above what the role wants, pans by role. Every
// change cites the measure it comes from.
[[nodiscard]] Proposal baseMix(const Brief& brief);

// --- from a proposal to the bus ------------------------------------------------

// The commands that reach the proposal from the state: existing verbs only,
// identifiers drawn by `newPluginId` and `newInsertId` (the caller's, so the
// bus engenders none). An internal equaliser or compressor already in the
// chain is set, never stacked: « Mixer » twice leaves one equaliser per
// strip. Changes on strips the person did not leave audible are skipped.
//
// As in FL, the effects go on the insert: a
// channel alone on its insert keeps its fader and gets its effects there;
// channels sharing an insert are one strip, the insert's (see briefOf); a
// channel straight to the master that needs an effect is given an insert of
// its own, named after it, in the same commands.
[[nodiscard]] std::vector<std::unique_ptr<Command>> compile(const ProjectState& state,
                                                            const Proposal& proposal,
                                                            const std::function<PluginId()>& newPluginId,
                                                            const std::function<TrackId()>& newInsertId);

// The master's fader, lowered so the rendered master stays under the ceiling.
// Nothing when it already does.
[[nodiscard]] std::optional<double> masterTrim(const ProjectState& state, double renderedTruePeakDb);

} // namespace daw::domain::mix
