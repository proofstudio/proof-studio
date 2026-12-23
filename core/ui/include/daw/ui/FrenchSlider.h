// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "daw/domain/Numbers.h"

#include <juce_gui_basics/juce_gui_basics.h>

namespace daw::ui
{

// A slider's value written as the screen writes numbers (« -12,0 dB »), its suffix after it, and
// read back from a comma or a point, up to the first character that is not part of the number
// (« 8:1 » is 8). JUCE writes « -12.0 ».
inline void writeFrench(juce::Slider& slider)
{
    slider.textFromValueFunction = [&slider](double value)
    { return juce::String::fromUTF8(domain::written(value, slider.getNumDecimalPlacesToDisplay()).c_str()); };
    slider.valueFromTextFunction = [](const juce::String& text)
    {
        return text.replaceCharacter(',', '.')
            .initialSectionContainingOnly("0123456789.-+ ")
            .retainCharacters("0123456789.-")
            .getDoubleValue();
    };
    // JUCE writes a slider's text when its value changes: the value it has now is written again.
    slider.updateText();
}

} // namespace daw::ui
