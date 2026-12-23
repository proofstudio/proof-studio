// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/ui/model/LaneEditing.h"

#include "daw/domain/Tr.h"
#include "daw/domain/commands/LaneCommands.h"
#include "daw/domain/commands/PatternCommands.h"
#include "daw/domain/commands/SampleCommands.h"
#include "daw/domain/commands/TrackCommands.h"

#include <algorithm>
#include <memory>

namespace daw::ui::laneEditing
{

std::vector<domain::LaneId> linesLeftEmpty(const domain::ProjectState& state,
                                           const std::vector<domain::AudioClipId>& audio,
                                           const std::vector<domain::PlacementId>& placements,
                                           domain::TrackId removedTrack)
{
    const auto goes = [&](const domain::AudioClip& clip)
    { return clip.trackId == removedTrack || std::find(audio.begin(), audio.end(), clip.id) != audio.end(); };

    // The lines that could be left behind: each track line a removed clip sat
    // on, and the removed track's own.
    std::vector<domain::LaneId> candidates;
    for (const auto& clip : state.audioClips())
        if (goes(clip) && clip.laneId == domain::ProjectState::laneOfTrack(clip.trackId))
            candidates.push_back(clip.laneId);
    if (!removedTrack.isNil())
        candidates.push_back(domain::ProjectState::laneOfTrack(removedTrack));

    std::vector<domain::LaneId> left;
    for (const auto laneId : candidates)
    {
        if (std::find(left.begin(), left.end(), laneId) != left.end())
            continue;

        const auto* lane = state.findLane(laneId);
        if (lane == nullptr || !lane->name.empty())
            continue;

        const auto keptPlacement = std::any_of(
            state.arrangement().begin(),
            state.arrangement().end(),
            [&](const domain::Placement& placement)
            {
                return placement.laneId == laneId &&
                       std::find(placements.begin(), placements.end(), placement.id) == placements.end();
            });
        const auto keptClip =
            std::any_of(state.audioClips().begin(),
                        state.audioClips().end(),
                        [&](const domain::AudioClip& clip) { return clip.laneId == laneId && !goes(clip); });
        if (!keptPlacement && !keptClip)
            left.push_back(laneId);
    }
    return left;
}

bool removeBlocks(domain::CommandBus& bus,
                  const domain::ProjectState& state,
                  const std::vector<domain::AudioClipId>& audio,
                  const std::vector<domain::PlacementId>& placements)
{
    std::vector<std::unique_ptr<domain::Command>> commands;
    for (const auto clipId : audio)
        commands.push_back(std::make_unique<domain::RemoveAudio>(clipId));
    for (const auto placementId : placements)
        commands.push_back(std::make_unique<domain::RemovePlacement>(placementId));
    for (const auto laneId : linesLeftEmpty(state, audio, placements))
        commands.push_back(std::make_unique<domain::RemoveLane>(laneId));
    if (commands.empty())
        return true;

    domain::GroupOptions group{};
    group.label = audio.size() + placements.size() == 1 ? tr("retirer un bloc") : tr("retirer la sélection");
    return bus.executeGroup(std::move(commands), group).ok();
}

bool toggleMuted(domain::CommandBus& bus, const domain::ProjectState& state, domain::LaneId laneId)
{
    const auto* lane = state.findLane(laneId);
    return lane != nullptr && bus.execute(std::make_unique<domain::SetLaneMuted>(laneId, !lane->muted)).ok();
}

bool solo(domain::CommandBus& bus, const domain::ProjectState& state, domain::LaneId laneId)
{
    const auto* lane = state.findLane(laneId);
    if (lane == nullptr)
        return false;

    // Already alone: it plays and no other does. Then every line comes back, as in FL.
    const auto alone =
        !lane->muted && state.lanes().size() > 1 &&
        std::all_of(state.lanes().begin(),
                    state.lanes().end(),
                    [laneId](const domain::Lane& other) { return other.id == laneId || other.muted; });

    // Only the lines whose light changes: the entry says what was done, and no more.
    std::vector<std::unique_ptr<domain::Command>> commands;
    for (const auto& other : state.lanes())
    {
        const auto muted = !alone && other.id != laneId;
        if (other.muted != muted)
            commands.push_back(std::make_unique<domain::SetLaneMuted>(other.id, muted));
    }
    if (commands.empty())
        return true;

    domain::GroupOptions group{};
    group.label = alone ? tr("rendre toutes les lignes") : tr("écouter une ligne seule");
    return bus.executeGroup(std::move(commands), group).ok();
}

bool removeTrack(domain::CommandBus& bus, const domain::ProjectState& state, domain::TrackId trackId)
{
    const auto lines = linesLeftEmpty(state, {}, {}, trackId);
    if (lines.empty())
        return bus.execute(std::make_unique<domain::RemoveTrack>(trackId)).ok();

    std::vector<std::unique_ptr<domain::Command>> commands;
    commands.push_back(std::make_unique<domain::RemoveTrack>(trackId));
    for (const auto laneId : lines)
        commands.push_back(std::make_unique<domain::RemoveLane>(laneId));

    domain::GroupOptions group{};
    group.label = tr("retirer la piste");
    return bus.executeGroup(std::move(commands), group).ok();
}

} // namespace daw::ui::laneEditing
