// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "AuditSheetView.h"

#include "daw/ui/DawLookAndFeel.h"

namespace daw::app
{

AuditSheetView::AuditSheetView(const ui::Tokens& tokens)
    : tokens_{tokens}
{
    for (const auto* state : {"repos", "survol", "appui", "choisi", "désactivé"})
        heads_.push_back(&label(juce::String::fromUTF8(state)));
    for (const auto* name : {"Bouton", "Case", "Liste", "Champ", "Glissière", "Étiquette"})
        names_.push_back(&label(juce::String::fromUTF8(name)));

    for (auto state = 0; state < static_cast<int>(heads_.size()); ++state)
    {
        auto& button = own(std::make_unique<juce::TextButton>("Lecture"));
        auto& toggle = own(std::make_unique<juce::ToggleButton>(juce::String::fromUTF8(u8"Métronome")));
        ui::DawLookAndFeel::makeCheckbox(toggle);
        auto& box = own(std::make_unique<juce::ComboBox>());
        box.addItem("Lead", 1);
        box.setSelectedId(1, juce::dontSendNotification);
        auto& field = own(std::make_unique<juce::TextEditor>());
        field.setTextToShowWhenEmpty(juce::String::fromUTF8(u8"Rechercher un son"),
                                     tokens.colour("color.text.tertiary"));
        // At rest the field is empty, to show what it says when nothing is typed.
        if (state != 0)
            field.setText("kick house", false);
        auto& slider =
            own(std::make_unique<juce::Slider>(juce::Slider::LinearHorizontal, juce::Slider::NoTextBox));
        slider.setRange(0.0, 1.0);
        slider.setValue(0.7, juce::dontSendNotification);
        auto& text = own(std::make_unique<juce::Label>("", juce::String::fromUTF8(u8"−6,0 dB")));

        switch (state)
        {
        case 1:
            button.setState(juce::Button::buttonOver);
            toggle.setState(juce::Button::buttonOver);
            break;
        case 2:
            button.setState(juce::Button::buttonDown);
            toggle.setState(juce::Button::buttonDown);
            break;
        case 3:
            button.setClickingTogglesState(true);
            button.setToggleState(true, juce::dontSendNotification);
            toggle.setToggleState(true, juce::dontSendNotification);
            break;
        case 4:
            for (auto* control :
                 std::initializer_list<juce::Component*>{&button, &toggle, &box, &field, &slider, &text})
                control->setEnabled(false);
            break;
        default:
            break;
        }
        cells_.push_back({&button, &toggle, &box, &field, &slider, &text});
    }

    const auto column = tokens.integer("metric.effect.labelWidth");
    const auto row = tokens.integer("metric.transport.buttonSize") + tokens.integer("space.md");
    const auto margin = tokens.integer("space.lg");
    const auto margins = margin + margin;
    setSize(margins + column * static_cast<int>(heads_.size() + 1),
            margins + row * static_cast<int>(names_.size() + 1));
}

void AuditSheetView::paint(juce::Graphics& g)
{
    g.fillAll(tokens_.colour("color.surface.panel"));
}

void AuditSheetView::resized()
{
    const auto column = tokens_.integer("metric.effect.labelWidth");
    const auto height = tokens_.integer("metric.transport.buttonSize");
    const auto row = height + tokens_.integer("space.md");
    const auto gap = tokens_.integer("space.sm");
    const auto margin = tokens_.integer("space.lg");
    const auto cell = [&](std::size_t across, std::size_t down)
    {
        return juce::Rectangle<int>{margin + static_cast<int>(across) * column,
                                    margin + static_cast<int>(down) * row,
                                    column - gap,
                                    height};
    };
    for (std::size_t across = 0; across < heads_.size(); ++across)
        heads_[across]->setBounds(cell(across + 1, 0));
    for (std::size_t down = 0; down < names_.size(); ++down)
    {
        names_[down]->setBounds(cell(0, down + 1));
        for (std::size_t across = 0; across < cells_.size(); ++across)
            cells_[across][down]->setBounds(cell(across + 1, down + 1));
    }
}

juce::Label& AuditSheetView::label(const juce::String& text)
{
    auto& made = own(std::make_unique<juce::Label>("", text));
    made.setColour(juce::Label::textColourId, tokens_.colour("color.text.tertiary"));
    return made;
}

template <typename Control>
Control& AuditSheetView::own(std::unique_ptr<Control> control)
{
    auto& kept = *control;
    addAndMakeVisible(kept);
    owned_.push_back(std::move(control));
    return kept;
}

} // namespace daw::app
