// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/ui/model/Inserts.h"

#include "daw/domain/commands/MixCommands.h"
#include "daw/domain/commands/PluginCommands.h"
#include "daw/domain/project/InternalEffects.h"

#include <algorithm>

namespace daw::ui::inserts
{

std::string label(const domain::ProjectState& state, domain::TrackId strip)
{
    if (strip.isNil() || strip == domain::ProjectState::masterTrackId())
        return "Master";
    if (const auto index = state.busIndex(strip); index)
        return std::to_string(index.value() + 1) + " " + state.buses()[index.value()].name;
    const auto* found = state.findStrip(strip);
    return found != nullptr ? found->name : std::string{};
}

EffectPlace effectPlace(const domain::ProjectState& state, domain::TrackId strip, domain::TrackId newInsert)
{
    EffectPlace place;
    const auto* channel = state.findTrack(strip);
    if (channel == nullptr)
    {
        place.strip = strip;
        return place;
    }
    if (state.isBus(channel->output))
    {
        place.strip = channel->output;
        return place;
    }
    if (state.buses().size() >= domain::ProjectState::maxBuses)
        return place;
    place.strip = newInsert;
    place.commands.push_back(std::make_unique<domain::AddBus>(newInsert, channel->name));
    place.commands.push_back(std::make_unique<domain::SetTrackOutput>(strip, newInsert));
    return place;
}

std::vector<std::unique_ptr<domain::Command>> toInserts(const domain::ProjectState& state,
                                                        const IsInstrument& isInstrument,
                                                        const std::function<domain::TrackId()>& newInsert)
{
    std::vector<std::unique_ptr<domain::Command>> commands;
    auto room =
        domain::ProjectState::maxBuses - std::min(state.buses().size(), domain::ProjectState::maxBuses);
    for (const auto& channel : state.tracks())
    {
        std::vector<const domain::PluginInstance*> effects;
        for (const auto& plugin : channel.plugins)
            if (!domain::isInternalInstrument(plugin) &&
                (plugin.ref.format == domain::PluginRef::internalFormat || !isInstrument(plugin.ref)))
                effects.push_back(&plugin);
        if ((effects.empty() && channel.sends.empty()) || room == 0)
            continue;
        --room;

        const auto insert = newInsert();
        commands.push_back(std::make_unique<domain::AddBus>(insert, channel.name));
        if (!channel.output.isNil())
            commands.push_back(std::make_unique<domain::SetTrackOutput>(insert, channel.output));
        commands.push_back(std::make_unique<domain::SetTrackOutput>(channel.id, insert));
        // The same instances, moved: their settings, identifiers and
        // automation lines go with them.
        for (std::size_t index = 0; index < effects.size(); ++index)
            commands.push_back(std::make_unique<domain::MovePlugin>(effects[index]->id, index, insert));
        for (const auto& send : channel.sends)
        {
            commands.push_back(std::make_unique<domain::RemoveTrackSend>(channel.id, send.bus));
            commands.push_back(std::make_unique<domain::SetTrackSend>(insert, send.bus, send.levelDb));
        }
    }
    return commands;
}

} // namespace daw::ui::inserts
