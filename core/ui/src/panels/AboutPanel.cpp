// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/ui/panels/AboutPanel.h"

#include "daw/domain/Tr.h"

#include <DawBrandData.h>

namespace daw::ui
{

AboutPanel::AboutPanel(const PanelContext& context)
    : tokens_(context.tokens)
    , lookAndFeel_(context.lookAndFeel)
    , about_(context.about)
    , titled_(context.titled)
{
    setLookAndFeel(&lookAndFeel_);
    setOpaque(true);

    // The mentions first, then every licence: one text, read-only, that can
    // be scrolled, selected and copied.
    licences_.setMultiLine(true, true);
    licences_.setReadOnly(true);
    licences_.setScrollbarsShown(true);
    licences_.setCaretVisible(false);
    licences_.setFont(lookAndFeel_.typography().sans("font.size.caption", "font.weight.regular"));
    addAndMakeVisible(licences_);
}

juce::String AboutPanel::licences() const
{
    return juce::String::fromUTF8((about_.mentions() + "\n\n" + about_.licences()).c_str());
}

juce::String AboutPanel::heading() const
{
    return juce::String::fromUTF8((about_.name() + " · " + about_.version()).c_str());
}

juce::String AboutPanel::mentions() const
{
    return juce::String::fromUTF8(about_.mentions().c_str());
}

juce::Rectangle<int> AboutPanel::textArea() const
{
    auto area = getLocalBounds();
    if (!titled_)
        area.removeFromTop(tokens_.integer("metric.panel.headerHeight"));
    return area.reduced(tokens_.integer("space.md"), tokens_.integer("space.sm"));
}

void AboutPanel::paint(juce::Graphics& g)
{
    // The licences laid out when the page is first seen, not at the opening: shaping their whole text took
    // 0.3 s in the constructor and as much at the first size, the page shown or not.
    if (!filled_)
    {
        filled_ = true;
        juce::MessageManager::callAsync(
            [self = juce::Component::SafePointer<AboutPanel>{this}]
            {
                if (self != nullptr)
                    self->licences_.setText(self->licences(), juce::dontSendNotification);
            });
    }

    g.fillAll(tokens_.colour("color.surface.panel"));

    auto area = getLocalBounds();
    if (!titled_)
    {
        auto header = area.removeFromTop(tokens_.integer("metric.panel.headerHeight"));
        g.setColour(tokens_.colour("color.border.hairline"));
        g.fillRect(header.removeFromBottom(tokens_.integer("stroke.hairline")));
        header.removeFromLeft(tokens_.integer("space.md"));
        g.setColour(tokens_.colour("color.text.tertiary"));
        g.setFont(lookAndFeel_.typography().caps("font.size.micro"));
        g.drawText(tr("À PROPOS"), header, juce::Justification::centredLeft, false);
    }

    auto text = textArea();

    // The word « proof », the brand's second logo, drawn from the font as
    // outlines (assets/marque), at the head of the page.
    const auto word =
        juce::ImageCache::getFromMemory(DawBrandData::proofmot_png, DawBrandData::proofmot_pngSize);
    if (word.isValid())
    {
        const auto height = tokens_.integer("metric.about.wordHeight");
        const auto width = juce::roundToInt(static_cast<float>(word.getWidth()) * static_cast<float>(height) /
                                            static_cast<float>(std::max(1, word.getHeight())));
        g.drawImage(
            word, text.removeFromTop(height).withWidth(width).toFloat(), juce::RectanglePlacement::xLeft);
        text.removeFromTop(tokens_.integer("space.sm"));
    }

    const auto title = lookAndFeel_.typography().sans("font.size.title", "font.weight.semibold");
    g.setColour(tokens_.colour("color.text.primary"));
    g.setFont(title);
    g.drawText(
        heading(), text.removeFromTop(juce::roundToInt(title.getHeight())), juce::Justification::left, true);

    const auto caption = lookAndFeel_.typography().sans("font.size.caption", "font.weight.regular");
    g.setColour(tokens_.colour("color.text.secondary"));
    g.setFont(caption);
    g.drawText(juce::String::fromUTF8((tr("commit {1} · bêta, version d'essai", about_.commit())).c_str()),
               text.removeFromTop(juce::roundToInt(caption.getHeight())),
               juce::Justification::left,
               true);
}

void AboutPanel::resized()
{
    auto text = textArea();
    const auto title = lookAndFeel_.typography().sans("font.size.title", "font.weight.semibold");
    const auto caption = lookAndFeel_.typography().sans("font.size.caption", "font.weight.regular");
    text.removeFromTop(tokens_.integer("metric.about.wordHeight") + tokens_.integer("space.sm"));
    text.removeFromTop(juce::roundToInt(title.getHeight() + caption.getHeight()) +
                       tokens_.integer("space.sm"));
    licences_.setBounds(text);
}

} // namespace daw::ui
