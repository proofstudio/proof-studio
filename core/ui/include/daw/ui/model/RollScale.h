// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "daw/domain/generation/Constraints.h"

#include <optional>
#include <string>
#include <vector>

namespace daw::ui::rollScale
{

// The scale the unfolded piano roll lights. A matter
// of the screen and of this machine, never of the project: the project's key is
// the Direction's, and a scale tried by hand in the roll is a tool of
// composition, not a fact of the song.
struct Choice
{
    enum class Kind
    {
        direction, // the Direction's key, when it has one: the default
        none,      // nothing is lit
        custom     // a tonic and a mode chosen in the roll
    };
    Kind kind{Kind::direction};
    domain::generation::Key key{};
};

// What is kept in the machine's settings, and read back at launch. A text that
// is not a choice is the default: a setting nobody can read never lights the
// wrong scale.
[[nodiscard]] std::string toText(const Choice& choice);
[[nodiscard]] Choice fromText(const std::string& text);

// The scale to light: the Direction's one, nothing, or the chosen one.
[[nodiscard]] std::optional<domain::generation::Key>
effective(const Choice& choice, const std::optional<domain::generation::Key>& direction);

// The twenty-four scales of the menu: the twelve majors, then the twelve
// minors, from do.
[[nodiscard]] const std::vector<domain::generation::Key>& customKeys();

// « do », « do# », « ré »...: a pitch class, read modulo twelve.
[[nodiscard]] std::string noteName(int pitchClass);
// « la mineur », « do majeur ».
[[nodiscard]] std::string keyLabel(const domain::generation::Key& key);

// Whether a pitch is the scale's tonic, in any octave.
[[nodiscard]] bool isTonic(int pitch, const domain::generation::Key& key) noexcept;

} // namespace daw::ui::rollScale
