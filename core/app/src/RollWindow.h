// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "daw/ui/PanelRegistry.h"
#include "daw/ui/model/RollWindowHost.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <functional>
#include <memory>
#include <optional>

namespace daw::ui
{
class CanvasPanel;
}

namespace daw::app
{

class RollWindow;

// Proof's shortcuts a window of its own hands back to the main window, as a
// plugin's does (core/host, Host.cpp): Space, F1 to F12, Ctrl+Z, Y, S, T.
[[nodiscard]] bool isProofShortcut(const juce::KeyPress& key);

// The big window of the piano roll (as FL's piano
// roll « detached »): a window of its own, that a second screen can hold, with
// a second canvas in it; in Proof's frame and owned by the main window. The roll goes there from the
// Toile page (« Détacher ») and comes back (« Rattacher », the window closed). One place at a time, for the
// session: nothing of it is in the project nor the machine's settings.
class RollWindows final : public ui::RollWindowHost
{
public:
    RollWindows();
    ~RollWindows() override;
    RollWindows(const RollWindows&) = delete;
    RollWindows& operator=(const RollWindows&) = delete;
    RollWindows(RollWindows&&) = delete;
    RollWindows& operator=(RollWindows&&) = delete;

    // What the window's canvas is made with, once the screen's services exist.
    void wire(const ui::PanelServices& services, const ui::PanelRegistry& registry);

    // The main window: the first time, the big window takes this share of its
    // screen; afterwards it reopens where it was left, for the session.
    std::function<juce::Component*()> mainWindow;

    // Proof's shortcuts typed in the window (Space, F1 to F12, Ctrl+Z, Y, S, T),
    // handed to the main window as from a plugin's: true when one took it.
    std::function<bool(const juce::KeyPress&)> forwardKey;

    void dock(Dock dock) override;
    void undock(const void* owner) override;
    void detach(const ui::RollHandover& roll) override;
    // From the window's button, its close box, a key in it: the window goes on
    // the next turn of the messages, never inside its own click.
    void attach() override;
    void close() override;
    bool toggle() override;
    [[nodiscard]] bool detached() const override { return window_ != nullptr; }
    void rollShown(domain::TrackId track) override;

    // The window's canvas and the window: for the verification.
    [[nodiscard]] ui::CanvasPanel* canvas() const;
    [[nodiscard]] juce::DocumentWindow* window() const;

private:
    std::optional<ui::PanelServices> services_;
    const ui::PanelRegistry* registry_{nullptr};
    std::optional<Dock> dock_;
    std::unique_ptr<RollWindow> window_;
    std::optional<juce::Rectangle<int>> place_;
    std::shared_ptr<bool> alive_{std::make_shared<bool>(true)};
    void attachNow();
};

} // namespace daw::app
