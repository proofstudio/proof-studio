// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "AppShellView.h"

#include "WaitCardView.h"
#include "daw/ui/Band.h"
#include "daw/ui/DawLookAndFeel.h"

#include <utility>

namespace daw::app
{

AppShellView::AppShellView(const ui::Tokens& tokens,
                           std::unique_ptr<ui::TitleBarView> titleBar,
                           std::unique_ptr<juce::Component> content)
    : tokens_(tokens)
    , titleBar_(std::move(titleBar))
    , content_(std::move(content))
{
    // The workspace under the whole window, the transport across the band at its head; the menus and
    // the window's buttons on the band's two ends, each out of the other's way.
    addAndMakeVisible(*content_);
    addAndMakeVisible(*titleBar_);
    addAndMakeVisible(titleBar_->windowButtons());
    // What the word offers (« Relancer »): the one part of it that takes a click.
    addChildComponent(statusButton_);
    ui::DawLookAndFeel::makeGhost(statusButton_);
    statusButton_.onClick = [this]
    {
        // The action may change the word, and with it this very function: a copy runs.
        if (const auto run = titleBar_->statusAction().run)
            run();
    };
    titleBar_->onStatusChanged = [this]
    {
        repaint(saidArea_);
        placeStatus();
        repaint(saidArea_);
    };
}

int AppShellView::statusButtonWidth() const
{
    const auto& label = titleBar_->statusAction().label;
    return label.isEmpty() ? 0
                           : juce::GlyphArrangement::getStringWidthInt(titleBar_->statusFont(), label) +
                                 tokens_.integer("space.md") * 2;
}

juce::Rectangle<int> AppShellView::statusArea() const
{
    const auto& said = titleBar_->status();
    if (said.isEmpty())
        return {};
    const auto gap = tokens_.integer("metric.page.gap");
    const auto width = juce::jmin(getWidth() - gap * 2,
                                  juce::GlyphArrangement::getStringWidthInt(titleBar_->statusFont(), said) +
                                      tokens_.integer("space.md") * 2 + statusButtonWidth());
    return {(getWidth() - width) / 2,
            gap * 2 + tokens_.integer("metric.transport.height"),
            width,
            tokens_.integer("metric.row.small")};
}

void AppShellView::placeStatus()
{
    saidArea_ = statusArea();
    const auto width = statusButtonWidth();
    statusButton_.setVisible(width > 0 && !saidArea_.isEmpty());
    statusButton_.setButtonText(titleBar_->statusAction().label);
    statusButton_.setBounds(saidArea_.withTrimmedLeft(saidArea_.getWidth() - width));
}

void AppShellView::paintOverChildren(juce::Graphics& g)
{
    const auto area = statusArea();
    if (area.isEmpty())
        return;
    const auto whole = area.toFloat();
    const auto corner = whole.getHeight() * 0.5f;
    const auto line = tokens_.number("stroke.hairline");
    g.setColour(tokens_.colour("color.surface.raised"));
    g.fillRoundedRectangle(whole, corner);
    g.setColour(tokens_.colour("color.border.strong"));
    g.drawRoundedRectangle(whole.reduced(line * 0.5f), corner, line);
    g.setColour(tokens_.colour("color.text.primary"));
    g.setFont(titleBar_->statusFont());
    g.drawText(titleBar_->status(),
               area.withTrimmedRight(statusButtonWidth()).reduced(tokens_.integer("space.md"), 0),
               juce::Justification::centred,
               true);
    // The pill is painted over the children, the button among them: it is drawn again, on the pill.
    if (statusButton_.isVisible())
    {
        juce::Graphics::ScopedSaveState state{g};
        g.setOrigin(statusButton_.getPosition());
        statusButton_.paintEntireComponent(g, false);
    }
}

void AppShellView::setOverlay(juce::Component& overlay)
{
    overlay_ = juce::Component::SafePointer<juce::Component>{&overlay};
    addChildComponent(overlay);
    overlay.setBounds(getLocalBounds());
}

void AppShellView::setWaitCard(juce::Component& card)
{
    waitCard_ = juce::Component::SafePointer<juce::Component>{&card};
    addChildComponent(card);
    resized();
}

void AppShellView::setNextCard(NextCardView& card)
{
    nextCard_ = juce::Component::SafePointer<NextCardView>{&card};
    addChildComponent(card);
    card.onResized = [this] { resized(); };
    resized();
}

void AppShellView::resized()
{
    content_->setBounds(getLocalBounds());
    if (overlay_ != nullptr)
        overlay_->setBounds(getLocalBounds());
    const auto band = tokens_.integer("metric.transport.height");
    const auto gap = tokens_.integer("metric.page.gap");
    if (waitCard_ != nullptr)
    {
        const auto width = juce::jmin(getWidth() - gap * 2, tokens_.integer("metric.wait.cardWidth"));
        waitCard_->setBounds(
            (getWidth() - width) / 2, gap * 2 + band, width, WaitCardView::preferredHeight(tokens_));
    }
    if (nextCard_ != nullptr)
    {
        const auto room = nextCard_->preferredBounds();
        const auto width = juce::jmin(getWidth() - gap * 2, room.getWidth());
        // Under the line the transport says things on (statusArea), which is painted over every page.
        nextCard_->setBounds((getWidth() - width) / 2,
                             gap * 3 + band + tokens_.integer("metric.row.small"),
                             width,
                             room.getHeight());
    }
    const auto edges = ui::bandEdges(tokens_, getWidth(), titleBar_->workspacesOffered());
    titleBar_->setBounds(gap, gap, edges.left, band);
    titleBar_->windowButtons().setBounds(getWidth() - gap - edges.buttons, gap, edges.buttons, band);
    placeStatus();
}

bool AppShellView::keyPressed(const juce::KeyPress& key)
{
    const auto mods = key.getModifiers();
    if (!mods.isCommandDown() || mods.isAltDown())
        return false;

    const auto code = juce::CharacterFunctions::toLowerCase(static_cast<juce::juce_wchar>(key.getKeyCode()));
    auto item = 0;

    if (code == 'n' && !mods.isShiftDown())
        item = ui::TitleBarView::newItem;
    else if (code == 'o' && !mods.isShiftDown())
        item = ui::TitleBarView::openItem;
    else if (code == 's')
        item = mods.isShiftDown() ? ui::TitleBarView::saveAsItem : ui::TitleBarView::saveItem;

    if (item == 0)
        return false;

    titleBar_->runMenuItem(item);
    return true;
}

} // namespace daw::app
