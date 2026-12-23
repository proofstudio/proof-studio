// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/ui/DawLookAndFeel.h"

#include "daw/ui/FrameTicker.h"
#include "daw/ui/Glass.h"
#include "daw/ui/Icons.h"
#include "daw/ui/model/FnKeys.h"

#include <algorithm>

namespace daw::ui
{

DawLookAndFeel::DawLookAndFeel(const Tokens& tokens)
    : tokens_(tokens)
    , typography_(tokens)
    , hover_(tokens.integer("motion.duration.state"), tokens.integer("motion.fluid.framesPerSecond"))
    , shadowClicks_(tokens.integer("metric.menu.shadow"))
{
    applyColourScheme();
}

void DawLookAndFeel::applyColourScheme()
{
    const auto base = tokens_.colour("color.surface.base");
    const auto panel = tokens_.colour("color.surface.panel");
    const auto raised = tokens_.colour("color.surface.raised");
    const auto text = tokens_.colour("color.text.primary");
    const auto secondary = tokens_.colour("color.text.secondary");
    const auto disabled = tokens_.colour("color.text.disabled");
    const auto hairline = tokens_.colour("color.border.hairline");
    const auto accent = tokens_.colour("color.accent.primary");

    // Every JUCE widget starts from the theme: one this class does not draw
    // (a combo box, a dialog, a progress bar) would otherwise keep JUCE's own
    // dark grey, a black block in the light theme.
    setColourScheme(
        {base, panel, raised, hairline, text, accent, text, tokens_.colour("color.state.selected"), text});

    setColour(juce::ResizableWindow::backgroundColourId, base);
    setColour(juce::DocumentWindow::backgroundColourId, base);

    setColour(juce::Label::textColourId, text);
    setColour(juce::Label::backgroundColourId, juce::Colour{});
    setColour(juce::Label::outlineColourId, juce::Colour{});

    setColour(juce::TextButton::buttonColourId, panel);
    setColour(juce::TextButton::buttonOnColourId, accent);
    setColour(juce::TextButton::textColourOffId, secondary);
    setColour(juce::TextButton::textColourOnId, text);

    setColour(juce::ToggleButton::textColourId, secondary);
    setColour(juce::ToggleButton::tickColourId, accent);
    setColour(juce::ToggleButton::tickDisabledColourId, disabled);

    setColour(juce::Slider::backgroundColourId, tokens_.colour("color.border.strong"));
    setColour(juce::Slider::trackColourId, secondary);
    setColour(juce::Slider::thumbColourId, accent);

    setColour(juce::ScrollBar::backgroundColourId, panel);
    setColour(juce::ScrollBar::thumbColourId, tokens_.colour("color.border.strong"));

    // Transparent, so that JUCE gives the menu a window that is not opaque: its corners and its shadow are
    // drawn by drawPopupMenuBackground (Nocturne, radius.lg).
    setColour(juce::PopupMenu::backgroundColourId, raised.withAlpha(0.0f));
    setColour(juce::PopupMenu::textColourId, text);
    setColour(juce::PopupMenu::highlightedBackgroundColourId, tokens_.colour("color.state.selected"));
    setColour(juce::PopupMenu::highlightedTextColourId, text);
    setColour(juce::PopupMenu::headerTextColourId, tokens_.colour("color.text.tertiary"));

    setColour(juce::TextEditor::backgroundColourId, tokens_.colour("color.surface.sunken"));
    setColour(juce::TextEditor::textColourId, text);
    // A field's or a list's only edge holds 3:1 on its surface.
    setColour(juce::TextEditor::outlineColourId, tokens_.colour("color.border.control"));
    setColour(juce::TextEditor::focusedOutlineColourId, accent);
    setColour(juce::TextEditor::highlightColourId, tokens_.colour("color.state.selected"));

    setColour(juce::CaretComponent::caretColourId, text);

    // A chooser is a control like a button: a faint fill, no outline.
    setColour(juce::ComboBox::backgroundColourId, tokens_.colour("color.control.rest"));
    setColour(juce::ComboBox::textColourId, text);
    setColour(juce::ComboBox::outlineColourId, juce::Colour{});
    setColour(juce::ComboBox::focusedOutlineColourId, accent);
    setColour(juce::ComboBox::arrowColourId, secondary);
    setColour(juce::ComboBox::buttonColourId, raised);

    setColour(juce::Slider::textBoxTextColourId, text);
    setColour(juce::Slider::textBoxBackgroundColourId, juce::Colour{});
    setColour(juce::Slider::textBoxOutlineColourId, juce::Colour{});
    setColour(juce::Slider::textBoxHighlightColourId, tokens_.colour("color.state.selected"));

    setColour(juce::AlertWindow::backgroundColourId, raised);
    setColour(juce::AlertWindow::textColourId, secondary); // the names of its fields; the title, drawAlertBox
    setColour(juce::AlertWindow::outlineColourId, hairline);

    setColour(juce::ProgressBar::backgroundColourId, tokens_.colour("color.surface.sunken"));
    // A fill, so `accent.fill`: `accent` is the ink of the light theme, a black rectangle here.
    setColour(juce::ProgressBar::foregroundColourId, tokens_.colour("color.accent.fill"));

    setColour(juce::ListBox::backgroundColourId, panel);
    setColour(juce::ListBox::textColourId, text);
    setColour(juce::ListBox::outlineColourId, tokens_.colour("color.border.control"));

    setColour(juce::TooltipWindow::backgroundColourId, raised);
    setColour(juce::TooltipWindow::textColourId, text);
    setColour(juce::TooltipWindow::outlineColourId, hairline);
}

juce::Font DawLookAndFeel::getLabelFont(juce::Label& label)
{
    juce::ignoreUnused(label);
    return typography_.sans("font.size.body", "font.weight.regular");
}

juce::Font DawLookAndFeel::getTextButtonFont(juce::TextButton& button, int buttonHeight)
{
    juce::ignoreUnused(button, buttonHeight);
    return typography_.sans("font.size.caption", "font.weight.semibold");
}

juce::Font DawLookAndFeel::getPopupMenuFont()
{
    return typography_.sans("font.size.body", "font.weight.regular");
}

juce::Label* DawLookAndFeel::createComboBoxTextBox(juce::ComboBox& box)
{
    // The box takes the pointer itself, its label lets it through: entering or leaving over
    // the text then repaints the box, whose hover fades in and out. No chooser of
    // Proof is editable.
    auto* label = juce::LookAndFeel_V4::createComboBoxTextBox(box);
    label->setInterceptsMouseClicks(false, false);
    return label;
}

juce::Font DawLookAndFeel::getComboBoxFont(juce::ComboBox& box)
{
    juce::ignoreUnused(box);
    return typography_.sans("font.size.caption", "font.weight.regular");
}

juce::Font DawLookAndFeel::getAlertWindowTitleFont()
{
    return typography_.sans("font.size.title", "font.weight.semibold");
}

juce::Font DawLookAndFeel::getAlertWindowMessageFont()
{
    return typography_.sans("font.size.body", "font.weight.regular");
}

juce::Font DawLookAndFeel::getAlertWindowFont()
{
    return typography_.sans("font.size.caption", "font.weight.regular");
}

int DawLookAndFeel::getAlertWindowButtonHeight()
{
    return tokens_.integer("metric.dialog.buttonHeight");
}

void DawLookAndFeel::drawAlertBox(juce::Graphics& g,
                                  juce::AlertWindow& alert,
                                  const juce::Rectangle<int>& textArea,
                                  juce::TextLayout& textLayout)
{
    juce::ignoreUnused(textArea);
    // A box shown by dialogs::show carries its frozen glass; any other keeps its plain frame.
    if (const auto* holder = GlassHolder::of(alert); holder != nullptr)
    {
        holder->glass.paint(g, tokens_);
    }
    else
    {
        g.fillAll(alert.findColour(juce::AlertWindow::backgroundColourId));
        g.setColour(alert.findColour(juce::AlertWindow::outlineColourId));
        g.drawRect(alert.getLocalBounds(), tokens_.integer("stroke.hairline"));
    }

    // The title in the primary text, the message under it in the secondary,
    // like the field names AlertWindow writes in that colour.
    const auto titleHeight = getAlertWindowTitleFont().getHeight();
    for (int index = 0; index < textLayout.getNumLines(); ++index)
        for (auto* run : textLayout.getLine(index).runs)
            run->colour = tokens_.colour(run->font.getHeight() >= titleHeight ? "color.text.primary"
                                                                              : "color.text.secondary");

    // Where JUCE's own box draws it: AlertWindow laid its fields out under it.
    const auto bounds = alert.getLocalBounds().reduced(tokens_.integer("stroke.hairline"));
    textLayout.draw(g, bounds.withTop(30).withTrimmedBottom(getAlertWindowButtonHeight() + 20).toFloat());
}

void DawLookAndFeel::drawButtonBackground(juce::Graphics& g,
                                          juce::Button& button,
                                          const juce::Colour& backgroundColour,
                                          bool shouldDrawButtonAsHighlighted,
                                          bool shouldDrawButtonAsDown)
{
    const auto bounds = button.getLocalBounds().toFloat().reduced(tokens_.number("stroke.hairline") * 0.5f);
    const auto radius = isPill(button) ? bounds.getHeight() * 0.5f : tokens_.number("radius.md");
    const bool on = button.getToggleState();

    // No outline: a control at rest is a
    // faint fill, the pointer darkens it. A chosen one is tinted with the
    // accent, its word in the accent (drawButtonText). Only a button given a
    // colour of its own (recording, in red) is filled with it.
    if (on && button.isColourSpecified(juce::TextButton::buttonOnColourId))
    {
        g.setColour(backgroundColour);
        g.fillRoundedRectangle(bounds, radius);
        return;
    }

    // A ghost (a window's buttons, the title bar's menus) has no fill at rest;
    // a box's action is filled with the accent.
    const auto primary = isPrimary(button) && button.isEnabled();
    if (on || !isGhost(button))
    {
        g.setColour(tokens_.colour(primary ? "color.accent.fill"
                                   : on    ? "color.state.selected"
                                           : "color.control.rest"));
        g.fillRoundedRectangle(bounds, radius);
    }
    // The press shows at once, the pointer fades in.
    const auto lit = hover_.amount(button, shouldDrawButtonAsHighlighted && button.isEnabled());
    if (shouldDrawButtonAsDown || lit > 0.0f)
    {
        g.setColour(shouldDrawButtonAsDown ? tokens_.colour("color.state.pressed")
                                           : tokens_.colour("color.state.hover").withMultipliedAlpha(lit));
        g.fillRoundedRectangle(bounds, radius);
    }

    if (button.hasKeyboardFocus(false))
        drawFocusRing(g, bounds);
}

void DawLookAndFeel::drawButtonText(juce::Graphics& g,
                                    juce::TextButton& button,
                                    bool shouldDrawButtonAsHighlighted,
                                    bool shouldDrawButtonAsDown)
{
    juce::ignoreUnused(shouldDrawButtonAsDown);

    const auto colourId =
        button.getToggleState() ? juce::TextButton::textColourOnId : juce::TextButton::textColourOffId;
    auto colour = button.findColour(colourId);
    // A chosen word in the accent, unless the button was given a colour of its own.
    if (button.getToggleState() && !button.isColourSpecified(juce::TextButton::buttonOnColourId))
        colour = tokens_.colour("color.accent.text");

    if (!button.isEnabled())
        colour = tokens_.colour("color.text.disabled");
    else if (isPrimary(button))
        colour = tokens_.colour("color.accent.onFill");
    else if (shouldDrawButtonAsHighlighted && !button.getToggleState())
        colour = tokens_.colour("color.text.primary");

    g.setColour(colour);
    g.setFont(getTextButtonFont(button, button.getHeight()));
    g.drawText(button.getButtonText(),
               button.getLocalBounds().reduced(tokens_.integer("space.sm"), 0),
               juce::Justification::centred,
               false);
}

void DawLookAndFeel::drawToggleButton(juce::Graphics& g,
                                      juce::ToggleButton& button,
                                      bool shouldDrawButtonAsHighlighted,
                                      bool shouldDrawButtonAsDown)
{
    juce::ignoreUnused(shouldDrawButtonAsDown);

    if (isCheckbox(button))
    {
        drawCheckbox(g, button, shouldDrawButtonAsHighlighted);
        return;
    }

    const auto box =
        button.getLocalBounds()
            .toFloat()
            .withWidth(tokens_.number("metric.track.chipWidth"))
            .withHeight(tokens_.number("metric.track.chipHeight"))
            .withY((static_cast<float>(button.getHeight()) - tokens_.number("metric.track.chipHeight")) *
                   0.5f)
            .reduced(tokens_.number("stroke.hairline") * 0.5f);

    const auto radius = tokens_.number("radius.sm");

    // A switch reads as filled or not filled. No tick, no cross: at eleven
    // pixels a glyph is noise, and the state has to be legible out of the
    // corner of the eye while the user is listening rather than looking.
    if (button.getToggleState())
    {
        g.setColour(tokens_.colour("color.accent.primary"));
        g.fillRoundedRectangle(box, radius);
    }
    else
    {
        if (shouldDrawButtonAsHighlighted)
        {
            g.setColour(tokens_.colour("color.state.hover"));
            g.fillRoundedRectangle(box, radius);
        }

        g.setColour(tokens_.colour("color.border.control"));
        g.drawRoundedRectangle(box, radius, tokens_.number("stroke.hairline"));
    }

    g.setColour(button.getToggleState() ? tokens_.colour("color.accent.onPrimary")
                                        : tokens_.colour("color.text.disabled"));
    g.setFont(typography_.sans("font.size.caption", "font.weight.semibold"));
    g.drawText(button.getButtonText(), box, juce::Justification::centred, false);

    if (button.hasKeyboardFocus(false))
        drawFocusRing(g, box);
}

void DawLookAndFeel::drawCheckbox(juce::Graphics& g, juce::ToggleButton& button, bool highlighted)
{
    const auto size = tokens_.number("metric.checkbox.box");
    const auto line = tokens_.number("stroke.hairline");
    const auto radius = tokens_.number("radius.sm");
    const auto area = button.getLocalBounds().toFloat();
    const auto box =
        juce::Rectangle<float>{size, size}.withCentre({area.getX() + line + size * 0.5f, area.getCentreY()});
    const auto enabled = button.isEnabled();

    // Ticked, a box of the accent with the tick on it; not, an outline at 3:1
    // that the pointer darkens.
    if (button.getToggleState())
    {
        g.setColour(tokens_.colour(enabled ? "color.accent.primary" : "color.text.disabled"));
        g.fillRoundedRectangle(box, radius);
        const auto tick = getTickShape(size);
        g.setColour(tokens_.colour("color.accent.onPrimary"));
        g.fillPath(tick, tick.getTransformToScaleToFit(box.reduced(tokens_.number("space.xs")), true));
    }
    else
    {
        g.setColour(tokens_.colour(!enabled      ? "color.text.disabled"
                                   : highlighted ? "color.text.primary"
                                                 : "color.text.tertiary"));
        g.drawRoundedRectangle(box.reduced(line * 0.5f), radius, line);
    }

    g.setColour(tokens_.colour(enabled ? "color.text.primary" : "color.text.disabled"));
    g.setFont(typography_.sans("font.size.body", "font.weight.regular"));
    g.drawText(button.getButtonText(),
               area.withLeft(box.getRight() + tokens_.number("space.sm")),
               juce::Justification::centredLeft,
               true);

    if (button.hasKeyboardFocus(false))
        drawFocusRing(g, box.expanded(tokens_.number("space.xxs")));
}

void DawLookAndFeel::drawComboBox(juce::Graphics& g,
                                  int width,
                                  int height,
                                  bool isButtonDown,
                                  int buttonX,
                                  int buttonY,
                                  int buttonW,
                                  int buttonH,
                                  juce::ComboBox& box)
{
    const juce::Rectangle<float> whole{static_cast<float>(width), static_cast<float>(height)};
    const auto pill = isPill(box);
    const auto corner = pill ? whole.getHeight() * 0.5f : tokens_.number("radius.md");
    if (pill)
    {
        g.setColour(tokens_.colour("color.surface.sunken"));
        g.fillRoundedRectangle(whole, corner);
        const auto arrow =
            juce::Rectangle<int>{buttonX, buttonY, buttonW, buttonH}.toFloat().withSizeKeepingCentre(
                tokens_.number("space.sm"), tokens_.number("space.xs"));
        juce::Path chevron;
        chevron.startNewSubPath(arrow.getTopLeft());
        chevron.lineTo(arrow.getCentreX(), arrow.getBottom());
        chevron.lineTo(arrow.getTopRight());
        g.setColour(tokens_.colour("color.text.tertiary"));
        g.strokePath(chevron,
                     juce::PathStrokeType{tokens_.number("stroke.hairline") * 1.5f,
                                          juce::PathStrokeType::curved,
                                          juce::PathStrokeType::rounded});
    }
    else
    {
        LookAndFeel_V4::drawComboBox(g, width, height, isButtonDown, buttonX, buttonY, buttonW, buttonH, box);
    }

    const auto lit = hover_.amount(box, box.isEnabled() && box.isMouseOver(true));
    if (!isButtonDown && lit <= 0.0f)
        return;
    g.setColour(isButtonDown ? tokens_.colour("color.state.pressed")
                             : tokens_.colour("color.state.hover").withMultipliedAlpha(lit));
    g.fillRoundedRectangle(whole, corner);
}

void DawLookAndFeel::drawLinearSlider(juce::Graphics& g,
                                      int x,
                                      int y,
                                      int width,
                                      int height,
                                      float sliderPos,
                                      float minSliderPos,
                                      float maxSliderPos,
                                      juce::Slider::SliderStyle style,
                                      juce::Slider& slider)
{
    juce::ignoreUnused(minSliderPos, maxSliderPos);

    const auto thickness = tokens_.number("metric.track.faderHeight");
    const auto radius = tokens_.number("radius.sm");

    // A bar with its value written on it: the whole height is the field, the
    // value a tint behind the text. A thin groove there ran through the middle
    // of the digits and read as struck out.
    if (style == juce::Slider::LinearBar || style == juce::Slider::LinearBarVertical)
    {
        const auto box = juce::Rectangle<int>{x, y, width, height}.toFloat().reduced(
            tokens_.number("stroke.hairline") * 0.5f);
        g.setColour(tokens_.colour("color.surface.sunken"));
        g.fillRoundedRectangle(box, radius);
        g.setColour(tokens_.colour("color.state.selected"));
        g.fillRoundedRectangle(
            style == juce::Slider::LinearBar ? box.withRight(sliderPos) : box.withTop(sliderPos), radius);
        g.setColour(
            tokens_.colour(slider.isMouseOverOrDragging() ? "color.text.secondary" : "color.border.control"));
        g.drawRoundedRectangle(box, radius, tokens_.number("stroke.hairline"));
        if (slider.hasKeyboardFocus(false))
            drawFocusRing(g, box);
        return;
    }

    const auto area = juce::Rectangle<int>{x, y, width, height}.toFloat();
    const auto vertical = slider.isVertical();
    const auto groove = vertical ? area.withSizeKeepingCentre(thickness, area.getHeight())
                                 : area.withSizeKeepingCentre(area.getWidth(), thickness);
    g.setColour(slider.findColour(juce::Slider::backgroundColourId));
    g.fillRoundedRectangle(groove, radius);

    // The value fills from its zero: from the centre for a pan, from the start
    // otherwise. A vertical fader fills from the bottom (it was drawn across
    // its middle, as if it were horizontal). A volume, -100 to +6 dB, is not a
    // pan: only a range as wide on each side of its zero fills from it.
    const auto bipolar = slider.getMinimum() < 0.0 && slider.getMinimum() == -slider.getMaximum();
    const auto zero = slider.getPositionOfValue(bipolar ? 0.0 : slider.getMinimum());
    const auto from = std::min(zero, sliderPos);
    const auto to = std::max(zero, sliderPos);
    const auto enabled = slider.isEnabled();
    g.setColour(enabled ? slider.findColour(juce::Slider::trackColourId)
                        : tokens_.colour("color.text.disabled"));
    g.fillRoundedRectangle(
        vertical ? groove.withTop(from).withBottom(to) : groove.withLeft(from).withRight(to), radius);

    // The thumb says where the value is; under the hand its edge is the accent.
    const auto size = tokens_.number("metric.slider.thumb");
    const auto thumb = juce::Rectangle<float>{size, size}.withCentre(
        vertical ? juce::Point<float>{groove.getCentreX(), sliderPos}
                 : juce::Point<float>{sliderPos, groove.getCentreY()});
    const auto active = enabled && slider.isMouseOverOrDragging();
    g.setColour(tokens_.colour("color.surface.raised"));
    g.fillEllipse(thumb);
    g.setColour(tokens_.colour(!enabled ? "color.text.disabled"
                               : active ? "color.accent.primary"
                                        : "color.text.tertiary"));
    g.drawEllipse(thumb.reduced(tokens_.number("stroke.hairline") * 0.5f),
                  tokens_.number(active ? "stroke.focus" : "stroke.hairline"));

    if (slider.hasKeyboardFocus(false))
        drawFocusRing(g, thumb.expanded(tokens_.number("space.xxs")));
}

void DawLookAndFeel::drawScrollbar(juce::Graphics& g,
                                   juce::ScrollBar& scrollbar,
                                   int x,
                                   int y,
                                   int width,
                                   int height,
                                   bool isScrollbarVertical,
                                   int thumbStartPosition,
                                   int thumbSize,
                                   bool isMouseOver,
                                   bool isMouseDown)
{
    juce::ignoreUnused(scrollbar);

    g.setColour(tokens_.colour("color.surface.panel"));
    g.fillRect(x, y, width, height);

    if (thumbSize <= 0)
        return;

    const auto inset = tokens_.integer("space.xs");
    const auto thumb =
        isScrollbarVertical
            ? juce::Rectangle<int>{x + inset, thumbStartPosition, width - inset * 2, thumbSize}
            : juce::Rectangle<int>{thumbStartPosition, y + inset, thumbSize, height - inset * 2};

    if (isMouseDown)
        g.setColour(tokens_.colour("color.text.tertiary"));
    else if (isMouseOver)
        g.setColour(tokens_.colour("color.border.strong").brighter());
    else
        g.setColour(tokens_.colour("color.border.strong"));

    g.fillRoundedRectangle(thumb.toFloat(), tokens_.number("radius.sm"));
}

int DawLookAndFeel::getDefaultScrollbarWidth()
{
    return tokens_.integer("metric.scrollbar.thickness");
}

void DawLookAndFeel::drawPopupMenuBackground(juce::Graphics& g, int width, int height)
{
    // The island, its shadow and its glass are the menu's MenuGlass (attachMenuGlass), which swells
    // with the items. Here only the floor: not quite transparent, since Windows passes a click on a
    // transparent pixel to the window behind, where the menu took it as its own; here it reaches the menu
    // window, and ShadowClicks closes the menus.
    juce::ignoreUnused(width, height);
    g.fillAll(tokens_.colour("color.shadow.floor"));
}

void DawLookAndFeel::preparePopupMenuWindow(juce::Component& window)
{
    attachMenuGlass(window, tokens_);
}

juce::String DawLookAndFeel::keysSaid(const juce::String& text)
{
    return fnkeys::battery() ? juce::String::fromUTF8(fnkeys::withFn(text.toStdString()).c_str()) : text;
}

int DawLookAndFeel::getPopupMenuBorderSize()
{
    return tokens_.integer("metric.menu.shadow") + tokens_.integer("space.xxs");
}

juce::MouseCursor DawLookAndFeel::getMouseCursorFor(juce::Component& component)
{
    using Kind = juce::MouseCursor::StandardCursorType;
    auto cursor = LookAndFeel_V4::getMouseCursorFor(component);
    if (cursor == Kind::NormalCursor)
        if (const auto* slider = dynamic_cast<const juce::Slider*>(&component); slider != nullptr)
            cursor = slider->isHorizontal() ? Kind::LeftRightResizeCursor : Kind::UpDownResizeCursor;

    // The hotspots of the canvas's (CanvasPanel::handCursor).
    if (cursor == Kind::LeftRightResizeCursor || cursor == Kind::LeftEdgeResizeCursor ||
        cursor == Kind::RightEdgeResizeCursor)
        return iconCursor(tokens_, Icon::resizeAcross, {8.0f, 8.0f});
    if (cursor == Kind::UpDownResizeCursor || cursor == Kind::TopEdgeResizeCursor ||
        cursor == Kind::BottomEdgeResizeCursor)
        return iconCursor(tokens_, Icon::resizeUpDown, {8.0f, 8.0f});
    if (cursor == Kind::DraggingHandCursor)
        return iconCursor(tokens_, Icon::grab, {8.4f, 8.0f});
    return cursor;
}

void DawLookAndFeel::drawPopupMenuUpDownArrow(juce::Graphics& g, int width, int height, bool isScrollUpArrow)
{
    // JUCE fades the arrow's band from the menu's background colour, transparent here (it lets the island's
    // corners and shadow be drawn): the items showed through. The island's own colour, inside its edges.
    const auto raised = tokens_.colour("color.surface.raised");
    const auto margin = static_cast<float>(tokens_.integer("metric.menu.shadow"));
    const auto band =
        juce::Rectangle<float>(0.0f, 0.0f, static_cast<float>(width), static_cast<float>(height))
            .withTrimmedLeft(margin)
            .withTrimmedRight(margin);
    const auto middle = static_cast<float>(height) * 0.5f;
    g.setGradientFill(juce::ColourGradient(raised,
                                           0.0f,
                                           middle,
                                           raised.withAlpha(0.0f),
                                           0.0f,
                                           isScrollUpArrow ? static_cast<float>(height) : 0.0f,
                                           false));
    g.fillRect(band);

    const auto half = static_cast<float>(width) * 0.5f;
    const auto arrow = static_cast<float>(height) * 0.3f;
    const auto from = static_cast<float>(height) * (isScrollUpArrow ? 0.6f : 0.3f);
    const auto to = static_cast<float>(height) * (isScrollUpArrow ? 0.3f : 0.6f);
    juce::Path p;
    p.addTriangle(half - arrow, from, half + arrow, from, half, to);
    g.setColour(tokens_.colour("color.text.tertiary"));
    g.fillPath(p);
}

void DawLookAndFeel::getIdealPopupMenuItemSize(
    const juce::String& text, bool isSeparator, int standardMenuItemHeight, int& idealWidth, int& idealHeight)
{
    juce::ignoreUnused(standardMenuItemHeight);
    if (isSeparator)
    {
        idealWidth = tokens_.integer("metric.row.medium");
        idealHeight = tokens_.integer("space.sm");
        return;
    }
    // JUCE hands the text and its keys as one string, three spaces apart (« Ouvrir...   Ctrl+O »): each is
    // measured in the font drawPopupMenuItem paints it in, the keys in mono caption.
    const auto apart = text.lastIndexOf("   ");
    const auto label = apart < 0 ? text : text.substring(0, apart);
    const auto keys = apart < 0 ? juce::String{} : keysSaid(text.substring(apart).trim());
    const auto gutter =
        tokens_.integer("space.md") + tokens_.integer("space.lg") + tokens_.integer("space.xs");
    idealWidth = juce::GlyphArrangement::getStringWidthInt(getPopupMenuFont(), label) +
                 (keys.isEmpty() ? 0
                                 : juce::GlyphArrangement::getStringWidthInt(
                                       typography_.sans("font.size.caption", "font.weight.regular"), keys)) +
                 gutter + tokens_.integer("space.lg") + tokens_.integer("space.md") +
                 2 * getPopupMenuBorderSize();
    idealHeight = tokens_.integer("metric.row.medium");
}

void DawLookAndFeel::drawPopupMenuItem(juce::Graphics& g,
                                       const juce::Rectangle<int>& area,
                                       bool isSeparator,
                                       bool isActive,
                                       bool isHighlighted,
                                       bool isTicked,
                                       bool hasSubMenu,
                                       const juce::String& text,
                                       const juce::String& shortcutKeyText,
                                       const juce::Drawable* icon,
                                       const juce::Colour* textColour)
{
    // Proof's own row: a row of metric.row.medium, the text in body, the keys in mono caption
    // at the right, the tick and the arrow in the text's colours. JUCE's drew its own sizes.
    const auto side = tokens_.integer("space.md");
    // JUCE keeps the border free above and below the items only: a row spans the window, the shadow's
    // margin included. Seen on the first capture: the lit row wider than the island, the keys on its edge.
    const auto inside = area.reduced(getPopupMenuBorderSize(), 0);
    if (isSeparator)
    {
        g.setColour(tokens_.colour("color.border.hairline"));
        g.fillRect(inside.reduced(side, 0).withSizeKeepingCentre(
            inside.getWidth() - 2 * side, juce::roundToInt(tokens_.number("stroke.hairline"))));
        return;
    }

    auto row = inside.reduced(tokens_.integer("space.xxs"), 0);
    if (isHighlighted && isActive)
    {
        g.setColour(findColour(juce::PopupMenu::highlightedBackgroundColourId));
        g.fillRoundedRectangle(row.toFloat(), tokens_.number("radius.md"));
    }

    const auto ink = !isActive               ? tokens_.colour("color.text.disabled")
                     : textColour != nullptr ? *textColour
                                             : tokens_.colour("color.text.primary");
    const auto quiet = tokens_.colour(isActive ? "color.text.tertiary" : "color.text.disabled");
    row = row.reduced(side - tokens_.integer("space.xxs"), 0);

    const auto mark = row.removeFromLeft(tokens_.integer("space.lg")).toFloat();
    row.removeFromLeft(tokens_.integer("space.xs"));
    if (isTicked)
    {
        const auto tick = getTickShape(1.0f);
        g.setColour(ink);
        g.fillPath(
            tick,
            tick.getTransformToScaleToFit(mark.reduced(mark.getWidth() / 6, mark.getHeight() / 3), true));
    }
    else if (icon != nullptr)
    {
        // An item's own image (the pattern chooser's colour dots), where the tick would be.
        icon->drawWithin(g,
                         mark.reduced(mark.getWidth() / 6, mark.getHeight() / 4),
                         juce::RectanglePlacement::centred,
                         1.0f);
    }

    if (hasSubMenu)
    {
        const auto box = row.removeFromRight(tokens_.integer("space.lg")).toFloat();
        juce::Path arrow;
        arrow.addTriangle({0.0f, 0.0f}, {1.0f, 0.5f}, {0.0f, 1.0f});
        g.setColour(quiet);
        g.fillPath(
            arrow,
            arrow.getTransformToScaleToFit(box.reduced(box.getWidth() / 3, box.getHeight() / 3), true));
    }
    else if (shortcutKeyText.isNotEmpty())
    {
        const auto keys = typography_.sans("font.size.caption", "font.weight.regular");
        g.setFont(keys);
        g.setColour(quiet);
        const auto said = keysSaid(shortcutKeyText);
        g.drawText(said, row, juce::Justification::centredRight, false);
        row.removeFromRight(juce::GlyphArrangement::getStringWidthInt(keys, said) +
                            tokens_.integer("space.lg"));
    }

    g.setFont(getPopupMenuFont());
    g.setColour(ink);
    g.drawText(text, row, juce::Justification::centredLeft, true);
}

void DawLookAndFeel::drawTreeviewPlusMinusBox(juce::Graphics& g,
                                              const juce::Rectangle<float>& area,
                                              juce::Colour backgroundColour,
                                              bool isOpen,
                                              bool isMouseOver)
{
    juce::ignoreUnused(backgroundColour);
    juce::Path arrow;
    arrow.addTriangle({0.0f, 0.0f},
                      isOpen ? juce::Point<float>{1.0f, 0.0f} : juce::Point<float>{1.0f, 0.5f},
                      isOpen ? juce::Point<float>{0.5f, 1.0f} : juce::Point<float>{0.0f, 1.0f});
    g.setColour(tokens_.colour(isMouseOver ? "color.text.primary" : "color.text.tertiary"));
    g.fillPath(arrow,
               arrow.getTransformToScaleToFit(area.reduced(area.getWidth() / 4, area.getHeight() / 4), true));
}

void DawLookAndFeel::drawResizableFrame(juce::Graphics&, int, int, const juce::BorderSize<int>&) {}

void DawLookAndFeel::fillTextEditorBackground(juce::Graphics& g,
                                              int width,
                                              int height,
                                              juce::TextEditor& editor)
{
    const auto box =
        juce::Rectangle<int>{width, height}.toFloat().reduced(tokens_.number("stroke.hairline") * 0.5f);
    g.setColour(editor.findColour(juce::TextEditor::backgroundColourId));
    g.fillRoundedRectangle(box, tokens_.number("radius.md"));
}

void DawLookAndFeel::drawTextEditorOutline(juce::Graphics& g, int width, int height, juce::TextEditor& editor)
{
    const auto box =
        juce::Rectangle<int>{width, height}.toFloat().reduced(tokens_.number("stroke.hairline") * 0.5f);

    // A field nobody can type in: its words under a veil, no line.
    // This is drawn over the text, which keeps the colour it was typed in.
    if (!editor.isEnabled())
    {
        g.setColour(tokens_.colour("color.control.disabledVeil"));
        g.fillRoundedRectangle(box, tokens_.number("radius.md"));
        return;
    }
    if (editor.isReadOnly())
        return;

    const auto focused = editor.hasKeyboardFocus(true);
    // A field keeps its edge at rest, unlike a button (3:1): its
    // sunken fill alone is barely lighter than the panel, and where to type
    // must show before the pointer finds it.
    g.setColour(focused                    ? tokens_.colour("color.state.focus")
                : editor.isMouseOver(true) ? tokens_.colour("color.text.secondary")
                                           : tokens_.colour("color.border.control"));
    g.drawRoundedRectangle(
        box, tokens_.number("radius.md"), tokens_.number(focused ? "stroke.focus" : "stroke.hairline"));
}

void DawLookAndFeel::styleField(juce::TextEditor& field, const juce::String& hint) const
{
    field.setFont(typography_.sans("font.size.body", "font.weight.regular"));
    field.setIndents(tokens_.integer("space.sm"), field.getTopIndent());
    field.setJustification(juce::Justification::centredLeft);
    field.setTextToShowWhenEmpty(hint, tokens_.colour("color.text.tertiary"));
}

void DawLookAndFeel::makeGhost(juce::Button& button, bool ghost)
{
    button.getProperties().set(ghostProperty, ghost);
}

bool DawLookAndFeel::isGhost(const juce::Button& button)
{
    return static_cast<bool>(button.getProperties()[ghostProperty]);
}

void DawLookAndFeel::makePrimary(juce::Button& button, bool primary)
{
    button.getProperties().set(primaryProperty, primary);
}

bool DawLookAndFeel::isPrimary(const juce::Button& button)
{
    return static_cast<bool>(button.getProperties()[primaryProperty]);
}

void DawLookAndFeel::makePill(juce::Component& control, bool pill)
{
    control.getProperties().set(pillProperty, pill);
}

bool DawLookAndFeel::isPill(const juce::Component& control)
{
    return static_cast<bool>(control.getProperties()[pillProperty]);
}

void DawLookAndFeel::makeCheckbox(juce::Button& button, bool checkbox)
{
    button.getProperties().set(checkboxProperty, checkbox);
}

bool DawLookAndFeel::isCheckbox(const juce::Button& button)
{
    return static_cast<bool>(button.getProperties()[checkboxProperty]);
}

void DawLookAndFeel::drawFocusRing(juce::Graphics& g, juce::Rectangle<float> bounds) const
{
    g.setColour(tokens_.colour("color.state.focus"));
    g.drawRoundedRectangle(bounds, tokens_.number("radius.sm"), tokens_.number("stroke.focus"));
}

DawLookAndFeel::HoverFade::HoverFade(int durationMs, int framesPerSecond)
    : duration_(static_cast<double>(durationMs))
    , framesPerSecond_(framesPerSecond)
{
}

float DawLookAndFeel::HoverFade::valueOf(const Fade& fade, double now) const
{
    const auto target = fade.over ? 1.0f : 0.0f;
    const auto done = duration_ <= 0.0 ? 1.0 : std::min(1.0, (now - fade.since) / duration_);
    return fade.from + (target - fade.from) * static_cast<float>(done);
}

float DawLookAndFeel::HoverFade::amount(juce::Component& control, bool over)
{
    // Settled at once on the light pace, which spares its frames; a verification's still screen
    // keeps the fade, its own step proves it.
    if (FrameTicker::pace() == FrameTicker::Pace::light || FrameTicker::reduced())
        return over ? 1.0f : 0.0f;
    const auto now = juce::Time::getMillisecondCounterHiRes();
    auto found =
        std::find_if(fades_.begin(),
                     fades_.end(),
                     [&control](const Fade& fade) { return fade.control.getComponent() == &control; });
    if (found == fades_.end())
    {
        if (!over)
            return 0.0f;
        std::erase_if(fades_, [](const Fade& fade) { return fade.control == nullptr; });
        fades_.push_back({&control, true, 0.0f, now});
        found = std::prev(fades_.end());
    }
    else if (found->over != over)
    {
        found->from = valueOf(*found, now);
        found->over = over;
        found->since = now;
    }

    const auto value = valueOf(*found, now);
    if (now - found->since < duration_)
    {
        if (!isTimerRunning())
            startTimerHz(framesPerSecond_);
    }
    else if (!over)
    {
        fades_.erase(found);
    }
    return value;
}

void DawLookAndFeel::HoverFade::timerCallback()
{
    // One frame past the end, so the last paint lands on the settled value.
    const auto now = juce::Time::getMillisecondCounterHiRes();
    auto moving = false;
    for (auto& fade : fades_)
        if (fade.control != nullptr && now - fade.since < duration_ + getTimerInterval())
        {
            fade.control->repaint();
            moving = true;
        }
    if (!moving)
        stopTimer();
}

} // namespace daw::ui
