// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "daw/domain/Result.h"
#include "daw/domain/Value.h"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace daw::domain::sample
{

// How a sample is played where it is used:
// the part kept, its fades, reversed or not, normalized or not, its pitch, and
// its stretch. Carried by a SampleRef, so a sampler channel and an audio clip
// each have theirs. Numbers only: the sound it gives is rendered by the engine
// once and kept beside the project, never in the journal.
//
// The positions are in seconds of the file, the fades in the order they are
// heard (reversed, the fade in is at the end of the part kept in the file).
struct SampleEdit
{
    enum class Stretch : std::uint8_t
    {
        none,
        tempo, // to the project's tempo, from the sample's own (sampleBpm)
        ratio  // its length times ratio
    };

    double startSeconds{0.0};
    double endSeconds{0.0}; // 0: to the end of the file
    double fadeInSeconds{0.0};
    double fadeOutSeconds{0.0};
    bool reverse{false};
    bool normalize{false};
    double pitchCents{0.0};
    Stretch stretch{Stretch::none};
    double ratio{1.0};
    double sampleBpm{120.0};
    // Resample: one playback speed, the pitch follows it (a sampler, a turntable).
    // Otherwise a stretcher keeps the pitch when the length changes, and the length when the pitch does.
    bool resample{true};

    // Nothing that changes the sound: written as no edit at all.
    [[nodiscard]] bool isNeutral() const noexcept;

    // Against the file it plays: the part kept inside it and 5 ms at least,
    // the fades inside the part kept, and each number in its range.
    [[nodiscard]] Result<void> validate(double fileSeconds) const;
    [[nodiscard]] Value toValue() const;
    [[nodiscard]] static Result<SampleEdit> fromValue(const Value& value);

    friend bool operator==(const SampleEdit& lhs, const SampleEdit& rhs) = default;
};

inline constexpr double shortestKeptSeconds = 0.005;
inline constexpr double highestPitchCents = 2400.0;
inline constexpr double lowestRatio = 0.25;
inline constexpr double highestRatio = 4.0;
inline constexpr double lowestSampleBpm = 20.0;
inline constexpr double highestSampleBpm = 999.0;

[[nodiscard]] std::string_view
tokenOf(SampleEdit::Stretch stretch) noexcept; // « none », « tempo », « ratio »

// The part of the file kept, in seconds.
[[nodiscard]] double keptSeconds(const SampleEdit& edit, double fileSeconds) noexcept;

// How much longer it lasts than the part kept, before a resampled pitch: the
// ratio, or the sample's tempo against the project's (114 into 140: 0.814),
// held in the ratio's bounds (999 into 70 would make a sample 14 times longer).
[[nodiscard]] double timeFactor(const SampleEdit& edit, double projectBpm) noexcept;

// The playback speed when resampling (2 is twice as fast, an octave up); 1 when stretching.
[[nodiscard]] double playbackRate(const SampleEdit& edit, double projectBpm) noexcept;

// How long it sounds, and how many cents higher than the file it is heard.
[[nodiscard]] double playedSeconds(const SampleEdit& edit, double fileSeconds, double projectBpm) noexcept;
[[nodiscard]] double heardCents(const SampleEdit& edit, double projectBpm) noexcept;

// The pitch to write for it to be heard `heard` cents higher than the file:
// resampling, the speed of a stretch adds its own.
[[nodiscard]] double pitchCentsFor(const SampleEdit& edit, double heard, double projectBpm) noexcept;

// A tempo said in a name, « sax riddim 114 A# » : 114. A number of 60 to 200
// standing alone (not part of « 808 » or « 01 »), the last one when several.
[[nodiscard]] std::optional<double> bpmInName(std::string_view name);

// The tempo, from 70 to 180, at which a loop of that length makes a whole
// number of bars of four beats (1, 2, 4, 8 or 16), the nearest to the project's.
[[nodiscard]] std::optional<double> bpmFromLength(double seconds, double projectBpm);

// The fewest cents that take a pitch class and its cents to a target class:
// from -600 up to, not including, +600 (a tritone goes down).
[[nodiscard]] double tuningCents(int pitchClass, double cents, int targetClass) noexcept;

// « −2 demi-tons −12 cents », « +5 demi-tons », « 0 » : the page and the Proof panel say a pitch this way.
[[nodiscard]] std::string describeCents(double cents);

} // namespace daw::domain::sample
