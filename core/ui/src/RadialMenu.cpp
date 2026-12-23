// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/ui/RadialMenu.h"

#include <algorithm>
#include <cmath>

namespace daw::ui
{
namespace
{

constexpr auto pi = juce::MathConstants<float>::pi;

} // namespace

RadialMenu::RadialMenu(const Tokens& tokens, DawLookAndFeel& lookAndFeel)
    : tokens_(tokens)
    , lookAndFeel_(lookAndFeel)
    , ticker_(*this,
              [this]
              {
                  if (isVisible() && (progress() < 1.0f || !swell_.done(FrameTicker::nowMs(), 0.001, 0.01)))
                      repaint();
              })
{
    setVisible(false);
    setWantsKeyboardFocus(false);
}

RadialMenu::~RadialMenu() = default;

void RadialMenu::open(std::vector<Sector> sectors, juce::Point<int> centre)
{
    sectors_ = std::move(sectors);
    centre_ = centre;
    lit_.reset();
    openedAtMs_ = FrameTicker::nowMs();
    // Its glass, from what it covers, before it is shown; it swells from 70 % on the spring of a
    // choice, at once when the screen is held still or with « Réduire les animations ».
    glass_.freeze(*this,
                  juce::Rectangle<float>{2.0f * radius(), 2.0f * radius()}.withCentre(centre_.toFloat()),
                  radius(),
                  tokens_);
    const auto moves = FrameTicker::animates() && !FrameTicker::reduced();
    swell_ = Spring{moves ? tokens_.number("motion.radial.from") : 1.0,
                    1.0,
                    0.0,
                    openedAtMs_,
                    tokens_.number("motion.spring.choose.stiffness"),
                    tokens_.number("motion.spring.choose.damping")};
    setVisible(true);
    toFront(false);
    repaint();
}

void RadialMenu::close()
{
    lit_.reset();
    setVisible(false);
}

float RadialMenu::radius() const
{
    return static_cast<float>(tokens_.integer("metric.radial.radius"));
}

// From nothing to the whole wheel within the duration of a state change;
// at once when the screen is held still or on the light pace.
float RadialMenu::progress() const
{
    if (!FrameTicker::animates())
        return 1.0f;
    const auto duration = static_cast<double>(tokens_.integer("motion.duration.state"));
    return static_cast<float>(std::clamp((FrameTicker::nowMs() - openedAtMs_) / duration, 0.0, 1.0));
}

std::optional<std::size_t> RadialMenu::sectorAt(juce::Point<int> point) const
{
    if (sectors_.empty())
        return std::nullopt;
    const auto offset = (point - centre_).toFloat();
    if (offset.getDistanceFromOrigin() < static_cast<float>(tokens_.integer("metric.radial.deadZone")))
        return std::nullopt;

    // Clockwise from the top, each sector centred on its direction.
    const auto count = static_cast<float>(sectors_.size());
    auto angle = std::atan2(offset.x, -offset.y);
    if (angle < 0.0f)
        angle += 2.0f * pi;
    const auto index =
        static_cast<std::size_t>(std::floor((angle + pi / count) / (2.0f * pi / count))) % sectors_.size();
    return sectors_[index].exists ? std::optional<std::size_t>{index} : std::nullopt;
}

juce::Point<int> RadialMenu::sectorCentre(std::size_t index) const
{
    const auto angle =
        2.0f * pi * static_cast<float>(index) / static_cast<float>(std::max<std::size_t>(1, sectors_.size()));
    const auto distance = radius() * 0.68f;
    return centre_ + juce::Point<float>{std::sin(angle) * distance, -std::cos(angle) * distance}.roundToInt();
}

void RadialMenu::follow(juce::Point<int> point)
{
    const auto now = sectorAt(point);
    if (now != lit_)
    {
        lit_ = now;
        repaint();
    }
}

void RadialMenu::chooseAt(juce::Point<int> point)
{
    const auto chosen = sectorAt(point);
    const auto panel = chosen.has_value() ? sectors_[*chosen].panel : std::string{};
    close();
    if (!panel.empty() && onChoose)
        onChoose(panel);
}

bool RadialMenu::hitTest(int, int)
{
    return isVisible();
}

void RadialMenu::mouseMove(const juce::MouseEvent& event)
{
    follow(event.getPosition());
}

void RadialMenu::mouseDrag(const juce::MouseEvent& event)
{
    follow(event.getPosition());
}

// Left open after a brief press: a click in a sector chooses it, a click in
// the centre or outside the ring closes.
void RadialMenu::mouseDown(const juce::MouseEvent& event)
{
    const auto distance = (event.getPosition() - centre_).toFloat().getDistanceFromOrigin();
    if (distance > radius())
    {
        close();
        return;
    }
    chooseAt(event.getPosition());
}

void RadialMenu::paint(juce::Graphics& g)
{
    if (sectors_.empty())
        return;

    const auto shown = progress();
    const auto outer = radius();
    const auto inner = static_cast<float>(tokens_.integer("metric.radial.deadZone"));
    const auto centre = centre_.toFloat();
    const auto count = static_cast<float>(sectors_.size());
    const auto stroke = static_cast<float>(tokens_.integer("stroke.hairline"));

    const auto scale = static_cast<float>(swell_.at(FrameTicker::nowMs()));
    g.addTransform(juce::AffineTransform::scale(scale, scale, centre.x, centre.y));
    glass_.paint(g, tokens_, shown);

    for (std::size_t index = 0; index < sectors_.size(); ++index)
    {
        const auto& sector = sectors_[index];
        const auto middle = 2.0f * pi * static_cast<float>(index) / count;
        const auto half = pi / count;

        if (lit_ == index)
        {
            juce::Path wedge;
            wedge.addPieSegment(juce::Rectangle<float>{2.0f * outer, 2.0f * outer}.withCentre(centre),
                                middle - half,
                                middle + half,
                                inner / outer);
            g.setColour(tokens_.colour("color.accent.primary").withAlpha(0.18f));
            g.fillPath(wedge);
        }

        // The rule between two sectors.
        const auto edge = middle + half;
        g.setColour(tokens_.colour("color.border.hairline"));
        g.drawLine(juce::Line<float>{centre + juce::Point<float>{std::sin(edge), -std::cos(edge)} * inner,
                                     centre + juce::Point<float>{std::sin(edge), -std::cos(edge)} * outer},
                   stroke);

        // The icon: the page's initial in a ring, the page in front filled.
        const auto at = sectorCentre(index).toFloat();
        const auto icon = static_cast<float>(tokens_.integer("metric.radial.iconSize"));
        const auto ring = juce::Rectangle<float>{icon, icon}.withCentre(at.translated(0.0f, -icon / 3.0f));
        const auto text = !sector.exists  ? tokens_.colour("color.text.disabled")
                          : lit_ == index ? tokens_.colour("color.accent.primary")
                                          : tokens_.colour("color.text.primary");
        if (sector.front)
        {
            g.setColour(tokens_.colour("color.accent.primary"));
            g.fillEllipse(ring);
        }
        g.setColour(sector.front ? tokens_.colour("color.accent.onPrimary") : text);
        if (!sector.front)
            g.drawEllipse(ring, stroke);
        g.setFont(lookAndFeel_.typography().sans("font.size.label", "font.weight.semibold"));
        g.drawText(sector.name.substring(0, 1), ring, juce::Justification::centred);

        // Its name and its key under it.
        const auto width = icon * 3.0f;
        auto label = juce::Rectangle<float>{width, icon}.withCentre(at.translated(0.0f, icon * 0.55f));
        g.setColour(text);
        g.setFont(lookAndFeel_.typography().sans("font.size.caption", "font.weight.semibold"));
        g.drawText(sector.name, label.removeFromTop(icon / 2.0f), juce::Justification::centred);
        g.setColour(tokens_.colour("color.text.tertiary"));
        g.setFont(lookAndFeel_.typography().sans("font.size.caption", "font.weight.regular"));
        g.drawText(DawLookAndFeel::keysSaid(sector.key), label, juce::Justification::centred);
    }

    g.setColour(tokens_.colour("color.border.hairline"));
    g.drawEllipse(juce::Rectangle<float>{2.0f * inner, 2.0f * inner}.withCentre(centre), stroke);
}

} // namespace daw::ui
