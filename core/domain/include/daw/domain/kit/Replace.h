// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "daw/domain/kit/Choice.h"

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace daw::domain::kit
{

// « Remplacer ce son »:
// another sample of the person's library,
// of the same role, asked for by words the measures can say — rules alone,
// no model. The same sound, the same library and the same words give the same
// proposals.

// What can be asked. Each word moves one measure by a step big enough to be
// heard and small enough to stay near the sound; `alike` asks for no step.
enum class Word
{
    brighter, // the centroid ×1.15 to ×2
    darker,
    shorter, // the length 15 % and 20 ms shorter at least, half at most
    longer,  // 15 % and 20 ms longer at least, double at most
    lower,   // the pitch 1 to 7 semitones; a kick without one, its low peak; else the centroid, said
    higher,
    softer, // 2 to 8 dB of crest less, and no more highs (a saturated sound has little crest too)
    drier,  // the tail 20 % and 20 ms shorter at least, half at most
    alike,  // the nearest on every measure
};

[[nodiscard]] std::string_view nameOf(Word word) noexcept; // « plus clair »…
// « brighter »…: the words of the copilot's sound.words (services/…/copilot/words.py), read back by the
// DAW before its own rules run; nothing for a token that is not one of them.
[[nodiscard]] std::string_view tokenOf(Word word) noexcept;
[[nodiscard]] std::optional<Word> wordFromToken(std::string_view token) noexcept;

// A phrase read by safe words only: what it asks; the words that cannot be
// measured (« sale », « vintage »), refused, never guessed; and what was not
// understood.
struct Reading
{
    std::vector<Word> words;
    std::vector<std::string> refused;
    std::vector<std::string> unknown;
};
[[nodiscard]] Reading read(std::string_view phrase);

struct Proposal
{
    std::string path;
    std::string said; // « 2,1 kHz plus clair · 40 ms plus court »
};

struct Replacement
{
    std::vector<Proposal> proposals; // the nearest first
    std::string said;                // why there is none, when there is none
};

inline constexpr std::size_t mostProposals = 5;

// How far a proposal may go. `near` for the person's samples: each step between the smallest heard and its
// bound (×2 of brightness, half or double the length…), to stay near the sound among samples chosen by hand.
// `open` for the sounds Proof generates: the smallest step only,
// the bound would throw away sounds that do what was asked; with no word at all, every sound of the role is
// kept, said by what it is heard by.
enum class Bounds
{
    near,
    open,
};

// The samples of `library` that play `role` and take every step `words` ask
// from `current` (the sound as it plays), ranked by how near they stay on the
// measures the words do not ask about; a tie goes to the smaller step, then
// to the path. A sample measured as `current` is the sound itself and is not
// proposed. With no role (« Proches » on a sound no word names),
// every sample of `library` counts, whatever its role. A sample
// is proposed only when it is heard apart from each one ranked before it:
// the nearest stay first, the near-doubles go.
[[nodiscard]] Replacement replacements(const Features& current,
                                       std::optional<Role> role,
                                       const std::vector<Sample>& library,
                                       const std::vector<Word>& words,
                                       Bounds bounds = Bounds::near);

// Two sounds heard apart: one of the steps `replacements` measures (the centre of the spectrum ×1.15, the
// length 15 %, the tail 20 %, both 20 ms at least, the crest 2 dB, a semitone when both have a pitch)
// between them, either way.
[[nodiscard]] bool heardApart(const Features& one, const Features& other);

} // namespace daw::domain::kit
