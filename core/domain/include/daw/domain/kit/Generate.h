// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "daw/domain/kit/Replace.h"

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace daw::domain::kit::generated
{

// One-shots made by Proof from a phrase, proposed beside the samples
// in « Remplacer ce son ». Here, what the model
// is asked in its own words, and what it is not: the rest is kit::measure, kit::roleOf and kit::replacements,
// the generated sounds judged as a small library, with no upper bound (Bounds::open, 3.4). Rules alone; the
// same role, words and note give the same phrase.

inline constexpr std::size_t shown = 4; // the sounds one « Générer » or « Encore » looks for (3.3)
inline constexpr std::size_t triesAtMost = 8; // the seeds it tries for them, at most

// Whole seconds only: at 1.5 s the model renders noise. An open hat 2 s, an 808 4 s, the rest 1 s.
[[nodiscard]] int secondsOf(Role role) noexcept;

// Why the model is not asked a word on a role (3.4: only the words it was measured to follow), in French;
// nothing when it follows it.
[[nodiscard]] std::optional<std::string> notFollowed(Word word, Role role);

// The words of `words` the model follows on `role`, in their order, each once.
[[nodiscard]] std::vector<Word> followed(Role role, const std::vector<Word>& words);

// The note of a generated 808, always said (3.7): the current sound's when it has a pitch, else the
// Direction's tonic, else C; « plus grave » and « plus aigu » ask a whole tone away from it.
[[nodiscard]] int noteOf(const Features& current, std::optional<int> tonic) noexcept;
[[nodiscard]] int askedNote(int note, const std::vector<Word>& words) noexcept;

// The words draw `draw` of « Encore » adds to the phrase: none at
// draw 0, then « dark », « bright », « short », « long » and their pairs, in turn; only words the model
// follows on `role` (an 808: « dark » and « bright »), never one `asked` says or contradicts. Judged on the
// asked words only: the added ones vary the sound, they are not asked of it.
[[nodiscard]] std::vector<Word> varied(Role role, const std::vector<Word>& asked, std::size_t draw);
// The phrase the model reads: the role, the words it follows on it, the note of an 808 —
// « 808 bass one shot, dark, tuned to F ». `note` is read for an 808 only.
[[nodiscard]] std::string phrase(Role role, const std::vector<Word>& words, int note);

// What kit::roleOf reads of a generated sound: the role in a sample pack's words (« open hat », « 808 »).
[[nodiscard]] std::string_view nameFor(Role role) noexcept;

// A generated sound kept, and why (3.4): it plays `role` (kit::roleOf on nameFor), an 808 is at the note it
// was asked, and it takes every step of the followed `words` from `current` (kit::replacements,
// Bounds::open). Nothing when one of them fails: such a sound is never shown.
[[nodiscard]] std::optional<std::string> judged(
    const Features& current, Role role, const Features& generated, const std::vector<Word>& words, int note);

} // namespace daw::domain::kit::generated
