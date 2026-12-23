// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/domain/transcription/Laying.h"

#include "daw/domain/Tr.h"
#include "daw/domain/commands/AddNote.h"
#include "daw/domain/commands/PatternCommands.h"
#include "daw/domain/commands/PluginCommands.h"
#include "daw/domain/commands/SampleCommands.h"
#include "daw/domain/commands/TrackCommands.h"
#include "daw/domain/project/InternalEffects.h"
#include "daw/domain/stems/Laying.h"

#include <algorithm>
#include <cmath>

namespace daw::domain::transcription
{
namespace
{

// The drums as the front door names and levels them (base::drumRows): a kick,
// a snare and a hat struck together stay under 0 dBFS.
struct DrumRow
{
    int key;
    const char* name;
    double volumeDb;
};
constexpr std::array<DrumRow, 3> drumRows{
    {{36, "Kick", -6.0}, {38, trKey("Caisse claire"), -8.0}, {42, trKey("Charley"), -12.0}}};

constexpr double drumLengthBeats = 0.25; // a hit has no length: a sixteenth, as the front door writes them
constexpr double shortestBeats = 1.0 / 64.0;

[[nodiscard]] std::string stemOf(const std::string& clipName)
{
    const auto dot = clipName.find_last_of('.');
    return dot == std::string::npos || dot == 0 ? clipName : clipName.substr(0, dot);
}

[[nodiscard]] std::string freeName(const ProjectState& state, const std::string& wanted)
{
    const auto taken = [&state](const std::string& name)
    {
        return std::any_of(state.patterns().begin(),
                           state.patterns().end(),
                           [&name](const Pattern& pattern) { return pattern.name == name; });
    };
    auto name = wanted;
    for (int rank = 2; taken(name); ++rank)
        name = wanted + " " + std::to_string(rank);
    return name;
}

} // namespace

std::string channelName(const std::string& clipName)
{
    return tr("{1} · notes", stemOf(clipName));
}

std::optional<Role> roleOfStem(const std::string& sampleName)
{
    // The name is laid in the language of Proof that day (stems::label), and read in either one.
    const auto said = [&sampleName](std::string_view french, std::string_view english)
    {
        return sampleName.rfind(std::string{french} + " — ", 0) == 0 ||
               sampleName.rfind(std::string{english} + " — ", 0) == 0;
    };
    if (said("Voix", "Vocals") || said("Le reste", "The rest"))
        return Role::melody;
    if (said("Basse", "Bass"))
        return Role::bass;
    if (said("Batterie", "Drums"))
        return Role::drums;
    return std::nullopt;
}

std::string groupLabel(const Laying& laying)
{
    return tr("En faire des notes : {1}", laying.clipName);
}

Result<std::vector<std::unique_ptr<Command>>> commandsFor(const ProjectState& state, const Laying& laying)
{
    const auto* clip = state.findAudioClip(laying.clip);
    if (clip == nullptr)
        return fail(ErrorCode::notFound, "no such audio clip: " + laying.clip.toString());
    if (laying.notes.empty())
        return fail(ErrorCode::invalidArgument, "no note to lay");
    if (laying.noteIds.size() != laying.notes.size())
        return fail(ErrorCode::invalidArgument, "a note without its identifier");
    const auto channels = laying.role == Role::drums ? std::size_t{3} : std::size_t{1};
    for (std::size_t index = 0; index < channels; ++index)
        if (laying.tracks[index].isNil() || state.findTrack(laying.tracks[index]) != nullptr ||
            laying.inserts[index].isNil() || state.findTrack(laying.inserts[index]) != nullptr)
            return fail(ErrorCode::conflict, "a channel or an insert without a new identifier");
    if (laying.pattern.isNil() || state.findPattern(laying.pattern) != nullptr || laying.placement.isNil() ||
        state.findPlacement(laying.placement) != nullptr)
        return fail(ErrorCode::conflict, "the pattern or its block without a new identifier");

    // Seconds of the clip's sound become beats at the tempo where it starts.
    // shortcut: one tempo for the whole clip; a tempo change inside it would
    // need the tempo map, when a clip that long is transcribed.
    const auto beatsPerSecond = state.tempoAt(clip->startBeats) / 60.0;
    const auto clipBeats = std::max(state.beatsPerBar(), laying.clipSeconds * beatsPerSecond);

    std::vector<std::unique_ptr<Command>> out;
    const auto stem = stemOf(laying.clipName);
    for (std::size_t index = 0; index < channels; ++index)
    {
        const auto name =
            laying.role == Role::drums ? std::string{tr(drumRows[index].name)} : channelName(laying.clipName);
        const auto volume = laying.role == Role::drums ? drumRows[index].volumeDb : 0.0;
        out.push_back(std::make_unique<AddTrack>(laying.tracks[index], name, volume, laying.inserts[index]));
        if (laying.role == Role::drums)
            out.push_back(std::make_unique<SetTrackSample>(laying.tracks[index], laying.drumSounds[index]));
        if (laying.role == Role::melody && !laying.instrument.isNil())
            out.push_back(
                std::make_unique<InsertPlugin>(laying.tracks[index], pianoInstance(laying.instrument), 0));
    }
    out.push_back(
        std::make_unique<CreatePattern>(laying.pattern, freeName(state, tr("{1} · notes", stem)), clipBeats));
    for (std::size_t index = 0; index < channels; ++index)
        out.push_back(
            std::make_unique<AddPatternTrack>(laying.pattern, laying.rows[index], laying.tracks[index]));

    for (std::size_t index = 0; index < laying.notes.size(); ++index)
    {
        const auto& heard = laying.notes[index];
        Note note{};
        note.id = laying.noteIds[index];
        note.startBeats = std::max(0.0, heard.onsetSeconds * beatsPerSecond);
        if (note.startBeats >= clipBeats)
            continue; // heard in the tail past the clip's end
        note.velocity = std::clamp(heard.velocity, Note::lowestVelocity, Note::highestVelocity);
        auto row = std::size_t{0};
        if (laying.role == Role::drums)
        {
            const auto found =
                std::find_if(drumRows.begin(),
                             drumRows.end(),
                             [&heard](const DrumRow& drum) { return drum.key == heard.pitch; });
            if (found == drumRows.end())
                continue;
            row = static_cast<std::size_t>(found - drumRows.begin());
            note.pitch = 60; // a sampler plays its sound at 60
            note.lengthBeats = drumLengthBeats;
        }
        else
        {
            note.pitch = std::clamp(heard.pitch, Note::lowestPitch, Note::highestPitch);
            note.lengthBeats =
                std::max(shortestBeats, (heard.offsetSeconds - heard.onsetSeconds) * beatsPerSecond);
        }
        note.lengthBeats = std::min(note.lengthBeats, clipBeats - note.startBeats);
        out.push_back(std::make_unique<AddNote>(laying.rows[row], note));
    }
    out.push_back(std::make_unique<PlacePattern>(laying.placement, laying.pattern, clip->startBeats));
    return out;
}

} // namespace daw::domain::transcription
