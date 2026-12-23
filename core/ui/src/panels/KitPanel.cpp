// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/ui/panels/KitPanel.h"

#include "daw/domain/Numbers.h"
#include "daw/domain/Tr.h"
#include "daw/ui/FrenchSlider.h"

#include <algorithm>

namespace daw::ui
{
namespace
{

juce::String text(const std::string& value)
{
    return juce::String::fromUTF8(value.c_str());
}

std::string fileOf(const std::string& path)
{
    const auto slash = path.find_last_of("/\\");
    return slash == std::string::npos ? path : path.substr(slash + 1);
}

} // namespace

KitPanel::KitPanel(const PanelContext& context)
    : tokens_(context.tokens)
    , lookAndFeel_(context.lookAndFeel)
    , kit_(context.kit)
    , titled_(context.titled)
{
    setOpaque(true);
    kit_.addChangeListener(this);

    const auto button =
        [this](juce::TextButton& which, const juce::String& label, std::function<void()> click)
    {
        which.setButtonText(label);
        which.onClick = std::move(click);
        addAndMakeVisible(which);
    };
    button(measure_, tr("Mesurer mes samples"), [this] { measure(); });
    button(compose_, tr("Composer un kit"), [this] { compose(); });
    button(listen_, tr("Écouter"), [this] { listen(); });
    button(stop_, "Stop", [this] { kit_.stop(); });
    button(pose_, tr("Poser le kit"), [this] { static_cast<void>(pose()); });
    button(direction_,
           tr("Axes de la direction"),
           [this]
           {
               axesFromDirection_ = true;
               setAxes(kit_.directionAxes());
           });

    const auto axis = [this](juce::Label& label, juce::Slider& slider, const juce::String& name)
    {
        label.setText(name, juce::dontSendNotification);
        label.setColour(juce::Label::textColourId, tokens_.colour("color.text.secondary"));
        addAndMakeVisible(label);
        slider.setSliderStyle(juce::Slider::LinearHorizontal);
        slider.setTextBoxStyle(juce::Slider::TextBoxRight,
                               false,
                               tokens_.integer("metric.kit.valueWidth"),
                               tokens_.integer("metric.kit.rowHeight"));
        slider.setRange(-2.0, 2.0, 0.1);
        writeFrench(slider);
        slider.setValue(0.0, juce::dontSendNotification);
        // Any value the hand sets, dragged, wheeled or typed (the wheel and the box did not count,
        // and « Composer un kit » put the direction's back). setAxes writes without a notification.
        slider.onValueChange = [this] { axesFromDirection_ = false; };
        addAndMakeVisible(slider);
    };
    axis(brightLabel_, bright_, tr("sombre ↔ brillant"));
    axis(ampleLabel_, ample_, tr("sec ↔ ample"));
    axis(dirtyLabel_, dirty_, tr("propre ↔ saturé"));

    status_.setColour(juce::Label::textColourId, tokens_.colour("color.text.tertiary"));
    addAndMakeVisible(status_);
    setAxes(kit_.directionAxes());
    refresh();
}

KitPanel::~KitPanel()
{
    kit_.removeChangeListener(this);
}

void KitPanel::changeListenerCallback(juce::ChangeBroadcaster* source)
{
    if (source == &kit_)
        refresh();
}

void KitPanel::refresh()
{
    auto line = text(kit_.status());
    if (kit_.stage() == KitHost::Stage::indexing)
        line += juce::String{" " + domain::percent(juce::roundToInt(kit_.progress() * 100.0))};
    status_.setText(line, juce::dontSendNotification);
    measure_.setButtonText(tr(kit_.stage() == KitHost::Stage::indexing ? "Annuler" : "Mesurer mes samples"));
    const bool ready = kit_.stage() == KitHost::Stage::ready;
    compose_.setEnabled(ready && kit_.librarySize() > 0);
    listen_.setEnabled(kit_.kit() != nullptr);
    pose_.setEnabled(kit_.kit() != nullptr && !kit_.kit()->picks.empty());
    // « Partir d'un kit »: the starting drums are laid down with it.
    pose_.setButtonText(tr(kit_.startsFromKit() ? "Poser kit et batterie" : "Poser le kit"));
    repaint();
}

void KitPanel::measure()
{
    if (kit_.stage() == KitHost::Stage::indexing)
        kit_.cancel();
    else
        kit_.index();
}

void KitPanel::compose()
{
    if (axesFromDirection_)
        setAxes(kit_.directionAxes());
    kit_.choose(axes());
}

void KitPanel::listen()
{
    kit_.preview();
}

void KitPanel::listenTo(std::size_t pick)
{
    kit_.listenTo(pick);
}

bool KitPanel::pose()
{
    return kit_.pose();
}

void KitPanel::setAxes(const domain::kit::Axes& axes)
{
    bright_.setValue(axes.bright, juce::dontSendNotification);
    ample_.setValue(axes.ample, juce::dontSendNotification);
    dirty_.setValue(axes.dirty, juce::dontSendNotification);
}

domain::kit::Axes KitPanel::axes() const
{
    return {bright_.getValue(), ample_.getValue(), dirty_.getValue()};
}

std::vector<std::string> KitPanel::shown() const
{
    std::vector<std::string> lines;
    if (const auto* kit = kit_.kit(); kit != nullptr)
    {
        for (const auto& pick : kit->picks)
        {
            std::string line =
                std::string{domain::kit::nameOf(pick.role)} + domain::colon() + fileOf(pick.path);
            for (const auto& reason : pick.reasons)
                line += " · " + reason;
            lines.push_back(line);
        }
        for (const auto& missing : kit->missing)
            lines.push_back(tr("manque : {1}", missing));
    }
    return lines;
}

juce::Rectangle<int> KitPanel::listArea() const
{
    // Under the status line, wherever resized() put it: the buttons take as
    // many rows as the width asks, and the list covered the line.
    return getLocalBounds()
        .reduced(tokens_.integer("space.sm"), 0)
        .withTop(status_.getBottom() + 2 * tokens_.integer("space.xs"));
}

void KitPanel::resized()
{
    auto area = getLocalBounds().reduced(tokens_.integer("space.sm"), 0);
    if (!titled_)
        area.removeFromTop(tokens_.integer("metric.panel.headerHeight"));
    const auto row = tokens_.integer("metric.kit.rowHeight");
    const auto gap = tokens_.integer("space.xs");
    const auto label = tokens_.integer("metric.kit.labelWidth");
    const auto buttonWidth = tokens_.integer("metric.kit.buttonWidth");
    area.removeFromTop(gap);

    // The buttons go on as many rows as the width asks: squeezed onto one, the
    // last was cut to nothing in a narrow window.
    const auto perRow = std::max(1, (area.getWidth() + gap) / (buttonWidth + gap));
    auto buttons = area.removeFromTop(row);
    auto placed = 0;
    for (auto* button : {&measure_, &compose_, &listen_, &stop_, &pose_})
    {
        if (placed > 0 && placed % perRow == 0)
        {
            area.removeFromTop(gap);
            buttons = area.removeFromTop(row);
        }
        button->setBounds(buttons.removeFromLeft(buttonWidth));
        buttons.removeFromLeft(gap);
        ++placed;
    }
    area.removeFromTop(gap);

    for (auto [name, slider] :
         {std::pair{&brightLabel_, &bright_}, {&ampleLabel_, &ample_}, {&dirtyLabel_, &dirty_}})
    {
        auto line = area.removeFromTop(row);
        name->setBounds(line.removeFromLeft(label));
        slider->setBounds(line);
        area.removeFromTop(gap);
    }
    direction_.setBounds(area.removeFromTop(row).removeFromLeft(buttonWidth));
    area.removeFromTop(gap);
    status_.setBounds(area.removeFromTop(row));
}

void KitPanel::paint(juce::Graphics& g)
{
    g.fillAll(tokens_.colour("color.surface.sunken"));
    if (!titled_)
    {
        auto header = getLocalBounds().removeFromTop(tokens_.integer("metric.panel.headerHeight"));
        g.setColour(tokens_.colour("color.surface.panel"));
        g.fillRect(header);
        header.removeFromLeft(tokens_.integer("space.md"));
        g.setColour(tokens_.colour("color.text.tertiary"));
        g.setFont(lookAndFeel_.typography().caps("font.size.micro"));
        g.drawText("KIT", header, juce::Justification::centredLeft);
    }

    // The elements, each with why; a click listens to one alone.
    auto area = listArea();
    const auto pickHeight = tokens_.integer("metric.kit.pickHeight");
    const auto* kit = kit_.kit();
    if (kit == nullptr)
        return;
    for (const auto& pick : kit->picks)
    {
        auto line = area.removeFromTop(pickHeight);
        g.setColour(tokens_.colour("color.surface.raised"));
        const auto inset = tokens_.integer("space.xxs");
        g.fillRect(line.withTrimmedTop(inset).withTrimmedBottom(inset));
        line.removeFromLeft(tokens_.integer("space.sm"));
        auto top = line.removeFromTop(line.getHeight() / 2);
        g.setColour(tokens_.colour("color.text.primary"));
        g.setFont(lookAndFeel_.typography().sans("font.size.body", "font.weight.semibold"));
        g.drawText(text(std::string{domain::kit::nameOf(pick.role)} + " · " + fileOf(pick.path)),
                   top,
                   juce::Justification::centredLeft,
                   true);
        std::string why;
        for (const auto& reason : pick.reasons)
            why += (why.empty() ? "" : " · ") + reason;
        g.setColour(tokens_.colour("color.text.tertiary"));
        g.setFont(lookAndFeel_.typography().sans("font.size.caption", "font.weight.regular"));
        g.drawText(text(why), line, juce::Justification::centredLeft, true);
    }
    for (const auto& missing : kit->missing)
    {
        g.setColour(tokens_.colour("color.accent.danger"));
        g.drawText(text(tr("manque : {1}", missing)),
                   area.removeFromTop(tokens_.integer("metric.kit.rowHeight")),
                   juce::Justification::centredLeft,
                   true);
    }
}

void KitPanel::mouseDown(const juce::MouseEvent& event)
{
    const auto* kit = kit_.kit();
    const auto area = listArea();
    if (kit == nullptr || !area.contains(event.getPosition()))
        return;
    const auto index =
        static_cast<std::size_t>((event.y - area.getY()) / tokens_.integer("metric.kit.pickHeight"));
    if (index < kit->picks.size())
        listenTo(index);
}

} // namespace daw::ui
