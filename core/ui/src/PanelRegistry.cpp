// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/ui/PanelRegistry.h"

#include "daw/ui/panels/AboutPanel.h"
#include "daw/ui/panels/AudioPanel.h"
#include "daw/ui/panels/BrowserPanel.h"
#include "daw/ui/panels/BusPanel.h"
#include "daw/ui/panels/CanvasPanel.h"
#include "daw/ui/panels/ChannelRackPanel.h"
#include "daw/ui/panels/CopilotPanel.h"
#include "daw/ui/panels/DirectionPanel.h"
#include "daw/ui/panels/FluxPanel.h"
#include "daw/ui/panels/HistoryPanel.h"
#include "daw/ui/panels/KitPanel.h"
#include "daw/ui/panels/MixerPanel.h"
#include "daw/ui/panels/PlaceholderPanel.h"
#include "daw/ui/panels/PluginChainPanel.h"
#include "daw/ui/panels/TrackListPanel.h"
#include "daw/ui/panels/TransportPanel.h"

#include <algorithm>
#include <utility>

namespace daw::ui
{

PanelRegistry PanelRegistry::withBuiltinPanels()
{
    PanelRegistry registry;

    // The panels of the beatmaker land one by one. Until one exists its
    // identifier resolves to the placeholder, and this is the only place that
    // has to change when it arrives.
    registry.add("transport",
                 [](const PanelContext& context) { return std::make_unique<TransportPanel>(context); });
    registry.add("tracks",
                 [](const PanelContext& context) { return std::make_unique<TrackListPanel>(context); });
    registry.add("channel_rack",
                 [](const PanelContext& context) { return std::make_unique<ChannelRackPanel>(context); });
    registry.add("browser",
                 [](const PanelContext& context) { return std::make_unique<BrowserPanel>(context); });
    registry.add("canvas",
                 [](const PanelContext& context) { return std::make_unique<CanvasPanel>(context); });
    // The same canvas in the big window of the piano roll.
    registry.add("roll", [](const PanelContext& context) { return std::make_unique<CanvasPanel>(context); });
    registry.add("plugin_chain",
                 [](const PanelContext& context) { return std::make_unique<PluginChainPanel>(context); });
    registry.add("copilot",
                 [](const PanelContext& context) { return std::make_unique<CopilotPanel>(context); });
    registry.add("mixer", [](const PanelContext& context) { return std::make_unique<MixerPanel>(context); });
    registry.add("history",
                 [](const PanelContext& context) { return std::make_unique<HistoryPanel>(context); });
    registry.add("audio", [](const PanelContext& context) { return std::make_unique<AudioPanel>(context); });
    registry.add("about", [](const PanelContext& context) { return std::make_unique<AboutPanel>(context); });
    registry.add("flux", [](const PanelContext& context) { return std::make_unique<FluxPanel>(context); });
    registry.add("kit", [](const PanelContext& context) { return std::make_unique<KitPanel>(context); });
    registry.add("buses", [](const PanelContext& context) { return std::make_unique<BusPanel>(context); });
    registry.add("direction",
                 [](const PanelContext& context) { return std::make_unique<DirectionPanel>(context); });

    return registry;
}

void PanelRegistry::add(std::string id, Factory factory)
{
    entries_.push_back(Entry{std::move(id), std::move(factory)});
}

bool PanelRegistry::contains(std::string_view id) const noexcept
{
    return std::any_of(entries_.begin(), entries_.end(), [id](const Entry& entry) { return entry.id == id; });
}

std::unique_ptr<juce::Component> PanelRegistry::create(const PanelContext& context) const
{
    for (const auto& entry : entries_)
    {
        if (entry.id == context.id && entry.factory != nullptr)
            return entry.factory(context);
    }

    return std::make_unique<PlaceholderPanel>(context);
}

} // namespace daw::ui
