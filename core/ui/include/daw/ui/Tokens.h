// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "daw/ui/model/TokenTable.h"

#include <juce_graphics/juce_graphics.h>

namespace daw::ui
{

// Read-only access to design tokens (core/ui/tokens/tokens.json).
//
// Hygiene rule 1: every visual value (colour, spacing, size, radius, font size)
// comes from here. Paths use dots: "color.surface.base", "space.md".
//
// Read once: the file is flattened into a table of decoded values when it is
// loaded (TokenTable), so a call inside a paint loop is one hash of the path.
class Tokens
{
public:
    // Tokens embedded in the binary at build time, in the theme chosen by
    // useTheme(), or the default one (clair).
    [[nodiscard]] static const Tokens& builtIn();

    // The theme of the whole process: "clair" or "sombre". Read when builtIn()
    // is first called, and only then: a component keeps the colours it was
    // given, so a theme is chosen before the first window and changes at the
    // next launch.
    static void useTheme(const juce::String& name);
    [[nodiscard]] static juce::String theme();

    [[nodiscard]] static Tokens fromJson(const juce::String& json, const juce::String& theme = {});

    // Accepts "#RRGGBB" and "#RRGGBBAA".
    [[nodiscard]] juce::Colour colour(juce::StringRef path) const;
    [[nodiscard]] float number(juce::StringRef path) const;
    [[nodiscard]] int integer(juce::StringRef path) const;

    [[nodiscard]] bool contains(juce::StringRef path) const;

private:
    explicit Tokens(TokenTable table);

    [[nodiscard]] const TokenTable::Entry* find(juce::StringRef path) const;

    TokenTable table_;
};

} // namespace daw::ui
