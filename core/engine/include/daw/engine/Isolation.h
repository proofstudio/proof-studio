// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include <tracktion_engine/tracktion_engine.h>

#include <cstdint>
#include <functional>
#include <vector>

namespace daw::engine::isolation
{

// The plugins of the person, each in a process of its own.
//
// Installed, every VST3 or CLAP plugin the engine creates from then on runs in
// daw-plugin-host.exe: the live Edit's, a render's copy, the probe's. Tracktion
// still sees a juce::AudioPluginInstance, so ExternalPlugin, the parameter
// bridge, presets, the state, automation and latency compensation do not
// change. A block the host answers late is silence for that plugin, counted; a
// host that dies leaves its plugin bypassed and the session going.
//
// Not installed (`--sans-isolement`, for the verifications only), plugins load
// in this process as before.
void install(tracktion::Engine& engine, const juce::File& hostExecutable);
void uninstall(tracktion::Engine& engine);
[[nodiscard]] bool installed() noexcept;

// The hosts of plugins about to be created, started now, a few at a time and
// off the message thread: the creations that follow take them instead of
// starting theirs one after the other. dropAhead lets go of those no creation
// took. Nothing when not installed. Message thread.
void startAhead(const std::vector<juce::PluginDescription>& descriptions);
void dropAhead();
// How many creations took a host started ahead, since launch: a test reads it.
[[nodiscard]] int takenAhead() noexcept;

// The host of a plugin the projection adds once it starts hosts alone
// (ProjectProjector::startHostsAlone), named by `token`, the plugin's domain
// identifier: started on a thread of its own. True while it starts; false once
// it answered, and the creation that follows takes it without waiting; false
// when not installed, or for a plugin that is not a VST3 or a CLAP. changes()
// tells when it answered. dropAlone lets go of one no creation will take;
// startingAlone says whether one starts, for the screen. Message thread.
[[nodiscard]] bool startAlone(const juce::String& token, const juce::PluginDescription& description);
void dropAlone(const juce::String& token);
[[nodiscard]] bool startingAlone(const juce::String& token);

enum class Health
{
    inProcess, // not isolated, or not a plugin of the person
    running,
    stopped,  // its host died: bypassed until « Relancer »
    failed,   // its host never started, or the plugin refused to load in it
    starting, // « Relancer » asked: a new host starts, bypassed until it answers
};

struct Status
{
    Health health{Health::inProcess};
    juce::String name;
    juce::String why;
};

[[nodiscard]] Status statusOf(tracktion::Plugin& plugin);

// A new host for a plugin stopped or failed, its last state given back.
// Message thread. Returns at once: the host starts on a thread of its
// own, the plugin says `starting` until it answers, then `running`, or
// `failed`; changes() tells each.
void relaunch(tracktion::Plugin& plugin);

// Told when a plugin's health changes, or a host started alone answered,
// on the message thread.
[[nodiscard]] juce::ChangeBroadcaster& changes();

// The blocks a host answered too late, since launch: F12 shows them.
[[nodiscard]] std::int64_t lostBlocks() noexcept;

// The blocks sent to hosts, since launch. A plugin asleep sends none: nothing
// heard, played or changed for 10 s (or its tail, if longer), the transport
// stopped, its window closed, no render; a note, a sound in, a parameter moved
// wakes it at that very block.
[[nodiscard]] std::int64_t hostWakes() noexcept;

// Whether a process is one of this session's plugin hosts: the computer's
// keyboard plays when one of their windows is in front. Any thread.
[[nodiscard]] bool isHostProcess(std::uint32_t processId) noexcept;
[[nodiscard]] std::uint32_t hostProcessOf(tracktion::Plugin& plugin);

// A shortcut of Proof typed in a plugin's window (a Windows virtual key):
// whoever handles Proof's keys plays it. Message thread.
void setShortcutHandler(std::function<void(int virtualKey, bool ctrl, bool shift, bool alt)> handler);

// The plugin's window, opened by its host, above `owner` (a native window),
// in Proof's frame (`frame`: daw::ui::FrameLook::asTree).
[[nodiscard]] bool isIsolated(tracktion::Plugin& plugin);
[[nodiscard]] bool hasEditor(tracktion::Plugin& plugin);
void showEditor(tracktion::Plugin& plugin, void* owner, bool software, const juce::ValueTree& frame);

// The switch in the bar of an isolated plugin's window: its host says it was clicked, by the
// process it runs in (message thread); Proof turns the plugin and tells the host what it now is.
void setBypassHandler(std::function<void(std::uint32_t processId)> handler);
void setEditorBypassed(tracktion::Plugin& plugin, bool bypassed);
void closeEditor(tracktion::Plugin& plugin);
[[nodiscard]] bool editorIsOpen(tracktion::Plugin& plugin);

} // namespace daw::engine::isolation
