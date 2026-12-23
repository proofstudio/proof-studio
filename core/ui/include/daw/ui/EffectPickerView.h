// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "daw/domain/project/ProjectState.h"
#include "daw/ui/DawLookAndFeel.h"
#include "daw/ui/Tokens.h"
#include "daw/ui/model/EffectChoices.h"
#include "daw/ui/model/PluginHost.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <functional>
#include <optional>
#include <vector>

namespace daw::ui
{

// The effect picker: a field where
// one types, at once, over the effects of Proof Studio, the ones used last
// and the person's plugins by family (model/EffectChoices.h). Enter takes the
// row chosen, the first by default; the arrows move it; Escape closes; a
// click takes the row under it. Opened by the « ＋ » of a strip and of the
// flux, in a call-out next to it, inside the window so the keys reach it.
class EffectPickerView final : public juce::Component, private juce::ListBoxModel, private juce::KeyListener
{
public:
    using Chosen = std::function<void(const domain::PluginRef&)>;

    EffectPickerView(const Tokens& tokens, DawLookAndFeel& lookAndFeel, PluginHost& plugins, Chosen chosen);
    ~EffectPickerView() override;

    // Opens a picker in a call-out pointing at `area` of `near`. What is
    // chosen goes to `chosen`, once; the call-out closes after.
    static void open(juce::Component& near,
                     juce::Rectangle<int> area,
                     const Tokens& tokens,
                     DawLookAndFeel& lookAndFeel,
                     PluginHost& plugins,
                     Chosen chosen);

    // What a plugin dragged from the browser carries, and what a strip or a
    // link of the flux reads back; none for anything else (a sample).
    [[nodiscard]] static juce::var dragDescription(const domain::PluginRef& ref);
    [[nodiscard]] static std::optional<domain::PluginRef> fromDrag(const juce::var& description);

    // The picker open now, if one is: for the verification, which types in
    // it as a person does.
    [[nodiscard]] static EffectPickerView* current() noexcept;

    [[nodiscard]] juce::TextEditor& field() noexcept { return field_; }
    [[nodiscard]] const std::vector<effectChoices::Row>& shown() const noexcept { return rows_; }
    // Takes the row the arrows are on, as Enter does.
    void takeChosen();

    void resized() override;
    void paint(juce::Graphics& g) override;
    bool keyPressed(const juce::KeyPress& key) override;

private:
    bool keyPressed(const juce::KeyPress& key, juce::Component* origin) override;
    int getNumRows() override;
    void paintListBoxItem(int row, juce::Graphics& g, int width, int height, bool selected) override;
    void listBoxItemClicked(int row, const juce::MouseEvent& event) override;

    void refill();
    void moveChoice(int step);
    void take(std::size_t row);

    const Tokens& tokens_;
    DawLookAndFeel& lookAndFeel_;
    PluginHost& plugins_;
    Chosen chosen_;
    std::vector<domain::PluginRef> internal_;
    std::vector<effectChoices::Installed> installed_;
    std::vector<effectChoices::Row> rows_;
    juce::TextEditor field_;
    juce::ListBox list_;
    bool taken_{false};
};

} // namespace daw::ui
