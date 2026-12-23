// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "daw/domain/Ids.h"
#include "daw/domain/Result.h"

#include <string>
#include <string_view>
#include <vector>

namespace daw::domain
{

struct PluginInstance;
struct PluginRef;

// The effects the DAW ships, as opposed to the plugins the user installed.
//
// A third-party plugin is opaque: its parameters are whatever the plugin calls
// them, on a 0..1 scale only the plugin can translate. These are not. Their
// parameters are named and bounded here, in the units a mixing engineer reads —
// hertz, decibels, a ratio, milliseconds — because that is what lets a copilot
// write "j'ai creusé la basse de 3 dB à 60 Hz" and mean it, and what lets a
// beginner read the same number on the screen.
//
// They enter the project as a PluginInstance whose ref.format is "internal" and
// whose ref.identifier is one of the constants below: no new verb, the five
// plugin commands carry them as they carry a VST3. What changes is the scale of
// a parameter's value, which the instance's format decides. Nothing of them is a
// blob: their whole state is their parameters, so a project made of them
// replays to the byte.
//
// Sparse like any plugin: a parameter absent from the instance has the default
// written here. The engine projects one onto the effects Tracktion ships; the
// mapping lives in engine/ProjectProjector, the meaning lives here.
struct InternalParameter
{
    std::string_view id;
    std::string_view label; // `tr` says it on the screen
    std::string_view unit;  // "Hz", "dB", ":1", "ms", "Q"
    double minimum{0.0};
    double maximum{1.0};
    double defaultValue{0.0};
};

struct InternalEffect
{
    std::string_view identifier;
    std::string_view name; // what a project holds, in French always; `shownName` is what the screen says
    std::vector<InternalParameter> parameters;

    [[nodiscard]] const InternalParameter* find(std::string_view parameterId) const noexcept;
};

namespace internal
{
inline constexpr std::string_view equaliser = "daw.eq";
inline constexpr std::string_view compressor = "daw.compressor";
inline constexpr std::string_view limiter = "daw.limiter"; // schema 14
inline constexpr std::string_view reverb = "daw.reverb";   // schema 15
inline constexpr std::string_view delay = "daw.delay";     // schema 15

// Equaliser: a high-pass, a low shelf, two bells, a high shelf.
inline constexpr std::string_view highPassFrequency = "hp_freq"; // 20 Hz: off
inline constexpr std::string_view lowFrequency = "low_freq";
inline constexpr std::string_view lowGain = "low_gain";
inline constexpr std::string_view lowQ = "low_q";
inline constexpr std::string_view mid1Frequency = "mid1_freq";
inline constexpr std::string_view mid1Gain = "mid1_gain";
inline constexpr std::string_view mid1Q = "mid1_q";
inline constexpr std::string_view mid2Frequency = "mid2_freq";
inline constexpr std::string_view mid2Gain = "mid2_gain";
inline constexpr std::string_view mid2Q = "mid2_q";
inline constexpr std::string_view highFrequency = "high_freq";
inline constexpr std::string_view highGain = "high_gain";
inline constexpr std::string_view highQ = "high_q";

// The high-pass is off at its lowest frequency: the effect then leaves the
// band below untouched, which is what "no high-pass" means.
inline constexpr double highPassOff = 20.0;

// Compressor.
inline constexpr std::string_view threshold = "threshold_db";
inline constexpr std::string_view ratio = "ratio";
inline constexpr std::string_view attack = "attack_ms";
inline constexpr std::string_view release = "release_ms";
inline constexpr std::string_view makeup = "makeup_db";

// Limiter: a gain in, a ceiling no sample passes. Its release is the compressor's `release_ms`.
inline constexpr std::string_view limiterGain = "gain_db";
inline constexpr std::string_view limiterCeiling = "ceiling_db";

// Reverb and delay: the wet sound alone, for a bus strips send to.
inline constexpr std::string_view reverbDecay = "decay_s";
inline constexpr std::string_view reverbDamping = "damping";
inline constexpr std::string_view reverbPreDelay = "predelay_ms";
inline constexpr std::string_view delayTime = "time_ms";
inline constexpr std::string_view delayFeedback = "feedback_db";
} // namespace internal

// Every internal effect, in a fixed order.
[[nodiscard]] const std::vector<InternalEffect>& internalEffects();

// The effect an identifier names, or nullptr.
[[nodiscard]] const InternalEffect* findInternalEffect(std::string_view identifier) noexcept;

// The instruments Proof ships (schema 17): a sampled instrument the engine plays from a
// folder shipped with Proof. The same format, "internal", and the same verb, plugin.insert; but not an
// effect: it has no parameter, the mixing never tunes it, and no list of effects shows it. It is the first
// plugin of a channel, one per channel, never on an insert nor the master (no note gets there), never with
// a sample (both would play).
struct InternalInstrument
{
    std::string_view identifier;
    std::string_view name;   // French, for the screen, and the name of a channel made for it
    std::string_view folder; // under the shipped instruments, where its manifest and samples are
};

namespace internal
{
inline constexpr std::string_view piano = "daw.piano";
} // namespace internal

// Every internal instrument, in the order of the menu.
[[nodiscard]] const std::vector<InternalInstrument>& internalInstruments();

// The instrument an identifier names, or nullptr.
[[nodiscard]] const InternalInstrument* findInternalInstrument(std::string_view identifier) noexcept;

// Whether an instance is one of them.
[[nodiscard]] bool isInternalInstrument(const PluginInstance& instance) noexcept;

// What the screen calls a plugin: an internal effect in the language of Proof, any other by its own name.
[[nodiscard]] std::string shownName(const PluginRef& ref);

// The piano of Proof as plugin.insert takes it, under an identifier its caller drew: what a channel made
// by Proof to play chords or a melody is given, first in its chain.
[[nodiscard]] PluginInstance pianoInstance(PluginId id);

// The value an internal instance plays with for one of its parameters: the one
// it holds, or the default. Zero for a parameter the effect does not have.
[[nodiscard]] double internalValue(const PluginInstance& instance, std::string_view parameterId);

// A parameter value an internal effect accepts: known identifier, finite, in
// bounds. Said in French when refused, because a copilot reads it.
[[nodiscard]] Result<void>
validateInternalParameter(const InternalEffect& effect, std::string_view parameterId, double value);

// What the equaliser does to a sine at `frequency`, in dB, as the engine plays
// it at `sampleRate`: the same biquads, the same formulas, computed here so the
// screen draws the curve and the mixing rules reason on it without the engine.
// An instance that is not an equaliser, or is bypassed, gives 0.
[[nodiscard]] double
equaliserGainDb(const PluginInstance& instance, double frequency, double sampleRate = 48000.0);

} // namespace daw::domain
