// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "PluginRack.h"

#include "MainWindow.h"
#include "daw/domain/Tr.h"
#include "daw/domain/project/InternalEffects.h"
#include "daw/engine/Isolation.h"
#include "daw/engine/SampledInstrument.h"
#include "daw/ui/FrameTicker.h"

#include <algorithm>
#include <tuple>
#include <utility>

namespace daw::app
{
namespace
{

// The property the projector writes on a projected plugin, so that a domain
// identifier finds the Tracktion plugin that answers for it.
const juce::Identifier domainPluginIdProperty{"dawDomainPluginId"};

} // namespace

PluginRack::PluginRack(tracktion::Edit& edit, engine::PluginCatalogue& catalogue, const ui::Tokens& tokens)
    : edit_(edit)
    , catalogue_(catalogue)
    , tokens_(tokens)
{
    engine::isolation::changes().addChangeListener(this);
}

const ui::Typography& PluginRack::typography()
{
    if (typography_ == nullptr)
    {
        ownTypography_ = std::make_unique<ui::Typography>(tokens_);
        typography_ = ownTypography_.get();
    }
    return *typography_;
}

PluginRack::~PluginRack()
{
    engine::isolation::changes().removeChangeListener(this);
    if (project_ != nullptr)
        project_->removeChangeListener(this);
    closeAll();
}

void PluginRack::followProject(juce::ChangeBroadcaster& project)
{
    project_ = &project;
    project.addChangeListener(this);
}

void PluginRack::changeListenerCallback(juce::ChangeBroadcaster* source)
{
    if (source == project_)
    {
        followBypassed();
        return;
    }

    for (const auto& pluginId : std::exchange(toOpen_, {}))
        openWhenReady(pluginId);
    if (onHealthChanged)
        onHealthChanged();
}

std::string PluginRack::stopped(domain::PluginId pluginId) const
{
    auto* plugin = find(pluginId);
    if (plugin == nullptr)
    {
        // Added while its host starts alone: out of the Edit until it answered.
        return engine::isolation::startingAlone(juce::String(pluginId.toString())) ? tr(ui::startingWord)
                                                                                   : std::string{};
    }
    // An instrument of Proof: its samples load once for the session, off this thread.
    if (auto* sampled = dynamic_cast<engine::SampledInstrumentPlugin*>(plugin); sampled != nullptr)
    {
        const auto state = engine::instruments::state(sampled->instrument());
        return state == engine::instruments::State::loading  ? tr(ui::loadingWord)
               : state == engine::instruments::State::failed ? tr(ui::unloadedWord)
                                                             : std::string{};
    }
    switch (engine::isolation::statusOf(*plugin).health)
    {
    case engine::isolation::Health::stopped:
        return tr("arrêté");
    case engine::isolation::Health::failed:
        return tr("pas démarré");
    case engine::isolation::Health::starting:
        return tr(ui::startingWord);
    case engine::isolation::Health::inProcess:
    case engine::isolation::Health::running:
        break;
    }
    return {};
}

void PluginRack::relaunch(domain::PluginId pluginId)
{
    if (auto* plugin = find(pluginId);
        plugin != nullptr && dynamic_cast<engine::SampledInstrumentPlugin*>(plugin) == nullptr)
    {
        juce::Logger::writeToLog(juce::String::fromUTF8("isolement: « Relancer » ") + plugin->getName());
        engine::isolation::relaunch(*plugin);
    }
}

std::vector<domain::PluginRef> PluginRack::available() const
{
    std::vector<domain::PluginRef> refs;

    for (const auto& description : catalogue_.descriptions())
        refs.push_back(engine::PluginCatalogue::refFor(description));

    return refs;
}

bool PluginRack::isInstalled(const domain::PluginRef& ref) const
{
    return catalogue_.find(ref).has_value();
}

juce::String PluginRack::fileOf(const domain::PluginRef& ref) const
{
    const auto description = catalogue_.find(ref);
    return description.has_value() ? description->fileOrIdentifier : juce::String{};
}

ui::effectChoices::Family PluginRack::familyOf(const domain::PluginRef& ref) const
{
    using ui::effectChoices::Family;
    // What the person said of it on the page « Bus » wins, for a reverb or a
    // delay; the same key as BusSession's.
    std::optional<Family> answered;
    if (settings_ != juce::File{})
    {
        const auto kept =
            juce::JSON::parse(settings_.getChildFile("types-plugins.json"))
                .getProperty(juce::String::fromUTF8((ref.format + ":" + ref.identifier).c_str()), {})
                .toString();
        if (kept == "reverb")
            answered = Family::reverb;
        else if (kept == "delay")
            answered = Family::delay;
    }
    const auto description = catalogue_.find(ref);
    const auto category = description.has_value() ? description->category.toStdString() : std::string{};
    return ui::effectChoices::familyOf(category, ref.name, answered);
}

std::vector<domain::PluginRef> PluginRack::recentEffects() const
{
    std::vector<domain::PluginRef> recent;
    if (settings_ == juce::File{})
        return recent;
    const auto kept = juce::JSON::parse(settings_.getChildFile("effets-recents.json"));
    if (const auto* list = kept.getArray(); list != nullptr)
        for (const auto& entry : *list)
            recent.push_back(domain::PluginRef{entry.getProperty("format", {}).toString().toStdString(),
                                               entry.getProperty("identifier", {}).toString().toStdString(),
                                               entry.getProperty("name", {}).toString().toStdString()});
    // An effect uninstalled since is not offered.
    recent.erase(std::remove_if(recent.begin(),
                                recent.end(),
                                [this](const domain::PluginRef& ref) {
                                    return ref.format != domain::PluginRef::internalFormat &&
                                           !catalogue_.find(ref).has_value();
                                }),
                 recent.end());
    return recent;
}

void PluginRack::effectUsed(const domain::PluginRef& ref)
{
    if (settings_ == juce::File{})
        return;
    juce::Array<juce::var> list;
    for (const auto& kept : ui::effectChoices::afterUse(recentEffects(), ref))
    {
        auto* entry = new juce::DynamicObject();
        entry->setProperty("format", juce::String::fromUTF8(kept.format.c_str()));
        entry->setProperty("identifier", juce::String::fromUTF8(kept.identifier.c_str()));
        entry->setProperty("name", juce::String::fromUTF8(kept.name.c_str()));
        list.add(juce::var{entry});
    }
    static_cast<void>(
        settings_.getChildFile("effets-recents.json").replaceWithText(juce::JSON::toString(list)));
}

bool PluginRack::isInstrument(const domain::PluginRef& ref) const
{
    // An instrument of Proof is one whatever the catalogue knows.
    if (ref.format == domain::PluginRef::internalFormat)
        return domain::findInternalInstrument(ref.identifier) != nullptr;
    const auto description = catalogue_.find(ref);
    return description.has_value() && description->isInstrument;
}

tracktion::Plugin* PluginRack::find(domain::PluginId pluginId) const
{
    const auto wanted = juce::String(pluginId.toString());

    for (auto* track : tracktion::getAudioTracks(edit_))
    {
        if (track == nullptr)
            continue;

        for (auto plugin : track->pluginList.getPlugins())
        {
            if (plugin != nullptr && plugin->state.getProperty(domainPluginIdProperty).toString() == wanted)
                return plugin;
        }
    }

    // The Master's effects are in the Edit's master list, not on a track.
    for (auto plugin : edit_.getMasterPluginList().getPlugins())
    {
        if (plugin != nullptr && plugin->state.getProperty(domainPluginIdProperty).toString() == wanted)
            return plugin;
    }

    return nullptr;
}

bool PluginRack::hasEditor(domain::PluginId pluginId) const
{
    if (isInternal && isInternal(pluginId))
        return static_cast<bool>(internalPanel);
    auto* plugin = find(pluginId);
    // An instrument of Proof has nothing to set: no window, never an empty one.
    if (dynamic_cast<engine::SampledInstrumentPlugin*>(plugin) != nullptr)
        return false;
    if (plugin != nullptr && engine::isolation::isIsolated(*plugin))
        return engine::isolation::hasEditor(*plugin);
    return plugin != nullptr && PluginWindow::hasEditor(*plugin);
}

namespace
{

// The window every window of a plugin belongs to: Proof's main window,
// or the active one when there is none (the style gallery).
void* owner()
{
    juce::Component* window = MainWindow::onDesktop();
    if (window == nullptr)
        window = juce::TopLevelWindow::getActiveTopLevelWindow();
    auto* peer = window != nullptr ? window->getPeer() : nullptr;
    return peer != nullptr ? peer->getNativeHandle() : nullptr;
}

} // namespace

bool PluginRack::editorIsOpen(domain::PluginId pluginId) const
{
    if (auto* plugin = find(pluginId); plugin != nullptr && engine::isolation::isIsolated(*plugin))
        return engine::isolation::editorIsOpen(*plugin);
    return windows_.find(pluginId.toString()) != windows_.end();
}

void PluginRack::openEditor(domain::PluginId pluginId)
{
    const auto key = pluginId.toString();

    if (auto existing = windows_.find(key); existing != windows_.end())
    {
        existing->second->toFront(true);
        return;
    }

    // Proof's frame, with its track's colour and where it lives, beside its case.
    auto look = ui::frameLook(tokens_, typography());
    if (markOf)
        std::tie(look.mark, look.where) = markOf(pluginId);
    look.beside = std::exchange(nearNext_, {});
    look.nearGap = tokens_.integer("space.md");
    look.bypassable = bypassedOf && toggleBypass;
    look.bypassed = look.bypassable && bypassedOf(pluginId);
    // The switch in its bar turns the plugin as its case's dot does, through the bus; a change made from the
    // case reaches it by followBypassed.
    const auto wireSwitch = [this, pluginId](PluginWindow& window)
    {
        window.onBypass = [this, pluginId, &window]
        {
            toggleBypass(pluginId);
            window.setBypassed(bypassedOf(pluginId));
        };
    };

    // One of the DAW's effects: its panel, made of its parameters.
    if (isInternal && isInternal(pluginId) && internalPanel)
    {
        auto [panel, title] = internalPanel(pluginId);
        if (panel == nullptr)
            return;
        auto window = std::make_unique<PluginWindow>(std::move(panel), title, look, owner());
        window->onClose = [this, key] { windows_.erase(key); };
        if (look.bypassable)
            wireSwitch(*window);
        windows_.emplace(key, std::move(window));
        return;
    }

    auto* plugin = find(pluginId);
    if (plugin == nullptr)
    {
        juce::Logger::writeToLog("plugin window: no plugin " + juce::String(key) + " in the Edit");
        return;
    }
    if (dynamic_cast<engine::SampledInstrumentPlugin*>(plugin) != nullptr)
        return;

    // An isolated plugin's window is its host's, in Proof's frame, above
    // Proof's main window.
    if (engine::isolation::isIsolated(*plugin))
    {
        // Its switch asks Proof through the host's process (bypassFromHost).
        if (const auto process = engine::isolation::hostProcessOf(*plugin); process != 0)
        {
            // One entry a plugin: a host relaunched since leaves none behind.
            std::erase_if(hostWindows_, [pluginId](const auto& entry) { return entry.second == pluginId; });
            hostWindows_[process] = pluginId;
            hostBypassed_[process] = look.bypassed;
        }
        else
            look.bypassable = false;
        engine::isolation::showEditor(
            *plugin, owner(), ui::FrameTicker::pace() == ui::FrameTicker::Pace::light, look.asTree());
        return;
    }

    if (!PluginWindow::hasEditor(*plugin))
    {
        juce::Logger::writeToLog("plugin window: " + plugin->getName() + " reports no editor");
        return;
    }

    auto window = std::make_unique<PluginWindow>(*plugin, look, owner());

    // The window tells the rack when the user closes it, so that clicking the
    // slot again opens it instead of doing nothing.
    window->onClose = [this, key] { windows_.erase(key); };
    if (look.bypassable)
        wireSwitch(*window);
    windows_.emplace(key, std::move(window));
}

void PluginRack::bypassFromHost(std::uint32_t process)
{
    const auto found = hostWindows_.find(process);
    if (found == hostWindows_.end() || !toggleBypass || !bypassedOf)
        return;
    const auto pluginId = found->second;
    toggleBypass(pluginId);
    if (auto* plugin = find(pluginId); plugin != nullptr)
        engine::isolation::setEditorBypassed(*plugin, bypassedOf(pluginId));
}

void PluginRack::openEditorNear(domain::PluginId pluginId, ScreenArea beside)
{
    nearNext_ = {beside.x, beside.y, beside.width, beside.height};
    openEditor(pluginId);
    nearNext_ = {};
}

void PluginRack::openWhenReady(domain::PluginId pluginId)
{
    if (find(pluginId) == nullptr && engine::isolation::startingAlone(juce::String(pluginId.toString())))
        toOpen_.push_back(pluginId);
    else if (hasEditor(pluginId))
        openEditor(pluginId);
    else
        juce::Logger::writeToLog("plugin window: " + juce::String(pluginId.toString()) +
                                 " has no editor to show");
}

void PluginRack::closeEditor(domain::PluginId pluginId)
{
    if (auto* plugin = find(pluginId); plugin != nullptr && engine::isolation::isIsolated(*plugin))
        engine::isolation::closeEditor(*plugin);
    windows_.erase(pluginId.toString());
}

void PluginRack::rescan()
{
    const auto report = catalogue_.scan();

    juce::Logger::writeToLog("plugin scan: " + juce::String(report.scanned) + " files, " +
                             juce::String(report.added) + " added, " + juce::String(report.blacklisted) +
                             " blacklisted, " + juce::String(catalogue_.descriptions().size()) +
                             " known in total");

    if (const auto saved = catalogue_.save(); !saved)
        juce::Logger::writeToLog("plugin list not saved: " + juce::String(saved.error().message));
}

std::string PluginRack::presetName(domain::PluginId pluginId) const
{
    auto* external = dynamic_cast<tracktion::ExternalPlugin*>(find(pluginId));
    auto* instance = external != nullptr ? external->getAudioPluginInstance() : nullptr;
    if (instance == nullptr || instance->getNumPrograms() <= 0)
        return {};

    // A plugin that answers with its own name says nothing about its preset:
    // a CLAP plugin here, and a VST3 without a program list.
    const auto program = instance->getProgramName(instance->getCurrentProgram()).trim();
    if (program.isEmpty() || program == instance->getName())
        return {};
    return program.toStdString();
}

std::vector<ui::PluginHost::Parameter> PluginRack::parameters(domain::PluginId pluginId) const
{
    std::vector<Parameter> parameters;
    if (bridge_ == nullptr)
        return parameters;
    for (auto& parameter : bridge_->parametersOf(pluginId))
        parameters.push_back(Parameter{std::move(parameter.id), std::move(parameter.name)});
    return parameters;
}

std::optional<std::string> PluginRack::lastTouched(domain::PluginId pluginId) const
{
    return bridge_ != nullptr ? bridge_->lastTouched(pluginId) : std::nullopt;
}

void PluginRack::followBypassed()
{
    // A window's switch says what its case says, whoever turned it. setBypassed repaints only on
    // a change; a host is told only of one, not at each note.
    if (!bypassedOf)
        return;
    for (const auto& [key, window] : windows_)
        if (const auto id = domain::PluginId::parse(key); id)
            window->setBypassed(bypassedOf(id.value()));
    for (const auto& [process, pluginId] : hostWindows_)
    {
        const auto now = bypassedOf(pluginId);
        auto& said = hostBypassed_[process];
        if (said.has_value() && *said == now)
            continue;
        if (auto* plugin = find(pluginId); plugin != nullptr)
        {
            engine::isolation::setEditorBypassed(*plugin, now);
            said = now;
        }
    }
}

void PluginRack::closeAll()
{
    windows_.clear();
}

} // namespace daw::app
