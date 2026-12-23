// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/ui/model/PatternCopy.h"

#include "daw/domain/commands/AddNote.h"
#include "daw/domain/commands/PatternCommands.h"

namespace daw::ui::patternCopy
{

Copy duplicate(const domain::ProjectState& state,
               domain::PatternId source,
               const std::string& name,
               bool ownLane)
{
    Copy copy{};
    const auto* pattern = state.findPattern(source);
    if (pattern == nullptr)
        return copy;

    copy.patternId = domain::PatternId::generate();
    copy.commands.push_back(
        std::make_unique<domain::CreatePattern>(copy.patternId, name, pattern->lengthBeats, ownLane));
    for (const auto& clip : pattern->clips)
    {
        const auto row = domain::ClipId::generate();
        copy.commands.push_back(std::make_unique<domain::AddPatternTrack>(copy.patternId, row, clip.trackId));
        for (auto note : clip.notes)
        {
            note.id = domain::NoteId::generate();
            copy.commands.push_back(std::make_unique<domain::AddNote>(row, note));
        }
    }
    return copy;
}

Copy makeUnique(const domain::ProjectState& state, domain::PlacementId placement, const std::string& name)
{
    const auto* block = state.findPlacement(placement);
    if (block == nullptr)
        return {};

    auto copy = duplicate(state, block->patternId, name, false);
    if (copy.commands.empty())
        return copy;
    copy.commands.push_back(std::make_unique<domain::PlacePattern>(domain::PlacementId::generate(),
                                                                   copy.patternId,
                                                                   block->startBeats,
                                                                   block->laneId,
                                                                   block->offsetBeats,
                                                                   block->lengthBeats,
                                                                   block->repeats));
    copy.commands.push_back(std::make_unique<domain::RemovePlacement>(placement));
    return copy;
}

} // namespace daw::ui::patternCopy
