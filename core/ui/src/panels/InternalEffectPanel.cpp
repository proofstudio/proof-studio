// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/ui/panels/InternalEffectPanel.h"

#include "daw/domain/Tr.h"
#include "daw/domain/commands/PluginCommands.h"
#include "daw/domain/project/InternalEffects.h"
#include "daw/ui/FrenchSlider.h"

#include <cmath>

namespace daw::ui
{
namespace
{

const domain::InternalEffect* effectOf(const domain::ProjectState& state, domain::PluginId plugin)
{
    const auto* instance = state.findPlugin(plugin);
    if (instance == nullptr || instance->ref.format != domain::PluginRef::internalFormat)
        return nullptr;
    return domain::findInternalEffect(instance->ref.identifier);
}

juce::String text(std::string_view value)
{
    return juce::String::fromUTF8(value.data(), static_cast<int>(value.size()));
}

} // namespace

InternalEffectPanel::InternalEffectPanel(const Tokens& tokens,
                                         DawLookAndFeel& lookAndFeel,
                                         domain::CommandBus& bus,
                                         const domain::ProjectState& state,
                                         ProjectObserver& project,
                                         domain::PluginId plugin)
    : tokens_(tokens)
    , lookAndFeel_(lookAndFeel)
    , bus_(bus)
    , state_(state)
    , project_(project)
    , plugin_(plugin)
{
    setLookAndFeel(&lookAndFeel_);
    setOpaque(true);
    if (const auto* effect = effectOf(state_, plugin_); effect != nullptr)
    {
        for (const auto& parameter : effect->parameters)
        {
            auto row = std::make_unique<Row>();
            row->id = std::string{parameter.id};
            row->label.setText(tr(parameter.label), juce::dontSendNotification);
            row->label.setColour(juce::Label::textColourId, tokens_.colour("color.text.secondary"));
            auto& slider = row->slider;
            slider.setSliderStyle(juce::Slider::LinearHorizontal);
            slider.setTextBoxStyle(juce::Slider::TextBoxRight,
                                   false,
                                   tokens_.integer("metric.effect.valueWidth"),
                                   tokens_.integer("metric.effect.rowHeight"));
            slider.setRange(parameter.minimum, parameter.maximum);
            // Frequencies and times read on a log scale, as on a console.
            if (parameter.unit == "Hz" || parameter.unit == "ms")
                slider.setSkewFactorFromMidPoint(
                    std::sqrt(std::max(parameter.minimum, 1e-3) * parameter.maximum));
            slider.setTextValueSuffix(" " + text(parameter.unit));
            slider.setNumDecimalPlacesToDisplay(parameter.unit == "Hz" || parameter.unit == "ms" ? 0 : 1);
            writeFrench(slider);
            slider.setDoubleClickReturnValue(true, parameter.defaultValue);
            const auto id = row->id;
            slider.onDragStart = [this, label = parameter.label]
            { gesture_ = bus_.beginGesture(tr("réglage : {1}", tr(label))); };
            slider.onValueChange = [this, id, &slider]
            {
                domain::ExecuteOptions options{};
                options.gesture = gesture_;
                static_cast<void>(bus_.execute(
                    std::make_unique<domain::SetPluginParameter>(plugin_, id, slider.getValue()), options));
            };
            slider.onDragEnd = [this] { endGesture(); };
            addAndMakeVisible(row->label);
            addAndMakeVisible(row->slider);
            rows_.push_back(std::move(row));
        }
    }
    refresh();
    project_.addChangeListener(this);
    const auto rows = static_cast<int>(rows_.size());
    setSize(tokens_.integer("metric.effect.width"),
            rows * tokens_.integer("metric.effect.rowHeight") + 2 * tokens_.integer("space.md"));
}

InternalEffectPanel::~InternalEffectPanel()
{
    endGesture();
    project_.removeChangeListener(this);
    setLookAndFeel(nullptr);
}

std::string InternalEffectPanel::title() const
{
    const auto* effect = effectOf(state_, plugin_);
    return effect != nullptr ? std::string{tr(effect->name)} : std::string{};
}

juce::Slider* InternalEffectPanel::slider(std::string_view parameterId) const
{
    for (const auto& row : rows_)
        if (row->id == parameterId)
            return &row->slider;
    return nullptr;
}

// No title of its own: its window's bar says it (a title once).
void InternalEffectPanel::paint(juce::Graphics& g)
{
    g.fillAll(tokens_.colour("color.surface.panel"));
}

void InternalEffectPanel::resized()
{
    auto area = getLocalBounds().reduced(tokens_.integer("space.md"));
    for (const auto& row : rows_)
    {
        auto line = area.removeFromTop(tokens_.integer("metric.effect.rowHeight"));
        row->label.setBounds(line.removeFromLeft(tokens_.integer("metric.effect.labelWidth")));
        row->slider.setBounds(line);
    }
}

void InternalEffectPanel::changeListenerCallback(juce::ChangeBroadcaster*)
{
    refresh();
}

void InternalEffectPanel::refresh()
{
    const auto* instance = state_.findPlugin(plugin_);
    if (instance == nullptr)
        return;
    for (const auto& row : rows_)
        if (!row->slider.isMouseButtonDown())
            row->slider.setValue(domain::internalValue(*instance, row->id), juce::dontSendNotification);
}

void InternalEffectPanel::endGesture()
{
    if (gesture_.has_value())
        static_cast<void>(bus_.endGesture(*gesture_));
    gesture_.reset();
}

} // namespace daw::ui
