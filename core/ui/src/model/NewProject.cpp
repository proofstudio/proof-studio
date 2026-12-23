// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/ui/model/NewProject.h"

#include "daw/domain/Tr.h"
#include "daw/domain/commands/PluginCommands.h"
#include "daw/domain/commands/SampleCommands.h"
#include "daw/domain/commands/TrackCommands.h"
#include "daw/domain/project/InternalEffects.h"

namespace daw::ui::newProject
{

domain::PluginInstance pianoInstance()
{
    return domain::pianoInstance(domain::PluginId::generate());
}

std::vector<std::unique_ptr<domain::Command>> sampleOn(const domain::Track& channel, domain::SampleRef sample)
{
    std::vector<std::unique_ptr<domain::Command>> commands;
    if (!channel.plugins.empty() && domain::isInternalInstrument(channel.plugins.front()))
        commands.push_back(std::make_unique<domain::RemovePlugin>(channel.plugins.front().id));
    // A channel still called after the sound it played follows the new one; one the
    // person named keeps its name.
    const auto stem = [](const std::string& name) { return name.substr(0, name.find_last_of('.')); };
    if (channel.sample.has_value() && channel.name == stem(channel.sample->name) &&
        stem(sample.name) != channel.name && !stem(sample.name).empty())
        commands.push_back(std::make_unique<domain::RenameTrack>(channel.id, stem(sample.name)));
    commands.push_back(std::make_unique<domain::SetTrackSample>(channel.id, std::move(sample)));
    return commands;
}

std::vector<std::unique_ptr<domain::Command>> starter()
{
    std::vector<std::unique_ptr<domain::Command>> commands;
    const auto track = domain::TrackId::generate();
    commands.push_back(std::make_unique<domain::AddTrack>(
        track, std::string{starterName}, 0.0, domain::TrackId::generate()));
    commands.push_back(std::make_unique<domain::InsertPlugin>(track, pianoInstance(), 0));
    return commands;
}

std::string starterLabel()
{
    return tr("le projet neuf");
}

bool untouched(const domain::ProjectState& state)
{
    if (!state.patterns().empty() || !state.arrangement().empty() || !state.audioClips().empty() ||
        state.tracks().size() > 1 || state.buses().size() > state.tracks().size())
        return false;
    for (const auto& track : state.tracks())
    {
        // The piano it came with is not something done; a project of before, on the
        // built-in synth, has no plugin at all.
        const bool asItCame = track.plugins.empty() || (track.plugins.size() == 1 &&
                                                        domain::isInternalInstrument(track.plugins.front()));
        if (!asItCame || track.sample.has_value())
            return false;
    }
    // The channel's own insert, as it came: empty, fed by the channel.
    for (const auto& bus : state.buses())
    {
        if (!bus.plugins.empty() || !bus.sends.empty() || state.tracks().front().output != bus.id)
            return false;
    }
    return true;
}

} // namespace daw::ui::newProject
