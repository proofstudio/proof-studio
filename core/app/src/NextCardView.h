// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "daw/ui/Tokens.h"
#include "daw/ui/Typography.h"
#include "daw/ui/model/FirstMelody.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <functional>
#include <memory>
#include <vector>

namespace daw::app
{

// What comes after a chapter of « Montre-moi »: a sentence, its buttons, and it stays until one
// is pressed. Placed by AppShellView where the card of a wait is. The guide's own card takes no click; this
// one is not the guide, which is over when it shows.
class NextCardView final : public juce::Component
{
public:
    NextCardView(const ui::Tokens& tokens, const ui::Typography& typography);

    // Shown until a button is pressed: the card is gone first, then `taken` runs with the button's rank.
    void offer(ui::firstMelody::Card card, std::function<void(std::size_t)> taken);
    void close();

    // The room its words and buttons ask.
    [[nodiscard]] juce::Rectangle<int> preferredBounds() const;
    std::function<void()> onResized; // the host places it again

    [[nodiscard]] const ui::firstMelody::Card& card() const noexcept { return card_; }
    [[nodiscard]] juce::TextButton& button(std::size_t rank) { return *buttons_.at(rank); }

    void paint(juce::Graphics& g) override;
    void resized() override;

private:
    [[nodiscard]] juce::Font titleFont() const;
    [[nodiscard]] juce::Font lineFont() const;
    [[nodiscard]] int buttonWidth(const juce::TextButton& button) const;

    const ui::Tokens& tokens_;
    const ui::Typography& typography_;
    ui::firstMelody::Card card_;
    std::vector<std::unique_ptr<juce::TextButton>> buttons_;
    std::function<void(std::size_t)> taken_;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(NextCardView)
};

} // namespace daw::app
