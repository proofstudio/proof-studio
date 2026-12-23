// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/ui/PlayKey.h"

#include "daw/ui/FrameTicker.h"

#include <algorithm>
#include <cmath>

namespace daw::ui
{
namespace
{

// The logo's own coordinates (assets/marque/proof-icone.svg): its square runs from 10 to 190.
constexpr float logoOrigin = 10.0f;
constexpr float logoSide = 180.0f;
constexpr int lengthsAlong = 96;

[[nodiscard]] juce::Path logoStroke()
{
    return juce::Drawable::parseSVGPath("M44 104 C 54 104, 56 84, 64 84 S 74 124, 82 124 S 90 96, 96 100 "
                                        "L 112 120 L 156 70");
}

[[nodiscard]] juce::Image drawnOnce(int side, const std::function<void(juce::Graphics&)>& draw)
{
    juce::Image image{juce::Image::ARGB, side, side, true};
    juce::Graphics g{image};
    draw(g);
    return image;
}

} // namespace

PlayKey::PlayKey(const Tokens& tokens, const juce::String& name)
    : juce::Button(name)
    , tokens_(tokens)
    , light_{tokens.number("motion.play.trail"), tokens.number("motion.play.floor")}
{
    setTooltip(name);
    setWantsKeyboardFocus(false);
}

void PlayKey::resized()
{
    builtScale_ = 0.0f;
}

void PlayKey::buildImages(float scale)
{
    if (builtScale_ == scale && square_.isValid())
        return;
    builtScale_ = scale;

    const auto side = static_cast<float>(getWidth());
    const auto pixels = juce::roundToInt(side * scale);
    const auto units = side / logoSide;
    const auto fromLogo = juce::AffineTransform::translation(-logoOrigin, -logoOrigin).scaled(units, units);

    const auto squareWith = [&](const char* edge)
    {
        return drawnOnce(
            pixels,
            [&](juce::Graphics& g)
            {
                g.addTransform(juce::AffineTransform::scale(scale));
                const juce::Rectangle<float> area{side, side};
                const auto corner = side * tokens_.number("metric.play.corner");
                g.setGradientFill(juce::ColourGradient::vertical(
                    tokens_.colour("color.play.top"), tokens_.colour("color.play.bottom"), area));
                g.fillRoundedRectangle(area, corner);
                const auto line = tokens_.number("stroke.hairline");
                g.setColour(tokens_.colour(edge));
                g.drawRoundedRectangle(area.reduced(line * 0.5f), corner - line * 0.5f, line);
            });
    };
    square_ = squareWith("color.play.edge");
    squareHover_ = squareWith("color.play.edgeHover");

    stroke_ = side * tokens_.number("metric.play.stroke");
    const juce::PathStrokeType round{stroke_, juce::PathStrokeType::curved, juce::PathStrokeType::rounded};

    glyph_ =
        drawnOnce(pixels,
                  [&](juce::Graphics& g)
                  {
                      g.addTransform(juce::AffineTransform::scale(scale));
                      const auto inset = side * tokens_.number("metric.play.glyphInset");
                      const auto height = side - inset * 2.0f;
                      juce::Path triangle;
                      // Set a little to the right: a triangle's weight is on its left.
                      const auto left = inset + height * 0.08f;
                      triangle.addTriangle(left, inset, left, inset + height, left + height, side * 0.5f);
                      g.setColour(tokens_.colour("color.play.glyph"));
                      g.fillPath(triangle);
                      g.strokePath(triangle, round);
                  });

    const auto stroke = logoStroke();
    trace_ = drawnOnce(pixels,
                       [&](juce::Graphics& g)
                       {
                           g.addTransform(juce::AffineTransform::scale(scale));
                           g.setColour(tokens_.colour("color.play.trace"));
                           g.strokePath(stroke, round, fromLogo);
                       });

    auto placed = stroke;
    placed.applyTransform(fromLogo);
    along_.clear();
    const auto length = placed.getLength();
    for (auto index = 0; index <= lengthsAlong; ++index)
        along_.push_back(placed.getPointAlongPath(length * static_cast<float>(index) / lengthsAlong));
    dot_ = along_.back();
    dotRadius_ = side * tokens_.number("metric.play.dot");
    glowRadius_ = side * tokens_.number("metric.play.glow");
}

void PlayKey::advance(bool playing, double passPhase, float level)
{
    const auto now = FrameTicker::nowMs();
    if (playing != playing_)
    {
        playing_ = playing;
        changedAtMs_ = now;
        setToggleState(playing, juce::dontSendNotification);
        repaint();
        ++repaintsAsked_;
    }
    phase_ = passPhase;
    // A light does not flicker with every block of the meter.
    level_ += (level - level_) * 0.2f;

    if (!FrameTicker::animates())
        return;
    const auto leaving = now - changedAtMs_ < tokens_.number("motion.duration.leave") * 2.0;
    if (playing_ || leaving)
    {
        repaint();
        ++repaintsAsked_;
    }
}

bool PlayKey::lightShown() const noexcept
{
    return playing_ && FrameTicker::animates() &&
           FrameTicker::nowMs() - changedAtMs_ >= tokens_.number("motion.duration.check");
}

void PlayKey::paintLight(juce::Graphics& g) const
{
    const auto signal = tokens_.colour("color.play.signal");
    const auto last = static_cast<int>(along_.size()) - 1;
    for (auto index = 0; index < last; ++index)
    {
        const auto where = (static_cast<double>(index) + 0.5) / last;
        const auto alpha = light_.alongAt(where, phase_, static_cast<double>(level_));
        if (alpha <= 0.0)
            continue;
        g.setColour(signal.withMultipliedAlpha(static_cast<float>(alpha)));
        g.drawLine({along_[static_cast<std::size_t>(index)], along_[static_cast<std::size_t>(index + 1)]},
                   stroke_);
    }
}

void PlayKey::paintButton(juce::Graphics& g, bool highlighted, bool down)
{
    buildImages(FrameTicker::screenScale(*this));

    const auto bounds = getLocalBounds().toFloat();
    const auto now = FrameTicker::nowMs();
    const auto since = now - changedAtMs_;
    const auto moving = FrameTicker::animates();
    const auto check = tokens_.number("motion.duration.check");
    const auto leave = tokens_.number("motion.duration.leave");

    g.setOpacity(1.0f);
    g.drawImage(highlighted || down ? squareHover_ : square_, bounds);

    // The press shows at once: what is on the key goes down with it.
    if (down)
        g.addTransform(juce::AffineTransform::translation(0.0f, tokens_.number("stroke.hairline")));

    // ▶ leaves as the stroke is drawn; back at rest, the stroke leaves as ▶ comes back.
    const auto glyph = !moving    ? (playing_ ? 0.0 : 1.0)
                       : playing_ ? 1.0 - std::min(1.0, since / leave)
                                  : std::min(1.0, since / leave);
    if (glyph > 0.0)
    {
        g.setOpacity(static_cast<float>(glyph));
        g.drawImage(glyph_, bounds);
    }

    const auto traced = !moving || !playing_ ? 1.0 : std::min(1.0, since / check);
    const auto shown = playing_ ? 1.0 : 1.0 - glyph;
    if (shown <= 0.0)
        return;

    {
        juce::Graphics::ScopedSaveState reveal{g};
        g.reduceClipRegion(
            bounds.withWidth(bounds.getWidth() * static_cast<float>(traced)).getSmallestIntegerContainer());
        g.setOpacity(static_cast<float>(shown));
        g.drawImage(trace_, bounds);
    }
    if (traced < 1.0)
        return;

    const auto signal = tokens_.colour("color.play.signal");
    const auto lit = playing_ && moving;
    if (lit)
        paintLight(g);

    // The point comes on when the stroke arrives at it, and the light wakes it as it passes.
    const auto hit = lit ? light_.arrival(phase_, static_cast<double>(level_)) : 0.0;
    if (hit > 0.0)
    {
        g.setColour(signal.withMultipliedAlpha(static_cast<float>(0.22 * hit)));
        g.fillEllipse(juce::Rectangle<float>{glowRadius_ * 2.0f, glowRadius_ * 2.0f}.withCentre(dot_));
    }
    const auto dot = lit ? 0.72 + 0.28 * hit : 1.0;
    g.setColour(signal.withMultipliedAlpha(static_cast<float>(dot * shown)));
    g.fillEllipse(juce::Rectangle<float>{dotRadius_ * 2.0f, dotRadius_ * 2.0f}.withCentre(dot_));
}

} // namespace daw::ui
