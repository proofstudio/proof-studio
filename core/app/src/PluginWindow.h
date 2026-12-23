// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "daw/ui/FramedWindow.h"

#include <juce_gui_basics/juce_gui_basics.h>
#include <tracktion_engine/tracktion_engine.h>

#include <functional>
#include <memory>

namespace daw::app
{

// The window a plugin draws into, in Proof's frame:
// Proof's bar above the plugin's editor, out of the taskbar, owned by Proof's
// main window.
//
// The editor under the bar and nothing else. A VST3 editor of JUCE and the
// CLAP editor of Proof each give the plugin a native window of its own, placed
// where the editor is: the plugin draws from that window's origin, not from the
// frame's.
//
// The window owns nothing of the plugin. Closing it destroys the editor and
// leaves the plugin running, which is what a user expects: closing a synth's
// window does not stop the synth.
class PluginWindow final : public ui::FramedWindow
{
public:
    PluginWindow(tracktion::Plugin& plugin, const ui::FrameLook& look, void* owner);
    // The panel of one of the DAW's effects, which has no editor of its own:
    // owned by the window, its size its own.
    PluginWindow(std::unique_ptr<juce::Component> panel,
                 const juce::String& title,
                 const ui::FrameLook& look,
                 void* owner);
    ~PluginWindow() override;

    void childBoundsChanged(juce::Component* child) override;

    // True when the plugin gave an editor to show. A plugin without one is not
    // an error: the window simply does not open.
    [[nodiscard]] static bool hasEditor(tracktion::Plugin& plugin);

private:
    // On the desktop, owned by `owner`, then placed.
    void show(void* owner);

    // Puts the window inside the usable area of the display, whatever size the
    // plugin asked for.
    void placeOnScreen();

    tracktion::Plugin::Ptr plugin_;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(PluginWindow)
};

} // namespace daw::app
