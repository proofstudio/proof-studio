// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "NextCardView.h"

#include "daw/ui/DawLookAndFeel.h"

#include <algorithm>
#include <utility>

namespace daw::app
{

namespace
{

juce::String text(const std::string& said)
{
    return juce::String::fromUTF8(said.c_str());
}

} // namespace

NextCardView::NextCardView(const ui::Tokens& tokens, const ui::Typography& typography)
    : tokens_(tokens)
    , typography_(typography)
{
    setVisible(false);
}

void NextCardView::offer(ui::firstMelody::Card card, std::function<void(std::size_t)> taken)
{
    card_ = std::move(card);
    taken_ = std::move(taken);
    buttons_.clear();
    for (std::size_t rank = 0; rank < card_.choices.size(); ++rank)
    {
        auto& button = *buttons_.emplace_back(std::make_unique<juce::TextButton>(text(card_.choices[rank])));
        button.setWantsKeyboardFocus(false); // Espace stays the transport's
        ui::DawLookAndFeel::makePrimary(button, rank == 0);
        button.onClick = [this, rank]
        {
            // Copied: what runs may offer another card, and with it drop this very button; so it runs once
            // the click is over.
            close();
            juce::MessageManager::callAsync(
                [taken = taken_, rank]
                {
                    if (taken)
                        taken(rank);
                });
        };
        addAndMakeVisible(button);
    }
    setVisible(true);
    toFront(false);
    if (onResized)
        onResized();
    resized(); // the same card again keeps its size: its new buttons are placed all the same
    repaint();
}

void NextCardView::close()
{
    setVisible(false);
}

juce::Font NextCardView::titleFont() const
{
    return typography_.sans("font.size.label", "font.weight.semibold");
}

juce::Font NextCardView::lineFont() const
{
    return typography_.sans("font.size.body", "font.weight.regular");
}

int NextCardView::buttonWidth(const juce::TextButton& button) const
{
    return juce::GlyphArrangement::getStringWidthInt(
               typography_.sans("font.size.caption", "font.weight.semibold"), button.getButtonText()) +
           tokens_.integer("space.lg") * 2;
}

juce::Rectangle<int> NextCardView::preferredBounds() const
{
    const auto pad = tokens_.integer("space.md");
    const auto gap = tokens_.integer("space.sm");
    auto row = -gap;
    for (const auto& button : buttons_)
        row += buttonWidth(*button) + gap;
    const auto words = std::max(juce::GlyphArrangement::getStringWidthInt(titleFont(), text(card_.title)),
                                juce::GlyphArrangement::getStringWidthInt(lineFont(), text(card_.line)));
    return {std::max(row, words) + pad * 2,
            pad * 2 + tokens_.integer("metric.row.small") * 2 + gap + tokens_.integer("metric.row.large")};
}

void NextCardView::paint(juce::Graphics& g)
{
    const auto whole = getLocalBounds().toFloat();
    const auto corner = tokens_.number("radius.lg");
    const auto hairline = tokens_.number("stroke.hairline");
    g.setColour(tokens_.colour("color.surface.raised"));
    g.fillRoundedRectangle(whole, corner);
    g.setColour(tokens_.colour("color.border.strong"));
    g.drawRoundedRectangle(whole.reduced(hairline * 0.5f), corner, hairline);

    auto area = getLocalBounds().reduced(tokens_.integer("space.md"));
    const auto row = tokens_.integer("metric.row.small");
    g.setColour(tokens_.colour("color.text.primary"));
    g.setFont(titleFont());
    g.drawText(text(card_.title), area.removeFromTop(row), juce::Justification::centredLeft, true);
    g.setColour(tokens_.colour("color.text.secondary"));
    g.setFont(lineFont());
    g.drawText(text(card_.line), area.removeFromTop(row), juce::Justification::centredLeft, true);
}

void NextCardView::resized()
{
    auto row = getLocalBounds()
                   .reduced(tokens_.integer("space.md"))
                   .removeFromBottom(tokens_.integer("metric.row.large"));
    for (const auto& button : buttons_)
    {
        button->setBounds(row.removeFromLeft(buttonWidth(*button)));
        row.removeFromLeft(tokens_.integer("space.sm"));
    }
}

} // namespace daw::app
