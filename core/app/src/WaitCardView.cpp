// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "WaitCardView.h"

#include "daw/domain/Tr.h"

namespace daw::app
{

WaitCardView::WaitCardView(const ui::Tokens& tokens, const ui::Typography& typography)
    : tokens_(tokens)
    , typography_(typography)
    , ring_(*this, tokens)
    , cancel_(tr("Annuler"))
{
    setOpaque(false);
    cancel_.setWantsKeyboardFocus(false);
    cancel_.onClick = [this]
    {
        if (onCancel)
            onCancel();
    };
    addAndMakeVisible(cancel_);
    setVisible(false);
}

void WaitCardView::begin(const juce::String& title)
{
    title_ = title;
    detail_.clear();
    done_.reset();
    cancel_.setEnabled(true);
    ring_.start();
    setVisible(true);
    toFront(false);
    repaint();
}

void WaitCardView::update(const juce::String& title, const juce::String& detail, std::optional<double> done)
{
    if (title == title_ && detail == detail_ && done == done_)
        return;
    title_ = title;
    detail_ = detail;
    done_ = done;
    repaint();
}

void WaitCardView::end()
{
    ring_.stop();
    setVisible(false);
}

int WaitCardView::preferredHeight(const ui::Tokens& tokens)
{
    return tokens.integer("space.md") * 2 + tokens.integer("metric.row.large") * 2;
}

void WaitCardView::paint(juce::Graphics& g)
{
    const auto card = getLocalBounds().toFloat();
    const auto corner = tokens_.number("radius.lg");
    const auto line = tokens_.number("stroke.hairline");
    g.setColour(tokens_.colour("color.surface.raised"));
    g.fillRoundedRectangle(card, corner);
    g.setColour(tokens_.colour("color.border.strong"));
    g.drawRoundedRectangle(card.reduced(line * 0.5f), corner, line);

    ring_.paint(g, ringArea_, done_);

    auto text = textArea_;
    const auto half = text.getHeight() / 2;
    g.setColour(tokens_.colour("color.text.primary"));
    g.setFont(typography_.sans("font.size.label", "font.weight.semibold"));
    g.drawText(title_, text.removeFromTop(half), juce::Justification::bottomLeft, true);

    const auto small = typography_.sans("font.size.caption", "font.weight.regular");
    const auto clock = typography_.mono("font.size.caption", "font.weight.regular");
    const auto clockWidth = juce::GlyphArrangement::getStringWidthInt(clock, "00 min 00 s");
    ring_.paintElapsed(g, text.removeFromRight(clockWidth), clock, juce::Justification::topRight);
    g.setColour(tokens_.colour("color.text.tertiary"));
    g.setFont(small);
    g.drawText(detail_, text, juce::Justification::topLeft, true);
}

void WaitCardView::resized()
{
    auto area = getLocalBounds().reduced(tokens_.integer("space.md"));
    const auto ring = tokens_.integer("metric.wait.ringCard");
    ringArea_ = area.removeFromLeft(ring).withSizeKeepingCentre(ring, ring);
    area.removeFromLeft(tokens_.integer("space.md"));
    const auto button =
        juce::GlyphArrangement::getStringWidthInt(typography_.sans("font.size.body", "font.weight.regular"),
                                                  cancel_.getButtonText()) +
        tokens_.integer("space.md") * 2;
    cancel_.setBounds(
        area.removeFromRight(button).withSizeKeepingCentre(button, tokens_.integer("metric.row.small")));
    area.removeFromRight(tokens_.integer("space.md"));
    textArea_ = area;
}

} // namespace daw::app
