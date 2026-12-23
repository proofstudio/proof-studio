// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "NextCardView.h"
#include "daw/ui/TitleBarView.h"
#include "daw/ui/Tokens.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <memory>

namespace daw::app
{

// What the main window shows: the title bar across the top, and under it the
// workspace or the gallery. It is a layout host and nothing more, apart from
// the four File shortcuts, which it hears because every key the workspace
// does not use climbs up to it.
class AppShellView final : public juce::Component
{
public:
    AppShellView(const ui::Tokens& tokens,
                 std::unique_ptr<ui::TitleBarView> titleBar,
                 std::unique_ptr<juce::Component> content);

    [[nodiscard]] ui::TitleBarView& titleBar() noexcept { return *titleBar_; }

    void resized() override;
    void paintOverChildren(juce::Graphics& g) override;
    bool keyPressed(const juce::KeyPress& key) override;

    // Where the title bar's word is said, under the band; empty when nothing is. Painted here and no
    // component: over the pages, it takes no click — but for what it offers to do (« Relancer »
    // after a theme change), a button at its right end.
    [[nodiscard]] juce::Rectangle<int> statusArea() const;
    [[nodiscard]] juce::Button& statusButton() noexcept { return statusButton_; }
    // What lies over everything, the whole window, taking no click (« Montre-moi »).
    void setOverlay(juce::Component& overlay);
    // The card of a wait the whole window waits on (the export), under the band, centred,
    // where the title bar's word is said; it shows and hides itself.
    void setWaitCard(juce::Component& card);
    // What comes after a chapter of « Montre-moi », at the same place; it shows and hides itself.
    void setNextCard(NextCardView& card);

private:
    [[nodiscard]] int statusButtonWidth() const;
    void placeStatus();

    const ui::Tokens& tokens_;
    juce::Rectangle<int> saidArea_;
    juce::TextButton statusButton_;
    std::unique_ptr<ui::TitleBarView> titleBar_;
    std::unique_ptr<juce::Component> content_;
    juce::Component::SafePointer<juce::Component>
        overlay_; // owned by the application, which may let go first
    juce::Component::SafePointer<juce::Component> waitCard_;
    juce::Component::SafePointer<NextCardView> nextCard_;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(AppShellView)
};

} // namespace daw::app
