// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/ui/EffectPickerView.h"

#include "daw/domain/Tr.h"
#include "daw/domain/project/InternalEffects.h"

#include <algorithm>

namespace daw::ui
{
namespace
{

EffectPickerView* opened = nullptr;

juce::String text(const std::string& value)
{
    return juce::String::fromUTF8(value.c_str());
}

} // namespace

EffectPickerView::EffectPickerView(const Tokens& tokens,
                                   DawLookAndFeel& lookAndFeel,
                                   PluginHost& plugins,
                                   Chosen chosen)
    : tokens_(tokens)
    , lookAndFeel_(lookAndFeel)
    , plugins_(plugins)
    , chosen_(std::move(chosen))
{
    opened = this;
    setLookAndFeel(&lookAndFeel_);

    for (const auto& effect : domain::internalEffects())
        internal_.push_back(domain::PluginRef{std::string{domain::PluginRef::internalFormat},
                                              std::string{effect.identifier},
                                              std::string{effect.name}});
    for (const auto& ref : plugins_.available())
        if (plugins_.isInstalled(ref) && !plugins_.isInstrument(ref))
            installed_.push_back(effectChoices::Installed{ref, plugins_.familyOf(ref)});

    lookAndFeel_.styleField(field_, tr("Chercher un effet : égaliseur, reverb…"));
    field_.setMultiLine(false);
    field_.setReturnKeyStartsNewLine(false);
    field_.onTextChange = [this] { refill(); };
    field_.onReturnKey = [this] { takeChosen(); };
    field_.onEscapeKey = [this]
    {
        if (auto* box = findParentComponentOfClass<juce::CallOutBox>(); box != nullptr)
            box->dismiss();
    };
    // The arrows of the field move the choice in the list.
    field_.addKeyListener(this);
    addAndMakeVisible(field_);

    list_.setModel(this);
    list_.setRowHeight(tokens_.integer("metric.picker.rowHeight"));
    list_.setColour(juce::ListBox::backgroundColourId, tokens_.colour("color.surface.panel"));
    addAndMakeVisible(list_);

    setSize(tokens_.integer("metric.picker.width"), tokens_.integer("metric.picker.height"));
    refill();
}

EffectPickerView::~EffectPickerView()
{
    if (opened == this)
        opened = nullptr;
    field_.removeKeyListener(this);
    list_.setModel(nullptr);
    setLookAndFeel(nullptr);
}

void EffectPickerView::open(juce::Component& near,
                            juce::Rectangle<int> area,
                            const Tokens& tokens,
                            DawLookAndFeel& lookAndFeel,
                            PluginHost& plugins,
                            Chosen chosen)
{
    // Inside the window, not on the desktop of its own: the keys typed go to
    // the window that has them, and the verification finds the picker there.
    auto* top = near.getTopLevelComponent();
    auto picker = std::make_unique<EffectPickerView>(tokens, lookAndFeel, plugins, std::move(chosen));
    auto* field = &picker->field();
    const auto pointed = top != nullptr ? top->getLocalArea(&near, area) : area;
    auto& box = juce::CallOutBox::launchAsynchronously(std::move(picker), pointed, top);
    juce::ignoreUnused(box);
    field->grabKeyboardFocus();
}

juce::var EffectPickerView::dragDescription(const domain::PluginRef& ref)
{
    auto* plugin = new juce::DynamicObject();
    plugin->setProperty("format", text(ref.format));
    plugin->setProperty("identifier", text(ref.identifier));
    plugin->setProperty("name", text(ref.name));
    auto* wrapped = new juce::DynamicObject();
    wrapped->setProperty("plugin", juce::var{plugin});
    return juce::var{wrapped};
}

std::optional<domain::PluginRef> EffectPickerView::fromDrag(const juce::var& description)
{
    const auto plugin = description.getProperty("plugin", {});
    if (!plugin.isObject())
        return std::nullopt;
    domain::PluginRef ref{plugin.getProperty("format", {}).toString().toStdString(),
                          plugin.getProperty("identifier", {}).toString().toStdString(),
                          plugin.getProperty("name", {}).toString().toStdString()};
    if (ref.format.empty() || ref.identifier.empty())
        return std::nullopt;
    return ref;
}

EffectPickerView* EffectPickerView::current() noexcept
{
    return opened;
}

void EffectPickerView::refill()
{
    rows_ =
        effectChoices::rows(internal_, plugins_.recentEffects(), installed_, field_.getText().toStdString());
    list_.updateContent();
    const auto first = effectChoices::firstChoice(rows_);
    if (first.has_value())
        list_.selectRow(static_cast<int>(*first));
    else
        list_.deselectAllRows();
    list_.repaint();
}

void EffectPickerView::moveChoice(int step)
{
    auto row = list_.getSelectedRow();
    for (auto tries = 0; tries < static_cast<int>(rows_.size()); ++tries)
    {
        row += step;
        if (row < 0 || row >= static_cast<int>(rows_.size()))
            return;
        if (!rows_[static_cast<std::size_t>(row)].heading)
        {
            list_.selectRow(row);
            return;
        }
    }
}

void EffectPickerView::takeChosen()
{
    const auto row = list_.getSelectedRow();
    if (row >= 0 && row < static_cast<int>(rows_.size()))
        take(static_cast<std::size_t>(row));
}

void EffectPickerView::take(std::size_t row)
{
    if (taken_ || row >= rows_.size() || rows_[row].heading)
        return;
    taken_ = true;
    const auto ref = rows_[row].ref;
    plugins_.effectUsed(ref);
    if (chosen_)
        chosen_(ref);
    if (auto* box = findParentComponentOfClass<juce::CallOutBox>(); box != nullptr)
        box->dismiss();
}

bool EffectPickerView::keyPressed(const juce::KeyPress& key)
{
    if (key == juce::KeyPress::downKey)
    {
        moveChoice(1);
        return true;
    }
    if (key == juce::KeyPress::upKey)
    {
        moveChoice(-1);
        return true;
    }
    return false;
}

bool EffectPickerView::keyPressed(const juce::KeyPress& key, juce::Component* origin)
{
    juce::ignoreUnused(origin);
    return keyPressed(key);
}

void EffectPickerView::resized()
{
    auto area = getLocalBounds().reduced(tokens_.integer("space.xs"));
    field_.setBounds(area.removeFromTop(tokens_.integer("metric.picker.fieldHeight")));
    area.removeFromTop(tokens_.integer("space.xs"));
    list_.setBounds(area);
}

void EffectPickerView::paint(juce::Graphics& g)
{
    g.fillAll(tokens_.colour("color.surface.panel"));
}

int EffectPickerView::getNumRows()
{
    return static_cast<int>(rows_.size());
}

void EffectPickerView::paintListBoxItem(int row, juce::Graphics& g, int width, int height, bool selected)
{
    if (row < 0 || row >= static_cast<int>(rows_.size()))
        return;
    const auto& shown = rows_[static_cast<std::size_t>(row)];
    auto area = juce::Rectangle<int>{0, 0, width, height}.reduced(tokens_.integer("space.sm"), 0);
    if (shown.heading)
    {
        g.setColour(tokens_.colour("color.text.tertiary"));
        g.setFont(lookAndFeel_.typography().caps("font.size.micro"));
        g.drawText(Typography::capitals(text(shown.text)), area, juce::Justification::bottomLeft, true);
        return;
    }
    if (selected)
    {
        g.setColour(tokens_.colour("color.state.selected"));
        g.fillRect(0, 0, width, height);
    }
    g.setColour(tokens_.colour("color.text.primary"));
    g.setFont(lookAndFeel_.typography().sans("font.size.body", "font.weight.regular"));
    g.drawText(text(shown.text), area, juce::Justification::centredLeft, true);
}

void EffectPickerView::listBoxItemClicked(int row, const juce::MouseEvent& event)
{
    juce::ignoreUnused(event);
    if (row >= 0)
        take(static_cast<std::size_t>(row));
}

} // namespace daw::ui
