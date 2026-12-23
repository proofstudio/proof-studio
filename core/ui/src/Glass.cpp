// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/ui/Glass.h"

#include "daw/ui/FrameTicker.h"
#include "daw/ui/model/GlassPace.h"
#include "daw/ui/model/GlassVeil.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace daw::ui
{

namespace
{

bool freezingNow = false; // the message thread only
bool glassOn = true;      // the message thread only
bool judgeFresh = true;   // the message thread only: the count starts again each time « Verre » is set
std::function<void(double)> tooSlowSaid;

// Times one freeze; the third slow one in a row turns the glass off.
void judged(double startedMs, const Tokens& tokens)
{
    static glasspace::Judge judge{0.0, 1};
    if (judgeFresh)
    {
        judge =
            glasspace::Judge{tokens.number("metric.glass.slowMs"), tokens.integer("metric.glass.slowRun")};
        judgeFresh = false;
    }
    const auto ms = juce::Time::getMillisecondCounterHiRes() - startedMs;
    if (glassOn && judge.tooSlow(ms))
    {
        glassOn = false;
        // Said after the frame: a freeze can run inside a paint, and saying it saves the setting.
        juce::MessageManager::callAsync(
            [ms]
            {
                if (tooSlowSaid)
                    tooSlowSaid(ms);
            });
    }
}

bool isMenu(const juce::Component& component)
{
    const auto* peer = component.getPeer();
    return peer != nullptr && (peer->getStyleFlags() & juce::ComponentPeer::windowIsTemporary) != 0;
}

juce::Path rounded(juce::Rectangle<float> bounds, float radius)
{
    juce::Path path;
    if (!bounds.isEmpty())
        path.addRoundedRectangle(
            bounds, std::max(0.0f, std::min(radius, std::min(bounds.getWidth(), bounds.getHeight()) / 2.0f)));
    return path;
}

// The rim: light from the top left, a shade towards the bottom right (2).
void paintRim(juce::Graphics& g, const juce::Path& shape, const Tokens& tokens)
{
    const auto bounds = shape.getBounds();
    g.setGradientFill({tokens.colour("color.glass.rim"),
                       bounds.getTopLeft(),
                       tokens.colour("color.glass.rimShade"),
                       bounds.getBottomRight(),
                       false});
    g.strokePath(shape, juce::PathStrokeType(tokens.number("stroke.hairline")));
}

} // namespace

juce::Component* FrozenGlass::beneath(const juce::Component& piece)
{
    const auto centre = piece.localPointToGlobal(piece.getLocalBounds().getCentre());
    auto& desktop = juce::Desktop::getInstance();
    // The last desktop component is the one brought to the front last.
    for (auto index = desktop.getNumComponents() - 1; index >= 0; --index)
    {
        auto* window = desktop.getComponent(index);
        if (window == nullptr || window == &piece || !window->isShowing() || isMenu(*window))
            continue;
        if (window->localAreaToGlobal(window->getLocalBounds()).contains(centre))
            return window;
    }
    return nullptr;
}

void FrozenGlass::freeze(juce::Component& piece,
                         juce::Rectangle<float> bounds,
                         float radius,
                         const Tokens& tokens)
{
    image_ = {};
    bounds_ = bounds;
    radius_ = radius;
    if (!active() || bounds.isEmpty())
        return;
    auto* under = beneath(piece);
    if (under == nullptr)
        return;
    const auto started = juce::Time::getMillisecondCounterHiRes();

    // What the glass covers, and the margin its lens reaches into: painted once, at a lower scale (the blur
    // hides it), in an image of the engine that draws the window.
    const auto refraction = tokens.number("metric.glass.refraction");
    const auto area = bounds.expanded(refraction).getSmallestIntegerContainer();
    const auto underArea = under->getLocalArea(nullptr, piece.localAreaToGlobal(area));
    const auto grabbed = underArea.getIntersection(under->getLocalBounds());
    if (grabbed.isEmpty())
        return;
    const auto screen = FrameTicker::screenScale(piece);
    const auto shotScale = screen * tokens.number("metric.glass.snapshotScale");
    freezingNow = true;
    auto shot = under->createComponentSnapshot(grabbed, false, shotScale);
    freezingNow = false;
    if (!shot.isValid())
        return;
    // Where the grabbed image lies in the piece.
    build(shot,
          shotScale,
          area.getPosition() + (grabbed.getPosition() - underArea.getPosition()),
          screen,
          tokens);
    judged(started, tokens);
}

void FrozenGlass::freezeOver(juce::Rectangle<float> bounds,
                             float radius,
                             const Tokens& tokens,
                             float screenScale,
                             const std::function<void(juce::Graphics&)>& under)
{
    image_ = {};
    bounds_ = bounds;
    radius_ = radius;
    if (!active() || bounds.isEmpty() || under == nullptr)
        return;
    const auto started = juce::Time::getMillisecondCounterHiRes();
    const auto area = bounds.expanded(tokens.number("metric.glass.refraction")).getSmallestIntegerContainer();
    const auto shotScale = screenScale * tokens.number("metric.glass.snapshotScale");
    juce::Image shot{juce::Image::ARGB,
                     std::max(1, juce::roundToInt(static_cast<float>(area.getWidth()) * shotScale)),
                     std::max(1, juce::roundToInt(static_cast<float>(area.getHeight()) * shotScale)),
                     true};
    {
        juce::Graphics g{shot};
        g.addTransform(juce::AffineTransform::translation(static_cast<float>(-area.getX()),
                                                          static_cast<float>(-area.getY()))
                           .scaled(shotScale));
        under(g);
    }
    build(shot, shotScale, area.getPosition(), screenScale, tokens);
    judged(started, tokens);
}

void FrozenGlass::build(
    juce::Image shot, float shotScale, juce::Point<int> shotOrigin, float screen, const Tokens& tokens)
{
    const auto bounds = bounds_;
    const auto radius = radius_;
    const auto refraction = tokens.number("metric.glass.refraction");
    shot.setBackupEnabled(false);
    shot.getPixelData()->applyGaussianBlurEffect(tokens.number("metric.glass.blur") * shotScale);

    const auto place = juce::AffineTransform::scale(1.0f / shotScale).translated(shotOrigin.toFloat());

    scale_ = screen;
    image_ = juce::Image(juce::Image::ARGB,
                         std::max(1, juce::roundToInt(std::ceil(bounds.getWidth() * screen))),
                         std::max(1, juce::roundToInt(std::ceil(bounds.getHeight() * screen))),
                         true);
    // Kept, unlike the shot: its backup lets it survive a graphics device that goes away, and be read by a
    // snapshot (a capture of the menu).
    juce::Graphics g{image_};
    g.addTransform(juce::AffineTransform::translation(-bounds.getX(), -bounds.getY()).scaled(screen));
    const auto shape = rounded(bounds, radius);
    g.reduceClipRegion(shape);
    // Under the grabbed image, the plain fill: what the snapshot did not reach (off the window) is no hole.
    g.setColour(tokens.colour("color.surface.raised"));
    g.fillPath(shape);
    g.drawImageTransformed(shot, place);

    // The lens: rings at the edge, each the same image a little enlarged about the centre of the piece, the
    // most at the very edge (A, 1: the centre almost sharp, the edge that bends).
    const auto bevel = tokens.number("metric.glass.bevel");
    const auto rings = std::max(1, tokens.integer("metric.glass.rings"));
    const auto centre = bounds.getCentre();
    const auto half = std::max(1.0f, std::min(bounds.getWidth(), bounds.getHeight()) / 2.0f);
    for (int ring = 0; ring < rings; ++ring)
    {
        const auto outer = bevel * static_cast<float>(ring) / static_cast<float>(rings);
        const auto inner = bevel * static_cast<float>(ring + 1) / static_cast<float>(rings);
        auto band = rounded(bounds.reduced(outer), radius - outer);
        band.addPath(rounded(bounds.reduced(inner), radius - inner));
        band.setUsingNonZeroWinding(false);
        const auto t = 1.0f - static_cast<float>(ring) / static_cast<float>(rings);
        const auto grow = 1.0f + refraction * t * t / half;
        juce::Graphics::ScopedSaveState keep{g};
        g.reduceClipRegion(band);
        g.drawImageTransformed(
            shot, place.followedBy(juce::AffineTransform::scale(grow, grow, centre.x, centre.y)));
    }

    // The veil: light at the edge where the lens shows; where the text lies, as light as the direction wants,
    // raised as far as what is beneath asks for the text to keep 4.5:1,
    // at most the fullest veil, which holds over anything (TokenTableTests).
    const auto edge = tokens.colour("color.glass.edge");
    g.setColour(edge);
    g.fillPath(shape);
    const auto veilInset = tokens.number("metric.glass.veilInset");
    const auto core = bounds.reduced(veilInset);
    const auto light = tokens.colour("color.glass.veil");
    const auto full = tokens.colour("color.glass.veilFull");
    std::vector<std::uint32_t> beneath;
    {
        // A grid of the blurred picture under the text, read once: the edge veil laid over each point.
        const juce::Image::BitmapData pixels{shot, juce::Image::BitmapData::readOnly};
        constexpr int across = 24;
        for (int row = 0; row < across; ++row)
            for (int column = 0; column < across; ++column)
            {
                const auto at = (core.getRelativePoint((column + 0.5f) / across, (row + 0.5f) / across) -
                                 shotOrigin.toFloat()) *
                                shotScale;
                const auto x = juce::roundToInt(at.x), y = juce::roundToInt(at.y);
                if (x >= 0 && y >= 0 && x < shot.getWidth() && y < shot.getHeight())
                    beneath.push_back(glassveil::over(edge.withAlpha(1.0f).getARGB(),
                                                      edge.getFloatAlpha(),
                                                      pixels.getPixelColour(x, y).withAlpha(1.0f).getARGB()));
            }
    }
    const auto alpha = glassveil::alphaFor(
        light.withAlpha(1.0f).getARGB(),
        {tokens.colour("color.text.primary").getARGB(), tokens.colour("color.text.secondary").getARGB()},
        beneath,
        light.getFloatAlpha(),
        full.getFloatAlpha(),
        tokens.number("metric.glass.textContrast"));
    g.setColour(light.withAlpha(static_cast<float>(alpha)));
    g.fillPath(rounded(core, radius - veilInset));
    paintRim(g, shape, tokens);
}

const GlassHolder* GlassHolder::of(const juce::Component& window)
{
    for (const auto* child : window.getChildren())
        if (const auto* holder = dynamic_cast<const GlassHolder*>(child); holder != nullptr)
            return holder;
    return nullptr;
}

bool FrozenGlass::freezing() noexcept
{
    return freezingNow;
}

void FrozenGlass::setOn(bool on) noexcept
{
    glassOn = on;
    judgeFresh = true;
}

bool FrozenGlass::active() noexcept
{
    return glassOn && FrameTicker::pace() != FrameTicker::Pace::light;
}

void FrozenGlass::onTooSlow(std::function<void(double ms)> said)
{
    tooSlowSaid = std::move(said);
}

void FrozenGlass::paint(juce::Graphics& g, const Tokens& tokens, float opacity) const
{
    // A glass frozen before it was turned off, or before the light pace, is not laid.
    if (image_.isValid() && active())
    {
        // An image is drawn at the opacity of the current colour: a shadow laid just before would make the
        // glass see-through.
        g.setOpacity(opacity);
        g.drawImageTransformed(
            image_, juce::AffineTransform::scale(1.0f / scale_).translated(bounds_.getX(), bounds_.getY()));
        return;
    }
    const auto shape = rounded(bounds_, radius_);
    g.setColour(tokens.colour("color.surface.raised").withMultipliedAlpha(opacity));
    g.fillPath(shape);
    paintRim(g, shape, tokens);
}

} // namespace daw::ui
