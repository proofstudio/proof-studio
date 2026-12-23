// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "daw/domain/generation/Constraints.h"
#include "daw/domain/generation/Transform.h"

#include <optional>
#include <string_view>

namespace daw::ui
{

// How the generation window reads what was typed in it: the words, on this machine, and the words
// that ask to rework notes.
struct PromptReader
{
    struct Reading
    {
        domain::generation::Interpretation interpretation;

        // When the zone holds notes: how the prompt asks to rework them.
        // Nothing when it does not say; the window then keeps the rhythm.
        std::optional<domain::generation::Transform> transform;
        // Or to humanize them: the window opens the trial of Ctrl+H on them.
        bool humanize{false};
    };

    // The words that ask to rework notes ("plus sombre") are a transform when
    // the zone holds notes. Over an empty zone there is nothing to rework:
    // they are no constraint, and are said ignored like any other.
    [[nodiscard]] static Reading parse(std::string_view text, bool hasNotes);
};

} // namespace daw::ui
