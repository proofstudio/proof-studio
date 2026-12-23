// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "daw/ui/MenuWindow.h"
#include "daw/ui/Tokens.h"
#include "daw/ui/Typography.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <vector>

namespace daw::ui
{

// The look of the application, in one place.
//
// The direction is Swiss and it is a set of refusals: no gradient, no drop
// shadow, no bevel, no rounded panel. Separation is a one-pixel rule, hierarchy
// is typographic, and colour is rare — the accent fills one thing, play, and
// otherwise marks what the user owns (selection, the value being changed, the
// word of a chosen tab); the live colour marks what is alive (playhead,
// meters), red marks recording and what is missing. A control has no outline:
// at rest a faint fill, chosen a faint tint of the accent with its word
// in the accent, never a filled block: a row of six lit buttons leaves the eye
// nowhere to go. Anything that needs three colours to be
// understood needs a better layout instead.
//
// Nothing here reads a literal: every colour, size and radius is a token path.
// That is not a style rule, it is what lets a second theme exist without
// touching a single component.
class DawLookAndFeel final : public juce::LookAndFeel_V4
{
public:
    explicit DawLookAndFeel(const Tokens& tokens);

    [[nodiscard]] const Typography& typography() const noexcept { return typography_; }
    [[nodiscard]] const Tokens& tokens() const noexcept { return tokens_; }

    // --- fonts
    juce::Font getLabelFont(juce::Label& label) override;
    juce::Font getTextButtonFont(juce::TextButton& button, int buttonHeight) override;
    juce::Font getPopupMenuFont() override;
    juce::Label* createComboBoxTextBox(juce::ComboBox& box) override;
    juce::Font getComboBoxFont(juce::ComboBox& box) override;

    // --- boxes: the house fonts, the title over its message in the
    // secondary text, no icon; dialogs::show lays them out.
    juce::Font getAlertWindowTitleFont() override;
    juce::Font getAlertWindowMessageFont() override;
    juce::Font getAlertWindowFont() override;
    int getAlertWindowButtonHeight() override;
    void drawAlertBox(juce::Graphics& g,
                      juce::AlertWindow& alert,
                      const juce::Rectangle<int>& textArea,
                      juce::TextLayout& textLayout) override;

    // --- controls
    void drawButtonBackground(juce::Graphics& g,
                              juce::Button& button,
                              const juce::Colour& backgroundColour,
                              bool shouldDrawButtonAsHighlighted,
                              bool shouldDrawButtonAsDown) override;

    void drawButtonText(juce::Graphics& g,
                        juce::TextButton& button,
                        bool shouldDrawButtonAsHighlighted,
                        bool shouldDrawButtonAsDown) override;

    void drawToggleButton(juce::Graphics& g,
                          juce::ToggleButton& button,
                          bool shouldDrawButtonAsHighlighted,
                          bool shouldDrawButtonAsDown) override;

    // A chooser darkens under the pointer like a button.
    void drawComboBox(juce::Graphics& g,
                      int width,
                      int height,
                      bool isButtonDown,
                      int buttonX,
                      int buttonY,
                      int buttonW,
                      int buttonH,
                      juce::ComboBox& box) override;

    // Faders are linear: a track row is wide and short, and a rotary knob in a
    // list of forty tracks is a decoration nobody aims at. A groove, the value
    // filled from its zero (from the centre for a pan), a thumb at the value.
    void drawLinearSlider(juce::Graphics& g,
                          int x,
                          int y,
                          int width,
                          int height,
                          float sliderPos,
                          float minSliderPos,
                          float maxSliderPos,
                          juce::Slider::SliderStyle style,
                          juce::Slider& slider) override;

    void drawScrollbar(juce::Graphics& g,
                       juce::ScrollBar& scrollbar,
                       int x,
                       int y,
                       int width,
                       int height,
                       bool isScrollbarVertical,
                       int thumbStartPosition,
                       int thumbSize,
                       bool isMouseOver,
                       bool isMouseDown) override;

    int getDefaultScrollbarWidth() override;

    void drawPopupMenuBackground(juce::Graphics& g, int width, int height) override;
    // A menu window built, placed, not yet shown: its frozen glass (attachMenuGlass).
    void preparePopupMenuWindow(juce::Component& window) override;
    int getPopupMenuBorderSize() override;
    void drawPopupMenuUpDownArrow(juce::Graphics& g, int width, int height, bool isScrollUpArrow) override;

