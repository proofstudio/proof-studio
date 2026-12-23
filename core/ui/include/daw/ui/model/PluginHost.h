// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "daw/domain/Ids.h"
#include "daw/domain/Tr.h"
#include "daw/domain/project/ProjectState.h"
#include "daw/ui/model/EffectChoices.h"

#include <optional>
#include <string>
#include <vector>

namespace daw::ui
{

// What PluginHost::stopped says while « Relancer » starts a new host, or
// while a plugin just added starts its own: no click to offer, it is
// already on its way.
inline constexpr const char* startingWord = trKey("démarre…");

// What it says of an instrument of Proof while its samples load, once for the session,
// and when its folder is not what its manifest says: nothing to click either way.
inline constexpr const char* loadingWord = trKey("charge…");
inline constexpr const char* unloadedWord = trKey("ne se charge pas");

// On its way: a skeleton, no click.
[[nodiscard]] inline bool onItsWay(const std::string& stopped)
{
    return stopped == tr(startingWord).view() || stopped == tr(loadingWord).view();
}

// The line a stopped plugin's slot shows: what it says, and the click.
[[nodiscard]] inline std::string stoppedLine(const std::string& stopped)
{
    return onItsWay(stopped) || stopped == tr(unloadedWord).view() ? stopped
                                                                   : stopped + std::string{tr(" — Relancer")};
}

// What the chain panel cannot know by itself.
//
// Which plugins are installed on this machine is not project state: it is not
// journalled and it differs from one computer to the next. Opening an editor
// is not project state either — a window is not an edit, and nothing about it
// belongs in the journal or in an undo.
//
// Both stop here, for the same reason TransportClock exists: core/ui never
// includes Tracktion. The panel asks; the application answers over the Edit
// and the catalogue.
class PluginHost
{
public:
    // One parameter of a plugin of the person: the format's identifier, the
    // one an automation line names, and the name the plugin gives it.
    struct Parameter
    {
        std::string id;
        std::string name;
    };

    PluginHost() = default;
    virtual ~PluginHost() = default;

    PluginHost(const PluginHost&) = delete;
    PluginHost& operator=(const PluginHost&) = delete;
    PluginHost(PluginHost&&) = delete;
    PluginHost& operator=(PluginHost&&) = delete;

    // The plugins this machine knows about, as the domain names them.
    [[nodiscard]] virtual std::vector<domain::PluginRef> available() const = 0;

    // False when a project names a plugin that is not installed here. The
    // chain keeps the slot and says so, because silently dropping it would
    // lose the plugin the day the project goes back to the machine that has
    // it.
    [[nodiscard]] virtual bool isInstalled(const domain::PluginRef& ref) const = 0;

    // True for an instrument, false for an effect or a plugin not installed
    // here. The channel rack offers only instruments to start a channel with.
    [[nodiscard]] virtual bool isInstrument(const domain::PluginRef& ref) const = 0;

    [[nodiscard]] virtual bool hasEditor(domain::PluginId pluginId) const = 0;
    [[nodiscard]] virtual bool editorIsOpen(domain::PluginId pluginId) const = 0;

    virtual void openEditor(domain::PluginId pluginId) = 0;
    // The same, its window beside its case, given in screen pixels.
    struct ScreenArea
    {
        int x{0};
        int y{0};
        int width{0};
        int height{0};
    };
    virtual void openEditorNear(domain::PluginId pluginId, ScreenArea beside)
    {
        static_cast<void>(beside);
        openEditor(pluginId);
    }
    virtual void closeEditor(domain::PluginId pluginId) = 0;

    // Scans the machine again. Long, so it is asked for, never done on its
    // own behind a click the user did not make.
    virtual void rescan() = 0;

    // The preset the plugin says it has loaded, for naming a track.
    // Empty when it says nothing: many synths show their preset in their own
    // window only, and a CLAP plugin answers with its own name, which is not
    // a preset. Read, never stored: the preset lives in the plugin's blob.
    [[nodiscard]] virtual std::string presetName(domain::PluginId pluginId) const
    {
        static_cast<void>(pluginId);
        return {};
    }

    // A plugin of the person whose process stopped, or never started:
    // « arrêté » or « pas démarré », what
    // its slot says, startingWord while « Relancer » starts it again or
    // while one just added starts, empty while it plays. A state of the
    // session, never of the project: nothing is journalled, and « Relancer » is
    // no command.
    [[nodiscard]] virtual std::string stopped(domain::PluginId pluginId) const
    {
        static_cast<void>(pluginId);
        return {};
    }
    virtual void relaunch(domain::PluginId pluginId) { static_cast<void>(pluginId); }

    // What « Automatiser » offers on a slot: the plugin's
    // parameters in its own order, and the one the hand last moved in its
    // window. Read from the plugin, never stored; empty for an internal effect.
    [[nodiscard]] virtual std::vector<Parameter> parameters(domain::PluginId pluginId) const
    {
        static_cast<void>(pluginId);
        return {};
    }
    [[nodiscard]] virtual std::optional<std::string> lastTouched(domain::PluginId pluginId) const
    {
        static_cast<void>(pluginId);
        return std::nullopt;
    }

    // The effect picker: the family a plugin of this
    // machine is shown in, and the effects used last, kept with this
    // machine's settings, never in the project.
    [[nodiscard]] virtual effectChoices::Family familyOf(const domain::PluginRef& ref) const
    {
        static_cast<void>(ref);
        return effectChoices::Family::other;
    }
    [[nodiscard]] virtual std::vector<domain::PluginRef> recentEffects() const { return {}; }
    virtual void effectUsed(const domain::PluginRef& ref) { static_cast<void>(ref); }
};

} // namespace daw::ui
