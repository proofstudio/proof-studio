// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "daw/ui/Tokens.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <memory>
#include <vector>

namespace daw::app
{

// The house controls in each of their states, side by side, drawn by Proof's look: the sheet a
// change to the common components is judged on (criterion C8).
// Built off the screen by --verify-captures and photographed; the states are forced on controls
// no hand touches. The keyboard focus cannot be forced off the screen: it is not on this sheet.
class AuditSheetView final : public juce::Component
{
public:
    explicit AuditSheetView(const ui::Tokens& tokens);

    void paint(juce::Graphics& g) override;
    void resized() override;

private:
    juce::Label& label(const juce::String& text);
    template <typename Control>
    Control& own(std::unique_ptr<Control> control);

    const ui::Tokens& tokens_;
    std::vector<std::unique_ptr<juce::Component>> owned_;
    std::vector<juce::Label*> heads_;
    std::vector<juce::Label*> names_;
    std::vector<std::vector<juce::Component*>> cells_; // a column per state, a control per row
};

} // namespace daw::app
