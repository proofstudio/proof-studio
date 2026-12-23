// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "daw/domain/kit/Features.h"
#include "daw/domain/project/ProjectState.h"
#include "daw/domain/sample/SampleEdit.h"

#include <functional>
#include <optional>
#include <string>

namespace daw::ui
{

// « Accorder en do avec Proof »: what a
// sample is heard at, and the rule that takes it to a note. The pitch is
// measured on the part of the file kept, before the page's own pitch, so a
// pitch already set never misleads the measure; what it is heard at adds the
// pitch the edit gives it. Pure: the page and the Proof panel say the same.
struct SampleTuning
{
    bool pitched{false};
    int heardClass{-1};     // 0 is C
    double heardCents{0.0}; // from -50 up to, not including, +50
    int targetClass{0};
    double shiftCents{0.0}; // what the proposal adds to what is heard

    // The edit the proposal writes; nothing when there is nothing to propose
    // (no clear pitch, already on the note, or past the page's range).
    std::optional<domain::sample::SampleEdit> proposed;

    // « ré + 12 cents », « pas de hauteur claire : rien à accorder ».
    std::string measured;
    // « −2 demi-tons −12 cents pour do », « déjà en do », or empty.
    std::string said;
};

// « ré + 12 cents », « ré », « la − 8 cents ».
[[nodiscard]] std::string describePitch(int pitchClass, double cents);

// The proposal for a sample measured `measured`, played with `edit` at the
// project's tempo, towards `targetClass`.
[[nodiscard]] SampleTuning tuningOf(const domain::kit::Features& measured,
                                    const domain::sample::SampleEdit& edit,
                                    double projectBpm,
                                    int targetClass);

// The note a sample was tuned to by its page (« Remplacer ce son »): its pitch set, and heard within 5
// cents of a note. Nothing otherwise. `measure` gives the sound as kept (SampleHost::measureKept), asked
// only when its pitch is set.
[[nodiscard]] std::optional<int>
tunedClassOf(const domain::SampleRef& sample,
             const std::function<std::optional<domain::kit::Features>()>& measure,
             double bpm);

// A new sound tuned to that note, as « Remplacer ce son » tunes it: its edit set from zero when it has a
// clear pitch. What was done, in words: « accordé en ré : … », or why not.
std::string
tuneOnto(domain::SampleRef& sample, const domain::kit::Features& measured, double bpm, int tunedClass);

} // namespace daw::ui
