// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "Listening.h"

#include "MixComparison.h"
#include "daw/domain/Tr.h"
#include "daw/ui/model/NewProject.h"

#include <algorithm>
#include <limits>
#include <optional>

namespace daw::app
{

namespace
{

// The channel a trial would create, as the engine hears it: its name, and the piano of Proof that
// « Garder » will give it (the piano).
std::optional<domain::Track> voiceOf(const ui::ListeningHost::Line& line)
{
    if (line.newChannel.empty())
        return std::nullopt;
    domain::Track voice{};
    voice.id = line.track;
    voice.name = line.newChannel;
    voice.plugins.push_back(ui::newProject::pianoInstance());
    return voice;
}

} // namespace

Listening::Listening(engine::ProjectProjector& projector, const domain::ProjectState& state)
    : projector_(projector)
    , state_(state)
{
    projector_.onListeningEnded = [this]
    {
        if (onEnded)
            onEnded();
    };
}

Listening::~Listening()
{
    projector_.onListeningEnded = nullptr;
}

std::string Listening::listen(const std::vector<Line>& lines)
{
    if (lines.empty())
    {
        stop();
        return {};
    }

    // Lines that say where they are in the song: a zone of the playlist,
    // across several patterns. Song mode only, which the playlist is.
    if (lines.front().songBeats.has_value())
    {
        if (state_.transport().mode != domain::PlayMode::song)
            return tr("Passe en mode SONG pour écouter une zone de la toile.");

        auto from = std::numeric_limits<double>::max();
        auto to = std::numeric_limits<double>::lowest();
        std::vector<engine::ProjectProjector::Audition> auditions;
        for (const auto& line : lines)
        {
            const auto at = line.songBeats.value_or(0.0);
            engine::ProjectProjector::Audition audition{
                line.track, line.pattern, line.fromBeats, line.toBeats, {}};
            if (line.isNew)
            {
                audition.newAtBeats = at;
                audition.newLengthBeats = line.lengthBeats;
            }
            audition.voice = voiceOf(line);
            for (const auto& ghost : line.notes)
            {
                domain::Note note{};
                note.pitch = ghost.pitch;
                note.velocity = ghost.velocity;
                note.startBeats = ghost.startBeats;
                note.lengthBeats = ghost.lengthBeats;
                audition.notes.push_back(note);
            }
            auditions.push_back(std::move(audition));
            from = std::min(from, at + line.fromBeats);
            to = std::max(to, at + line.toBeats);
        }
        MixComparison::silenceAll(); // the engine starts with no transport.play
        projector_.listen(std::move(auditions), from, to);
        return {};
    }

    // Where the pattern sits on the Edit's timeline.
    const auto& transport = state_.transport();
    const auto patternId = lines.front().pattern;
    double offset = 0.0;
    double last = 0.0; // its last laying: in place, the loop reaches the end heard there
    if (transport.mode == domain::PlayMode::pattern)
    {
        if (transport.auditionedPattern != patternId)
            return tr("Ce pattern n'est pas celui que joue le mode PAT.");
    }
    else
    {
        const auto placements = state_.placementsOf(patternId);
        if (placements.empty())
            return tr("Ce pattern n'est pas posé dans le morceau : passe en mode PAT pour l'écouter.");
        offset = (*std::min_element(placements.begin(),
                                    placements.end(),
                                    [](const auto* lhs, const auto* rhs)
                                    { return lhs->startBeats < rhs->startBeats; }))
                     ->startBeats;
        for (const auto* placement : placements)
            last = std::max(last, placement->startBeats);
    }

    auto from = std::numeric_limits<double>::max();
    auto to = std::numeric_limits<double>::lowest();
    std::vector<engine::ProjectProjector::Audition> auditions;
    for (const auto& line : lines)
    {
        engine::ProjectProjector::Audition audition{
            line.track, line.pattern, line.fromBeats, line.toBeats, {}};
        for (const auto& ghost : line.notes)
        {
            domain::Note note{};
            note.pitch = ghost.pitch;
            note.velocity = ghost.velocity;
            note.startBeats = ghost.startBeats;
            note.lengthBeats = ghost.lengthBeats;
            audition.notes.push_back(note);
        }
        audition.voice = voiceOf(line);
        auditions.push_back(std::move(audition));
        from = std::min(from, line.fromBeats);
        to = std::max(to, line.toBeats);
    }

    const auto inPlace = lines.front().inPlace;
    MixComparison::silenceAll();
    projector_.listen(std::move(auditions), offset + from, (inPlace ? last : offset) + to, inPlace);
    return {};
}

void Listening::stop()
{
    projector_.stopListening();
}

} // namespace daw::app
