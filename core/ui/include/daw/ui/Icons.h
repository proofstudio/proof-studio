// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "daw/ui/Tokens.h"

#include <juce_gui_basics/juce_gui_basics.h>

namespace daw::ui
{

// What a button draws when a word would be longer than its meaning.
// Glyphs of a font would have been cheaper and wrong: the
// shapes a musician recognises are not characters, and a square typed as
// brackets reads as a mistake before it reads as a stop. One family, « Doux »,
// drawn from the area it is given.
enum class Icon
{
    rewind,
    play,
    stop,
    record,
    metronome,
    undo,
    redo,
    more,
    help, // a question mark in a ring: F1, the page's gestures
    plus,
    fold,   // two chevrons meeting: the chain without the states between effects
    unfold, // two chevrons parting: the chain whole
    detach, // two squares, one out of the other: the piano roll into its own window
    // The canvas's tools, each beside its letter.
    pencil,
    brush,
    scissors,
    select,  // a dashed frame
    rowGrip, // three lines between two chevrons: the height of the roll's rows
    // The navigator's favourites, a sorted column, a menu's chevron.
    star,
    starFilled,
    chevronUp,
    chevronDown,
    // The hand's cursors, with the tools' own.
    grab,
    grabbing,
    resizeAcross,
    resizeUpDown,
    zone,
    // The head of a page: reduce, enlarge, close.
    windowMinimise,
    windowMaximise,
    windowClose,
    microphone, // held, the voice
    check,      // a thing done, under an answer
};

// The icon in its colour, its veil comprised, from an image drawn once.
void paintIcon(juce::Graphics& g, Icon icon, juce::Rectangle<float> area, juce::Colour colour);

// A mouse cursor drawn as the icon: ink on a white halo, seen on any ground, in both themes;
// the hotspot on the icon's grid of 16. Made once per icon.
juce::MouseCursor iconCursor(const Tokens& tokens, Icon icon, juce::Point<float> hotspot);

// A button that draws an icon, its name in a tooltip. Lit (toggled on), it is
// filled with the accent.
class IconButton final : public juce::Button
{
public:
    IconButton(const Tokens& tokens, Icon icon, const juce::String& name);

    void setIcon(Icon icon);
    [[nodiscard]] Icon icon() const noexcept { return icon_; }
    // The icon's colour under the pointer, a token: a page's cross reddens.
    void setHoverColour(const char* token) noexcept { hover_ = token; }

    void paintButton(juce::Graphics& g, bool highlighted, bool down) override;

private:
    const Tokens& tokens_;
    Icon icon_;
    const char* hover_{"color.text.primary"};
};

// A text button that shows an icon: its word stays, for its bubble, for « … » and for whoever looks it
// up by name. `colour` is a token for an icon that has a colour of its own (● in red), or null.
class GlyphButton final : public juce::TextButton
{
public:
    GlyphButton(const Tokens& tokens, Icon icon, const juce::String& word, const char* colour = nullptr);

    void setIcon(Icon icon);
    void paintButton(juce::Graphics& g, bool highlighted, bool down) override;

private:
    const Tokens& tokens_;
    Icon icon_;
    const char* colour_;
};

} // namespace daw::ui