    // Proof's cursors out of the canvas, the set the canvas draws: an edge that
    // resizes, a slider, what is dragged. Everything else keeps the system's.
    juce::MouseCursor getMouseCursorFor(juce::Component& component) override;
    void getIdealPopupMenuItemSize(const juce::String& text,
                                   bool isSeparator,
                                   int standardMenuItemHeight,
                                   int& idealWidth,
                                   int& idealHeight) override;
    void drawPopupMenuItem(juce::Graphics& g,
                           const juce::Rectangle<int>& area,
                           bool isSeparator,
                           bool isActive,
                           bool isHighlighted,
                           bool isTicked,
                           bool hasSubMenu,
                           const juce::String& text,
                           const juce::String& shortcutKeyText,
                           const juce::Drawable* icon,
                           const juce::Colour* textColour) override;

    // A folder's arrow in the text's tertiary: JUCE's is black at 30 %, gone in the dark theme.
    void drawTreeviewPlusMinusBox(juce::Graphics& g,
                                  const juce::Rectangle<float>& area,
                                  juce::Colour backgroundColour,
                                  bool isOpen,
                                  bool isMouseOver) override;

    // A page's edges answer the hand and draw nothing: the page draws its one line itself.
    void drawResizableFrame(juce::Graphics& g, int w, int h, const juce::BorderSize<int>& border) override;

    // --- text fields
    void
    fillTextEditorBackground(juce::Graphics& g, int width, int height, juce::TextEditor& editor) override;
    void drawTextEditorOutline(juce::Graphics& g, int width, int height, juce::TextEditor& editor) override;

    // One look for every field the person types in: the body font, the hint
    // in the tertiary text, the same inner margins. A JUCE field otherwise
    // keeps its own font, larger and in another family.
    void styleField(juce::TextEditor& field, const juce::String& hint) const;

    // The focus ring is drawn, never removed: keyboard is a first-class way to
    // drive this interface, and a control nobody can see the focus of is a
    // control nobody can reach.
    void drawFocusRing(juce::Graphics& g, juce::Rectangle<float> bounds) const;

    // A button with no fill at rest: a window's □ and ×, the title bar's
    // menus. The pointer and the chosen state still show. False makes it a plain button again.
    // A text that names keys, as this machine says them: « Fn+F5 » on a laptop (model/FnKeys.h).
    [[nodiscard]] static juce::String keysSaid(const juce::String& text);

    static void makeGhost(juce::Button& button, bool ghost = true);
    [[nodiscard]] static bool isGhost(const juce::Button& button);

    // The one action of a box, filled with the accent, its word on it.
    static void makePrimary(juce::Button& button, bool primary = true);
    [[nodiscard]] static bool isPrimary(const juce::Button& button);

    // A capsule: a button or a list rounded at its height, on the surface it lies on.
    static void makePill(juce::Component& control, bool pill = true);
    [[nodiscard]] static bool isPill(const juce::Component& control);

    // A toggle drawn as a box to tick with its words after it; any
    // other toggle is a chip, filled or not (M, S, B).
    static void makeCheckbox(juce::Button& button, bool checkbox = true);
    [[nodiscard]] static bool isCheckbox(const juce::Button& button);

private:
    static constexpr const char* ghostProperty = "daw.ghost";
    static constexpr const char* primaryProperty = "daw.primary";
    static constexpr const char* pillProperty = "daw.pill";
    static constexpr const char* checkboxProperty = "daw.checkbox";

    // How lit each control is under the pointer, from 0 to 1: it moves over
    // motion.duration.state instead of jumping. A control is
    // remembered while it is lit or moving, and forgotten once at rest.
    class HoverFade final : private juce::Timer
    {
    public:
        HoverFade(int durationMs, int framesPerSecond);
        // Asks for the next frames of the control while it moves.
        [[nodiscard]] float amount(juce::Component& control, bool over);

    private:
        struct Fade
        {
            juce::Component::SafePointer<juce::Component> control;
            bool over{false};
            float from{0.0f};
            double since{0.0};
        };
        [[nodiscard]] float valueOf(const Fade& fade, double now) const;
        void timerCallback() override;

        double duration_;
        int framesPerSecond_;
        std::vector<Fade> fades_;
    };

    void applyColourScheme();
    void drawCheckbox(juce::Graphics& g, juce::ToggleButton& button, bool highlighted);

    const Tokens& tokens_;
    Typography typography_;
    HoverFade hover_;
    MenuShadowClicks shadowClicks_;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(DawLookAndFeel)
};

} // namespace daw::ui
