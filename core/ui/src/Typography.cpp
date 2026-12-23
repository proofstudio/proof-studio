// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/ui/Typography.h"

#include <DawFontsData.h>

namespace daw::ui
{
namespace
{

juce::Typeface::Ptr load(const char* data, int size)
{
    return juce::Typeface::createSystemTypefaceFor(data, static_cast<std::size_t>(size));
}

} // namespace

Typography::Typography(const Tokens& tokens)
    : tokens_(tokens)
    , sansRegular_(load(DawFontsData::HostGroteskRegular_ttf, DawFontsData::HostGroteskRegular_ttfSize))
    , sansSemiBold_(load(DawFontsData::HostGroteskSemiBold_ttf, DawFontsData::HostGroteskSemiBold_ttfSize))
    , monoRegular_(load(DawFontsData::JetBrainsMonoRegular_ttf, DawFontsData::JetBrainsMonoRegular_ttfSize))
    , monoMedium_(load(DawFontsData::JetBrainsMonoMedium_ttf, DawFontsData::JetBrainsMonoMedium_ttfSize))
{
}

juce::Font Typography::build(const juce::Typeface::Ptr& typeface,
                             juce::StringRef sizePath,
                             juce::StringRef trackingPath) const
{
    juce::Font font{juce::FontOptions{typeface}.withHeight(tokens_.number(sizePath))};
    font.setExtraKerningFactor(tokens_.number(trackingPath));
    return font;
}

const juce::Typeface::Ptr& Typography::sansFor(juce::StringRef weightPath) const
{
    return tokens_.number(weightPath) >= tokens_.number("font.weight.semibold") ? sansSemiBold_
                                                                                : sansRegular_;
}

const juce::Typeface::Ptr& Typography::monoFor(juce::StringRef weightPath) const
{
    // JetBrains Mono has no semibold here: its medium face stands for it.
    return tokens_.number(weightPath) >= tokens_.number("font.weight.semibold") ? monoMedium_ : monoRegular_;
}

juce::Font Typography::sans(juce::StringRef sizePath, juce::StringRef weightPath) const
{
    return build(sansFor(weightPath), sizePath, "font.tracking.normal");
}

juce::Font Typography::mono(juce::StringRef sizePath, juce::StringRef weightPath) const
{
    // Values are read, not skimmed: the mono face keeps its own spacing.
    return build(monoFor(weightPath), sizePath, "font.tracking.zero");
}

juce::Font Typography::caps(juce::StringRef sizePath) const
{
    return build(sansSemiBold_, sizePath, "font.tracking.caps");
}

juce::String Typography::capitals(const juce::String& text)
{
    juce::String upper;
    for (auto at = text.getCharPointer(); !at.isEmpty();)
    {
        auto c = at.getAndAdvance();
        if (c >= 0xE0 && c <= 0xFE && c != 0xF7) // à to þ, not ÷
            c -= 0x20;
        else if (c == 0x153) // œ
            c = 0x152;
        else if (c == 0xFF) // ÿ
            c = 0x178;
        else
            c = juce::CharacterFunctions::toUpperCase(c);
        upper += juce::String::charToString(c);
    }
    return upper;
}

} // namespace daw::ui
