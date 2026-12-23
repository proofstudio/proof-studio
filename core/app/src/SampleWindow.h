// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "daw/ui/PanelRegistry.h"
#include "daw/ui/model/SampleHost.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>

namespace daw::ui
{
class SamplePanel;
}

namespace daw::app
{

class PluginWindow;

// The pages of the samples: one window
// per sample at most, in Proof's frame, owned by the main window. Opening a
// sample already open brings its window in front; Escape, the cross, or the
// sample gone from the project close it. Where each was left is kept for the
// session, never in the project nor the machine's settings.
class SampleWindows final
{
public:
    SampleWindows();
    ~SampleWindows();
    SampleWindows(const SampleWindows&) = delete;
    SampleWindows& operator=(const SampleWindows&) = delete;
    SampleWindows(SampleWindows&&) = delete;
    SampleWindows& operator=(SampleWindows&&) = delete;

    // What a page is made with, once the screen's services exist.
    void wire(const ui::PanelServices& services);

    // The main window, which owns the pages.
    std::function<juce::Component*()> mainWindow;

    // Proof's shortcuts typed in a page (Space, F1 to F12, Ctrl+Z, Y, S, T),
    // handed to the main window as from the big roll's: true when one took it.
    std::function<bool(const juce::KeyPress&)> forwardKey;

    void open(const ui::SampleHost::Page& page);
    // Every page, now: at the end, before the Edit goes.
    void close();

    // For the verification.
    [[nodiscard]] ui::SamplePanel* panel(const ui::SampleHost::Page& page) const;
    [[nodiscard]] juce::DocumentWindow* window(const ui::SampleHost::Page& page) const;
    [[nodiscard]] std::size_t count() const { return windows_.size(); }
    // A window over a point of the screen takes the click there, as from
    // Windows: each page over the point the hand clicks goes beside it.
    void stepAside(juce::Point<int> screenPoint);

private:
    [[nodiscard]] static std::string keyOf(const ui::SampleHost::Page& page);
    // On the next turn of the messages, never inside the page's own click.
    void closeLater(const std::string& key);

    std::optional<ui::PanelServices> services_;
    std::map<std::string, std::unique_ptr<PluginWindow>> windows_;
    std::map<std::string, juce::Rectangle<int>> places_;
    std::shared_ptr<bool> alive_{std::make_shared<bool>(true)};
};

} // namespace daw::app
