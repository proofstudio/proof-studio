// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "PluginWindow.h"
#include "daw/engine/ParameterBridge.h"
#include "daw/engine/PluginCatalogue.h"
#include "daw/ui/Tokens.h"
#include "daw/ui/Typography.h"
#include "daw/ui/model/PluginHost.h"

#include <juce_gui_basics/juce_gui_basics.h>
#include <tracktion_engine/tracktion_engine.h>

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>

namespace daw::app
{

// The plugins of this machine, and the windows they draw into.
//
// Everything Tracktion-shaped about hosting stops here, like the clock stops
// the playhead: the chain panel asks by domain identifier and never sees an
// Edit, a description or a window.
//
// One window per plugin, kept in a map: a user who opens a compressor, then a
// synth, expects both to stay open, and closing one must not close the other.
class PluginRack final : public ui::PluginHost, private juce::ChangeListener
{
public:
    PluginRack(tracktion::Edit& edit, engine::PluginCatalogue& catalogue, const ui::Tokens& tokens);
    ~PluginRack() override;

    [[nodiscard]] std::vector<domain::PluginRef> available() const override;
    [[nodiscard]] bool isInstalled(const domain::PluginRef& ref) const override;
    [[nodiscard]] bool isInstrument(const domain::PluginRef& ref) const override;
    // The file this machine loads `ref` from: a .vst3 bundle, a .clap file.
    // Empty for an internal effect or a plugin this machine lacks.
    [[nodiscard]] juce::String fileOf(const domain::PluginRef& ref) const;

    [[nodiscard]] bool hasEditor(domain::PluginId pluginId) const override;
    [[nodiscard]] bool editorIsOpen(domain::PluginId pluginId) const override;

    void openEditor(domain::PluginId pluginId) override;
    void openEditorNear(domain::PluginId pluginId, ScreenArea beside) override;
    void closeEditor(domain::PluginId pluginId) override;
    // Opens the plugin's window once it is in the Edit: at once, or when
    // its host, started alone, answered. Forgotten if it left meanwhile.
    void openWhenReady(domain::PluginId pluginId);

    void rescan() override;

    [[nodiscard]] std::string presetName(domain::PluginId pluginId) const override;

    // The bridge knows the parameters it follows and the hand on them; built
    // after the rack, it is handed over then. Null: nothing to automate.
    void setBridge(const engine::ParameterBridge* bridge) noexcept { bridge_ = bridge; }
    [[nodiscard]] std::vector<Parameter> parameters(domain::PluginId pluginId) const override;
    [[nodiscard]] std::optional<std::string> lastTouched(domain::PluginId pluginId) const override;

    // A plugin whose host stopped or never started: its word, and a
    // new host on « Relancer ». `onHealthChanged` is told when one stops or
    // comes back, for the panels to show it.
    [[nodiscard]] std::string stopped(domain::PluginId pluginId) const override;
    void relaunch(domain::PluginId pluginId) override;
    std::function<void()> onHealthChanged;

    // The picker's families and recent effects: the
    // person's answers of the page « Bus » (types-plugins.json) and the
    // recent list (effets-recents.json) live in this machine's settings.
    // The fonts of the frame's bar: the look and feel's, not five more loaded for the rack.
    void useTypography(const ui::Typography& typography) noexcept { typography_ = &typography; }
    void setSettingsFolder(const juce::File& folder) { settings_ = folder; }
    [[nodiscard]] ui::effectChoices::Family familyOf(const domain::PluginRef& ref) const override;
    [[nodiscard]] std::vector<domain::PluginRef> recentEffects() const override;
    void effectUsed(const domain::PluginRef& ref) override;

    // Closes every window, before the Edit that holds the plugins goes.
    void closeAll();

    // The panel of one of the DAW's effects: Tracktion's
    // equaliser and compressor have no editor, and a double-click on them in
    // the flux opened nothing. Given by the application: null for a plugin
    // that is not one of them, with its title.
    std::function<std::pair<std::unique_ptr<juce::Component>, juce::String>(domain::PluginId)> internalPanel;
    std::function<bool(domain::PluginId)> isInternal;
    // The frame of a plugin's window: its track's colour and where it lives (« Insert 3 · Lead »).
    // Given by the application; nothing given, the frame says neither.
    std::function<std::pair<juce::Colour, juce::String>(domain::PluginId)> markOf;
    // The switch in its bar: whether the plugin is bypassed, and the command that turns it.
    std::function<bool(domain::PluginId)> bypassedOf;
    std::function<void(domain::PluginId)> toggleBypass;
    // The switch of an isolated plugin's window, clicked in its host (engine::isolation::setBypassHandler).
    void bypassFromHost(std::uint32_t process);
    // Told of every change to the project: an open window's switch follows its case's.
    void followProject(juce::ChangeBroadcaster& project);

private:
    // Where the next window opens, beside its case; taken by openEditor.
    juce::Rectangle<int> nearNext_;
    // The host's process of each isolated window opened, and its plugin: the switch in its bar names it so.
    std::map<std::uint32_t, domain::PluginId> hostWindows_;
    std::map<std::uint32_t, std::optional<bool>> hostBypassed_; // what each host's switch was last told
    void changeListenerCallback(juce::ChangeBroadcaster* source) override;
    void followBypassed();
    juce::ChangeBroadcaster* project_{nullptr};

    // The plugin the projection created for this domain identifier. Null when
    // the projection has not run yet, or when the plugin is not installed.
    [[nodiscard]] tracktion::Plugin* find(domain::PluginId pluginId) const;

    tracktion::Edit& edit_;
    engine::PluginCatalogue& catalogue_;
    const ui::Tokens& tokens_;
    // The frame's bar: the look and feel's own fonts, given once it exists (built after the rack).
    const ui::Typography* typography_{nullptr};
    [[nodiscard]] const ui::Typography& typography();
    std::unique_ptr<ui::Typography> ownTypography_; // only when a window opens before the look and feel
    const engine::ParameterBridge* bridge_{nullptr};
    juce::File settings_;

    std::map<std::string, std::unique_ptr<PluginWindow>> windows_;
    std::vector<domain::PluginId> toOpen_; // asked while their host started
};

} // namespace daw::app
