// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/ui/Icons.h"

#include "daw/ui/DawLookAndFeel.h"

#include <map>
#include <tuple>

namespace daw::ui
{
namespace
{

// « Doux »: a grid of 16, a stroke of 1.5, round ends and corners;
// what is closed has a veil of its own colour; only what plays is solid.
struct IconShape
{
    const char* stroke; // the lines, on the grid of 16
    const char* veil;   // what is closed, veiled
    const char* solid;  // what is filled whole
    bool dashed{false};
};

constexpr float iconGrid = 16.0f;
constexpr float iconStroke = 1.5f;
constexpr float iconVeil = 0.2f;

[[nodiscard]] IconShape shapeOf(Icon icon)
{
    switch (icon)
    {
    case Icon::rewind:
        return {"M4 3.4v9.2 M13 3.8 6.4 8l6.6 4.2z", "M13 3.8 6.4 8l6.6 4.2z", ""};
    case Icon::play:
        return {"M4.8 2.9v10.2L13.4 8z", "", "M4.8 2.9v10.2L13.4 8z"};
    case Icon::stop:
        return {"", "", "M3.8 3.8h8.4v8.4H3.8z"};
    case Icon::record:
        return {"", "", "M8 3.6a4.4 4.4 0 1 0 0 8.8 4.4 4.4 0 0 0 0-8.8z"};
    case Icon::metronome:
        return {"M5.7 2.4h4.6l2.6 11.2H3.1z M8 10.4l3.6-6 M4.3 10.4h7.4", "M5.7 2.4h4.6l2.6 11.2H3.1z", ""};
    case Icon::undo:
        return {"M6 3.2 2.8 6.4 6 9.6 M2.8 6.4H10a3.3 3.3 0 0 1 0 6.6H6.2", "", ""};
    case Icon::redo:
        return {"M10 3.2l3.2 3.2L10 9.6 M13.2 6.4H6a3.3 3.3 0 0 0 0 6.6h3.8", "", ""};
    case Icon::more:
        return {
            "",
            "",
            "M3 6.8a1.2 1.2 0 1 0 0 2.4 1.2 1.2 0 0 0 0-2.4z M8 6.8a1.2 1.2 0 1 0 0 2.4 1.2 1.2 0 0 0 0-2.4z "
            "M13 6.8a1.2 1.2 0 1 0 0 2.4 1.2 1.2 0 0 0 0-2.4z"};
    case Icon::help:
        return {
            "M8 2.4a5.6 5.6 0 1 0 0 11.2 5.6 5.6 0 0 0 0-11.2z M6.3 6.5a1.8 1.8 0 1 1 2.5 1.7c-.5.2-.8.6-.8 "
            "1.2v.3",
            "M8 2.4a5.6 5.6 0 1 0 0 11.2 5.6 5.6 0 0 0 0-11.2z",
            "M8 10.9a.8.8 0 1 0 0 1.6.8.8 0 0 0 0-1.6z"};
    case Icon::plus:
        return {"M8 3v10 M3 8h10", "", ""};
    case Icon::fold:
        return {"M2.5 4l4 4-4 4 M13.5 4l-4 4 4 4", "", ""};
    case Icon::unfold:
        return {"M6.5 4l-4 4 4 4 M9.5 4l4 4-4 4", "", ""};
    case Icon::detach:
        return {"M6 2.8h7.2V10H11 M2.8 6H10v7.2H2.8z", "M2.8 6H10v7.2H2.8z", ""};
    case Icon::pencil:
        return {"M2.8 13.2l.9-3.4 6.7-6.7a1.5 1.5 0 0 1 2.1 0l.4.4a1.5 1.5 0 0 1 0 2.1l-6.7 6.7z M9.4 "
                "4.1l2.5 2.5",
                "M2.8 13.2l.9-3.4 6.7-6.7a1.5 1.5 0 0 1 2.1 0l.4.4a1.5 1.5 0 0 1 0 2.1l-6.7 6.7z",
                ""};
    case Icon::brush:
        return {"M13.6 2.4 7.8 8.2 M6.5 7.4C4.7 7.6 3.7 8.7 3.4 10.3 3.2 11.5 2.7 12.4 1.9 13c2.8.7 5.8-.3 "
                "6.5-2.7.2-.8 0-1.4-.4-1.9z",
                "M6.5 7.4C4.7 7.6 3.7 8.7 3.4 10.3 3.2 11.5 2.7 12.4 1.9 13c2.8.7 5.8-.3 6.5-2.7.2-.8 "
                "0-1.4-.4-1.9z",
                ""};
    case Icon::scissors:
        return {"M4.2 10a1.9 1.9 0 1 0 0 3.8 1.9 1.9 0 0 0 0-3.8z M11.8 10a1.9 1.9 0 1 0 0 3.8 1.9 1.9 0 0 0 "
                "0-3.8z "
                "M5.4 10.5 11.6 2.2 M10.6 10.5 4.4 2.2",
                "",
                ""};
    case Icon::select:
        return {"M2.5 3.5h11v9h-11z", "M2.5 3.5h11v9h-11z", "", true};
    case Icon::rowGrip:
        return {"M6 2.8 8 1.2l2 1.6 M4.5 5.4h7 M4.5 8h7 M4.5 10.6h7 M6 13.2l2 1.6 2-1.6", "", ""};
    case Icon::star:
        return {"M8 2.2l1.8 3.7 4.1.6-3 2.9.7 4.1L8 11.6l-3.7 1.9.7-4.1-3-2.9 4.1-.6z",
                "M8 2.2l1.8 3.7 4.1.6-3 2.9.7 4.1L8 11.6l-3.7 1.9.7-4.1-3-2.9 4.1-.6z",
                ""};
    case Icon::starFilled:
        return {"M8 2.2l1.8 3.7 4.1.6-3 2.9.7 4.1L8 11.6l-3.7 1.9.7-4.1-3-2.9 4.1-.6z",
                "",
                "M8 2.2l1.8 3.7 4.1.6-3 2.9.7 4.1L8 11.6l-3.7 1.9.7-4.1-3-2.9 4.1-.6z"};
    case Icon::chevronUp:
        return {"M4 10l4-4 4 4", "", ""};
    case Icon::chevronDown:
        return {"M4 6l4 4 4-4", "", ""};
    case Icon::grab:
        return {"M5.4 8.6V4.6a1 1 0 0 1 2 0V8 M7.4 7.6V3.2a1 1 0 0 1 2 0v4.4 M9.4 7.6V4.2a1 1 0 0 1 2 0V8 "
                "M11.4 8.2V6.2a1 1 0 0 1 2 0v3.4c0 2.7-1.9 4.6-4.4 4.6-1.8 0-3-.8-3.9-2.2L3.3 9.6a1 1 0 0 1 "
                "1.6-1.1l.5.6",
                "",
                ""};
    case Icon::grabbing:
        return {"M5 8.4V7.2a1 1 0 0 1 2 0v.4 M7 7.4V6.6a1 1 0 0 1 2 0v.8 M9 7.4V6.8a1 1 0 0 1 2 0v.8 "
                "M11 7.8a1 1 0 0 1 2 0v1.8c0 2.7-1.9 4.6-4.4 4.6S4.6 12.4 4.6 10V8.8a1 1 0 0 1 .4-.8",
                "",
                ""};
    case Icon::resizeAcross:
        return {"M1.6 8h12.8 M4.2 5.4 1.6 8l2.6 2.6 M11.8 5.4l2.6 2.6-2.6 2.6", "", ""};
    case Icon::resizeUpDown:
        return {"M8 1.6v12.8 M5.4 4.2 8 1.6l2.6 2.6 M5.4 11.8 8 14.4l2.6-2.6", "", ""};
    case Icon::zone:
        return {"M5 1.6v6.8 M1.6 5h6.8 M8.8 8.8h5.6v5.6H8.8z", "M8.8 8.8h5.6v5.6H8.8z", ""};
    case Icon::windowMinimise:
        return {"M3.6 11.6h8.8", "", ""};
    case Icon::windowMaximise:
        return {"M3.8 3.8h8.4v8.4H3.8z", "", ""};
    case Icon::windowClose:
        return {"M4 4l8 8 M12 4l-8 8", "", ""};
    case Icon::microphone:
        return {
            "M8 2.5a2 2 0 0 1 2 2V8a2 2 0 0 1-4 0V4.5a2 2 0 0 1 2-2z M4.5 7.5a3.5 3.5 0 0 0 7 0 M8 11v2.5",
            "M8 2.5a2 2 0 0 1 2 2V8a2 2 0 0 1-4 0V4.5a2 2 0 0 1 2-2z",
            ""};
    case Icon::check:
        return {"M3.5 8.5l3 3 6-7", "", ""};
    }
    return {"", "", ""};
}

[[nodiscard]] juce::Path onGrid(const char* data, juce::Rectangle<float> area)
{
    if (data[0] == 0)
        return {};
    auto path = juce::Drawable::parseSVGPath(data);
    path.applyTransform(juce::AffineTransform::scale(area.getWidth() / iconGrid, area.getHeight() / iconGrid)
                            .translated(area.getPosition()));
    return path;
}

[[nodiscard]] juce::Path strokedOnGrid(const IconShape& shape, juce::Rectangle<float> area)
{
    const auto lines = onGrid(shape.stroke, area);
    const auto width = iconStroke * area.getWidth() / iconGrid;
    const juce::PathStrokeType stroke{width, juce::PathStrokeType::curved, juce::PathStrokeType::rounded};
    juce::Path stroked;
    if (shape.dashed)
    {
        const float dashes[] = {width * 1.5f, width * 1.6f};
        stroke.createDashedStroke(stroked, lines, dashes, 2);
    }
    else
    {
        stroke.createStrokedPath(stroked, lines);
    }
    return stroked;
}

} // namespace

void paintIcon(juce::Graphics& g, Icon icon, juce::Rectangle<float> area, juce::Colour colour)
{
    // Drawn once, per icon, size and colour (0.7 ms at the 95th centile for the tools
    // alone, Direct2D building their geometry again at each image). On the message thread only.
    const auto scale = g.getInternalContext().getPhysicalPixelScaleFactor();
    const auto pixels = juce::roundToInt(area.getWidth() * scale);
    static std::map<std::tuple<int, int, juce::uint32>, juce::Image> drawn;
    auto& image = drawn[{static_cast<int>(icon), pixels, colour.getARGB()}];
    if (!image.isValid())
    {
        image = juce::Image{juce::Image::ARGB, pixels, pixels, true};
        juce::Graphics into{image};
        const auto whole = juce::Rectangle<int>{pixels, pixels}.toFloat();
        const auto shape = shapeOf(icon);
        into.setColour(colour.withMultipliedAlpha(iconVeil));
        into.fillPath(onGrid(shape.veil, whole));
        into.setColour(colour);
        into.fillPath(strokedOnGrid(shape, whole));
        into.fillPath(onGrid(shape.solid, whole));
    }
    // On the pixel grid: an image of its exact size stays sharp.
    const auto x = std::round(area.getX() * scale) / scale;
    const auto y = std::round(area.getY() * scale) / scale;
    g.setOpacity(1.0f);
    g.drawImageTransformed(image, juce::AffineTransform::scale(1.0f / scale).translated(x, y));
}

juce::MouseCursor iconCursor(const Tokens& tokens, Icon icon, juce::Point<float> hotspot)
{
    // Drawn at twice its size for a screen at 200 %; Windows scales it to the screen's. On the message
    // thread.
    static std::map<int, juce::MouseCursor> made;
    if (const auto found = made.find(static_cast<int>(icon)); found != made.end())
        return found->second;

    constexpr float density = 2.0f;
    // The pencil smaller than the others: « un peu trop grand ».
    const auto side = static_cast<float>(
        tokens.integer(icon == Icon::pencil ? "metric.cursor.pencil" : "metric.cursor.size"));
    const auto pixels = juce::roundToInt(side * density);
    juce::Image image{juce::Image::ARGB, pixels, pixels, true};
    {
        juce::Graphics into{image};
        // Inside a margin, so the halo is not cut at the image's edge.
        const auto margin = tokens.number("metric.cursor.halo") * density;
        const auto whole =
            juce::Rectangle<float>{static_cast<float>(pixels), static_cast<float>(pixels)}.reduced(margin);
        const auto shape = shapeOf(icon);
        const auto lines = strokedOnGrid(shape, whole);
        const auto ink = tokens.colour("color.cursor.ink");
        into.setColour(tokens.colour("color.cursor.halo"));
        into.strokePath(
            lines,
            juce::PathStrokeType{margin * 2.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded});
        into.fillPath(onGrid(shape.veil, whole));
        into.setColour(ink.withMultipliedAlpha(iconVeil));
        into.fillPath(onGrid(shape.veil, whole));
        into.setColour(ink);
        into.fillPath(lines);
        into.fillPath(onGrid(shape.solid, whole));
    }
    const auto margin = tokens.number("metric.cursor.halo");
    const auto unit = (side - 2.0f * margin) / iconGrid;
    // In logical units: JUCE scales the hotspot with the image.
    const auto at = juce::Point<int>{juce::roundToInt(margin + hotspot.x * unit),
                                     juce::roundToInt(margin + hotspot.y * unit)};
    return made.emplace(static_cast<int>(icon), juce::MouseCursor{juce::ScaledImage{image, density}, at})
        .first->second;
}

IconButton::IconButton(const Tokens& tokens, Icon icon, const juce::String& name)
    : juce::Button(name)
    , tokens_(tokens)
    , icon_(icon)
{
    setTooltip(name);
}

void IconButton::setIcon(Icon icon)
{
    icon_ = icon;
    repaint();
}

void IconButton::paintButton(juce::Graphics& g, bool highlighted, bool down)
{
    const auto bounds = getLocalBounds().toFloat().reduced(tokens_.number("stroke.hairline") * 0.5f);
    const auto radius = tokens_.number("radius.md");
    const auto on = getToggleState();

    if (on)
    {
        g.setColour(tokens_.colour("color.accent.primary"));
        g.fillRoundedRectangle(bounds, radius);
    }
    else
    {
        // No outline: a faint fill at rest, the pointer darkens it; a ghost has none at rest.
        if (!DawLookAndFeel::isGhost(*this))
        {
            g.setColour(tokens_.colour("color.control.rest"));
            g.fillRoundedRectangle(bounds, radius);
        }
        if (down || highlighted)
        {
            g.setColour(tokens_.colour(down ? "color.state.pressed" : "color.state.hover"));
            g.fillRoundedRectangle(bounds, radius);
        }
    }

    const auto colour = tokens_.colour(!isEnabled()  ? "color.text.disabled"
                                       : on          ? "color.accent.onPrimary"
                                       : highlighted ? hover_
                                                     : "color.text.secondary");

    // Square, centred: a wide button keeps its icon's proportions.
    auto area = bounds.reduced(tokens_.number("space.xs") + tokens_.number("space.xxs"));
    const auto side = juce::jmin(area.getWidth(), area.getHeight());
    paintIcon(g, icon_, area.withSizeKeepingCentre(side, side), colour);

    if (hasKeyboardFocus(false))
    {
        g.setColour(tokens_.colour("color.state.focus"));
        g.drawRoundedRectangle(bounds, radius, tokens_.number("stroke.focus"));
    }
}

GlyphButton::GlyphButton(const Tokens& tokens, Icon icon, const juce::String& word, const char* colour)
    : juce::TextButton(word)
    , tokens_(tokens)
    , icon_(icon)
    , colour_(colour)
{
}

void GlyphButton::setIcon(Icon icon)
{
    if (icon_ == icon)
        return;
    icon_ = icon;
    repaint();
}

void GlyphButton::paintButton(juce::Graphics& g, bool highlighted, bool down)
{
    const auto on = getToggleState();
    getLookAndFeel().drawButtonBackground(
        g, *this, findColour(on ? buttonOnColourId : buttonColourId), highlighted, down);

    const auto colour = !isEnabled() ? tokens_.colour("color.text.disabled")
                        : colour_ != nullptr
                            ? (on ? tokens_.colour("color.accent.onPrimary") : tokens_.colour(colour_))
                        : on          ? tokens_.colour("color.accent.text")
                        : highlighted ? tokens_.colour("color.text.primary")
                                      : tokens_.colour("color.text.secondary");
    const auto bounds = getLocalBounds().toFloat();
    const auto side = juce::jmin(bounds.getWidth(), bounds.getHeight()) -
                      (tokens_.number("space.xs") + tokens_.number("space.xxs")) * 2.0f;
    auto area = bounds.withSizeKeepingCentre(side, side);
    if (down)
        area = area.translated(0.0f, tokens_.number("stroke.hairline"));
    paintIcon(g, icon_, area, colour);
}

} // namespace daw::ui
