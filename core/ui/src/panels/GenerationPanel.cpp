// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/ui/panels/GenerationPanel.h"

#include "daw/domain/Tr.h"

#include <algorithm>

namespace daw::ui
{
GenerationPanel::GenerationPanel(const Tokens& tokens, DawLookAndFeel& lookAndFeel)
    : tokens_(tokens)
    , lookAndFeel_(lookAndFeel)
{
    setLookAndFeel(&lookAndFeel_);
    setOpaque(true); // paint() fills the whole rectangle: what is behind is never painted

    field_.setFont(lookAndFeel_.typography().sans("font.size.caption", "font.weight.regular"));
    field_.setTabKeyUsedAsCharacter(false);
    field_.setMultiLine(false);
    field_.setReturnKeyStartsNewLine(false);
    field_.onKey = [this](const juce::KeyPress& key) { return onKey && onKey(key); };
    addAndMakeVisible(field_);

    previous_.setButtonText(juce::String::fromUTF8(u8"◀"));
    previous_.setTooltip(tr("La variante précédente (Alt + molette)"));
    previous_.onClick = [this]
    {
        if (onVariant)
            onVariant(-1);
    };
    addChildComponent(previous_);

    next_.setButtonText(juce::String::fromUTF8(u8"▶"));
    next_.setTooltip(tr("Une autre variante (Alt + molette)"));
    next_.onClick = [this]
    {
        if (onVariant)
            onVariant(+1);
    };
    addChildComponent(next_);

    details_.setTooltip(tr("Ce que le générateur a choisi, en détail"));
    details_.onClick = [this] { setDetailsOpen(!detailsOpen_); };
    addChildComponent(details_);

    listen_.setTooltip(tr("Joue la proposition en boucle, sans rien écrire dans le projet (Ctrl+Espace)"));
    listen_.onClick = [this]
    {
        if (onListen)
            onListen();
    };
    addAndMakeVisible(listen_);

    accept_.setButtonText(tr("Valider (Tab)"));
    accept_.setTooltip(tr("Écrit les notes grises dans le pattern. Ctrl+Z les retire."));
    accept_.onClick = [this]
    {
        if (onAccept)
            onAccept();
    };
    addAndMakeVisible(accept_);

    close_.setButtonText(tr("Fermer"));
    close_.setTooltip(tr("Ferme sans rien écrire (Échap)"));
    close_.onClick = [this]
    {
        if (onClose)
            onClose();
    };
    addAndMakeVisible(close_);

    assistant_.setButtonText(tr("Demander à ton IA"));
    assistant_.setTooltip(
        tr("Écrit ta phrase et l'endroit choisi dans le champ de ton IA ; elle part à ton Entrée"));
    assistant_.onClick = [this]
    {
        if (onAskAssistant)
            onAskAssistant();
    };
    addAndMakeVisible(assistant_);

    refreshButtons();
}

GenerationPanel::~GenerationPanel()
{
    setLookAndFeel(nullptr);
}

void GenerationPanel::open(const juce::String& example)
{
    field_.setTextToShowWhenEmpty(example, tokens_.colour("color.text.tertiary"));
    state_ = State::empty;
    shown_ = {};
    message_ = {};
    refreshButtons();
    repaint();
}

void GenerationPanel::showProposal(const Shown& shown)
{
    state_ = State::proposed;
    shown_ = shown;
    message_ = {};
    refreshButtons();
    repaint();
}

void GenerationPanel::showMessage(const juce::String& message)
{
    state_ = State::message;
    shown_ = {};
    message_ = message;
    refreshButtons();
    repaint();
}

void GenerationPanel::setListening(bool listening)
{
    listening_ = listening;
    refreshButtons();
}

void GenerationPanel::setDetailsOpen(bool open)
{
    if (open == detailsOpen_)
        return;
    detailsOpen_ = open;
    refreshButtons();
    if (onHeightChanged)
        onHeightChanged();
    resized();
    repaint();
}

int GenerationPanel::preferredHeight() const
{
    const auto rows = state_ == State::proposed && detailsOpen_ ? 4 : 3;
    return rows * tokens_.integer("metric.generation.rowHeight") + tokens_.integer("space.xs") * 2;
}

void GenerationPanel::refreshButtons()
{
    const auto proposed = state_ == State::proposed;
    accept_.setEnabled(proposed);
    listen_.setEnabled(proposed);
    listen_.setButtonText(tr(listening_ ? "■ Arrêter" : "▶ Écouter"));
    previous_.setVisible(proposed);
    next_.setVisible(proposed);
    previous_.setEnabled(proposed && shown_.rank > 0);
    details_.setVisible(proposed && shown_.details.isNotEmpty());
    details_.setButtonText(tr(detailsOpen_ ? "Détails ▾" : "Détails ▸"));
    resized();
}

juce::Rectangle<int> GenerationPanel::row(int index) const
{
    auto area = getLocalBounds().reduced(tokens_.integer("space.sm"), tokens_.integer("space.xs"));
    const auto height = tokens_.integer("metric.generation.rowHeight");
    area.removeFromTop(height * index);
    return area.removeFromTop(height);
}

void GenerationPanel::resized()
{
    const auto gap = tokens_.integer("space.xs");
    const auto buttonWidth = tokens_.integer("metric.generation.buttonWidth");
    const auto arrowWidth = tokens_.integer("metric.generation.arrowWidth");

    auto first =
        row(0).withTrimmedTop(tokens_.integer("space.xxs")).withTrimmedBottom(tokens_.integer("space.xxs"));
    close_.setBounds(first.removeFromRight(buttonWidth));
    first.removeFromRight(gap);
    accept_.setBounds(first.removeFromRight(buttonWidth));
    first.removeFromRight(gap);
    listen_.setBounds(first.removeFromRight(buttonWidth));
    first.removeFromRight(gap);
    field_.setBounds(first);

    assistant_.setBounds(row(2)
                             .removeFromRight(tokens_.integer("metric.generation.askWidth"))
                             .withTrimmedTop(tokens_.integer("space.xxs"))
                             .withTrimmedBottom(tokens_.integer("space.xxs")));
    auto status =
        row(1).withTrimmedTop(tokens_.integer("space.xxs")).withTrimmedBottom(tokens_.integer("space.xxs"));
    if (details_.isVisible())
        details_.setBounds(status.removeFromRight(buttonWidth));
    status.removeFromRight(gap);
    if (next_.isVisible())
        next_.setBounds(status.removeFromRight(arrowWidth));
    // Room for "3 / 5" between the arrows.
    status.removeFromRight(arrowWidth * 2);
    if (previous_.isVisible())
        previous_.setBounds(status.removeFromRight(arrowWidth));
}

void GenerationPanel::paint(juce::Graphics& g)
{
    g.fillAll(tokens_.colour("color.surface.raised"));
    g.setColour(tokens_.colour("color.border.hairline"));
    g.fillRect(getLocalBounds().removeFromTop(tokens_.integer("stroke.hairline")));

    auto status = row(1);
    const auto caption = lookAndFeel_.typography().sans("font.size.caption", "font.weight.regular");
    const auto strong = lookAndFeel_.typography().sans("font.size.caption", "font.weight.semibold");
    const auto gap = tokens_.integer("space.sm");

    // The right of the row belongs to the buttons.
    auto text = status;
    if (state_ == State::proposed)
    {
        const auto reserved = tokens_.integer("metric.generation.buttonWidth") +
                              tokens_.integer("metric.generation.arrowWidth") * 4 +
                              tokens_.integer("space.xs");
        text.removeFromRight(reserved);

        auto counter = status;
        counter.removeFromRight(tokens_.integer("metric.generation.buttonWidth") +
                                tokens_.integer("metric.generation.arrowWidth") +
                                tokens_.integer("space.xs"));
        counter = counter.removeFromRight(tokens_.integer("metric.generation.arrowWidth") * 2);
        g.setFont(caption);
        g.setColour(tokens_.colour("color.text.tertiary"));
        g.drawText(juce::String(shown_.rank + 1) + " / " + juce::String(shown_.drawn),
                   counter,
                   juce::Justification::centred,
                   false);
    }

    switch (state_)
    {
    case State::empty:
        g.setFont(caption);
        g.setColour(tokens_.colour("color.text.tertiary"));
        g.drawText(tr("Dis ce que tu veux entendre dans la zone, puis Entrée."),
                   text,
                   juce::Justification::centredLeft,
                   true);
        break;

    case State::message:
        g.setFont(caption);
        g.setColour(tokens_.colour("color.text.secondary"));
        g.drawText(message_, text, juce::Justification::centredLeft, true);
        break;

    case State::proposed:
    {
        g.setFont(strong);
        g.setColour(tokens_.colour("color.actor.generator"));
        const auto width =
            std::min(text.getWidth(), juce::GlyphArrangement::getStringWidthInt(strong, shown_.sentence));
        g.drawText(shown_.sentence, text.removeFromLeft(width), juce::Justification::centredLeft, true);

        juce::String aside = shown_.notice;
        if (shown_.unused.isNotEmpty())
            aside << (aside.isEmpty() ? "" : " ") << shown_.unused;
        if (aside.isNotEmpty())
        {
            text.removeFromLeft(gap);
            g.setFont(caption);
            g.setColour(tokens_.colour("color.text.tertiary"));
            g.drawText(aside, text, juce::Justification::centredLeft, true);
        }

        if (detailsOpen_)
        {
            g.setFont(lookAndFeel_.typography().sans("font.size.caption", "font.weight.regular"));
            g.setColour(tokens_.colour("color.text.secondary"));
            g.drawText(shown_.details, row(3), juce::Justification::centredLeft, true);
        }
        break;
    }
    }
}

} // namespace daw::ui
