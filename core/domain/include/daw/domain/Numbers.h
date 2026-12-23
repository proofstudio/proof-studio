// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include <string>
#include <string_view>

namespace daw::domain
{

// The mark between units and decimals: a comma in French, a point in English.
[[nodiscard]] char decimalMark() noexcept;

// « -3,5 » (“-3.5” in English): a number the way the screen writes it, `decimals` digits after the
// mark, never « -0,0 ».
[[nodiscard]] std::string written(double value, int decimals = 1);

// « nom », “nom” in English: a name inside a sentence.
[[nodiscard]] std::string quoted(std::string_view name);

// « : » and « ; » between two parts of a line, « 25 % »: French puts a space before each, English does not.
[[nodiscard]] std::string colon();
[[nodiscard]] std::string semicolon();
[[nodiscard]] std::string percent(int value);

// « centre », « 25 % G », « 25 % D » : a pan between -1 and 1, the side a mixing desk says.
[[nodiscard]] std::string panWord(double pan);

} // namespace daw::domain
