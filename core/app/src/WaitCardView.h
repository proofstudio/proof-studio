// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "daw/ui/ProgressRing.h"
#include "daw/ui/Tokens.h"
#include "daw/ui/Typography.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <functional>
#include <optional>

namespace daw::app
{

// The card of a long wait the whole window waits on: the export. Under the band, where the
// title bar's word is said, placed by AppShellView: the ring (metric.wait.ringCard), what is done in words,
// the piece in progress and the time spent, and « Annuler ». Hidden when nothing waits.
class WaitCardView final : public juce::Component
{
public:
    WaitCardView(const ui::Tokens& tokens, const ui::Typography& typography);

    // A wait begins: the card shows, the time counts from now.
    void begin(const juce::String& title);
    // What it says now; `done` from 0 to 1 fills the ring, none turns it.
    void update(const juce::String& title, const juce::String& detail, std::optional<double> done);
    void end();

    std::function<void()> onCancel;

    [[nodiscard]] const juce::String& title() const noexcept { return title_; }
    [[nodiscard]] juce::TextButton& cancelButton() noexcept { return cancel_; }
    [[nodiscard]] static int preferredHeight(const ui::Tokens& tokens);

    void paint(juce::Graphics& g) override;
    void resized() override;

private:
    const ui::Tokens& tokens_;
    const ui::Typography& typography_;
    ui::ProgressRing ring_;
    juce::TextButton cancel_;
    juce::String title_;
    juce::String detail_;
    std::optional<double> done_;
    juce::Rectangle<int> ringArea_;
    juce::Rectangle<int> textArea_;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(WaitCardView)
};

} // namespace daw::app
