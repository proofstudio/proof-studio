// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "daw/ui/FramedWindow.h"

#include <juce_audio_processors/juce_audio_processors.h>

#include <functional>

namespace daw::host
{

// The plugin's own window, opened by its host, in Proof's frame:
// Proof's bar above the plugin's editor, out of the
// taskbar, and owned by Proof's main window across the two processes, so it
// stays in front of Proof, is hidden with it, and is closed with the host.
//
// The same arrangement as Proof's PluginWindow (core/app/src/PluginWindow.cpp),
// which it replaces for an isolated plugin: the plugin's editor, a size the
// plugin decides, and a bar always reachable on screen.
class EditorWindow final : public ui::FramedWindow
{
public:
    EditorWindow(juce::AudioPluginInstance& plugin,
                 juce::int64 owner,
                 bool software,
                 const juce::ValueTree& frame,
                 std::function<void()> onClosed);
    ~EditorWindow() override;

    void childBoundsChanged(juce::Component* child) override;

private:
    void placeOnScreen();
};

} // namespace daw::host
