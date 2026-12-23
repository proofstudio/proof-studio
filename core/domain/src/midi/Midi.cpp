// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/domain/midi/Midi.h"

#include "daw/domain/Tr.h"
#include "daw/domain/commands/AddNote.h"
#include "daw/domain/commands/PatternCommands.h"
#include "daw/domain/commands/PluginCommands.h"
#include "daw/domain/commands/TempoCommands.h"
#include "daw/domain/commands/TrackCommands.h"
#include "daw/domain/project/InternalEffects.h"
#include "daw/domain/tidy/Roles.h"

#include <algorithm>

namespace daw::domain::midi
{
namespace
{

constexpr double epsilon = 1e-9;

// A track a piano would play wrong: its name says a bass or a piece of the drums. It keeps the built-in
// synth, as before the piano.
[[nodiscard]] bool keepsSynth(const std::string& name)
{
    switch (tidy::familyOfName(name))
    {
    case tidy::Family::bass:
    case tidy::Family::kick:
    case tidy::Family::snare:
    case tidy::Family::clap:
    case tidy::Family::hat:
    case tidy::Family::percussion:
        return true;
    default:
        return false;
    }
}

void sortByStart(std::vector<Note>& notes)
{
    std::stable_sort(
        notes.begin(), notes.end(), [](const Note& a, const Note& b) { return a.startBeats < b.startBeats; });
}

[[nodiscard]] std::size_t noteCount(const Song& song)
{
    std::size_t count = 0;
    for (const auto& track : song.tracks)
        count += track.notes.size();
    return count;
}

[[nodiscard]] std::string freeName(const ProjectState& state, const std::string& wanted)
{
    const auto taken = [&state](const std::string& name)
    {
        return std::any_of(state.patterns().begin(),
                           state.patterns().end(),
                           [&name](const Pattern& pattern) { return pattern.name == name; });
    };
    auto name = wanted.empty() ? std::string{"MIDI"} : wanted;
    const auto base = name;
    for (int rank = 2; taken(name); ++rank)
        name = base + " " + std::to_string(rank);
    return name;
}

} // namespace

std::vector<Note> playedNotes(
    const std::vector<Note>& notes, double offsetBeats, double lengthBeats, double patternBeats, bool repeats)
{
    std::vector<Note> kept;
    for (const auto& note : notes)
    {
        if (patternBeats > 0.0 && note.startBeats >= patternBeats - epsilon)
            continue; // past the pattern's end: it never plays
        for (double turn = 0.0;; turn += patternBeats)
        {
            const auto start = note.startBeats + turn - offsetBeats;
            if (start >= lengthBeats - epsilon)
                break;
            if (start >= -epsilon)
            {
                auto moved = note;
                moved.startBeats = std::max(0.0, start);
                moved.lengthBeats = std::min(note.lengthBeats, lengthBeats - moved.startBeats);
                kept.push_back(moved);
            }
            if (patternBeats <= 0.0 || !repeats)
                break;
        }
    }
    return kept;
}

Song ofPattern(const ProjectState& state, PatternId patternId)
{
    Song song{{TempoPoint{{}, 0.0, state.tempoAt(0.0)}}, state.timeSignature(), {}};
    const auto* pattern = state.findPattern(patternId);
    if (pattern == nullptr)
        return song;
    for (const auto& track : state.tracks())
    {
        const auto* row = pattern->findClipForTrack(track.id);
        if (row == nullptr || row->notes.empty())
            continue;
        auto notes = playedNotes(row->notes, 0.0, pattern->lengthBeats, pattern->lengthBeats, false);
        sortByStart(notes);
        if (!notes.empty())
            song.tracks.push_back(Track{track.name, std::move(notes)});
    }
    return song;
}

Song ofSong(const ProjectState& state)
{
    Song song{state.tempoPoints(), state.timeSignature(), {}};
    if (song.tempo.empty())
        song.tempo.push_back(TempoPoint{{}, 0.0, state.tempoAt(0.0)});
    for (const auto& track : state.tracks())
    {
        std::vector<Note> notes;
        for (const auto& pattern : state.patterns())
        {
            const auto* row = pattern.findClipForTrack(track.id);
            if (row == nullptr)
                continue;
            for (const auto* placement : state.placementsOf(pattern.id))
            {
                if (!state.lanePlays(placement->laneId))
                    continue; // what is exported is what Proof plays: not a silenced line
                for (auto note : playedNotes(row->notes,
                                             placement->offsetBeats,
                                             state.playedLength(*placement),
                                             pattern.lengthBeats,
                                             placement->repeats))
                {
                    note.startBeats += placement->startBeats;
                    notes.push_back(note);
                }
            }
        }
        sortByStart(notes);
        if (!notes.empty())
            song.tracks.push_back(Track{track.name, std::move(notes)});
    }
    return song;
}

bool takesTempo(const ProjectState& state)
{
    if (!state.audioClips().empty())
        return false;
    return std::none_of(state.patterns().begin(),
                        state.patterns().end(),
                        [](const Pattern& pattern)
                        {
                            return std::any_of(pattern.clips.begin(),
                                               pattern.clips.end(),
                                               [](const Clip& clip) { return !clip.notes.empty(); });
                        });
}

std::string groupLabel(const std::string& fileName)
{
    return tr("Importer le MIDI : {1}", fileName);
}

Result<std::vector<std::unique_ptr<Command>>> commandsFor(const ProjectState& state, const Laying& laying)
{
    std::vector<const Track*> played;
    for (const auto& track : laying.song.tracks)
        if (!track.notes.empty())
            played.push_back(&track);
    if (played.empty())
        return fail(ErrorCode::invalidArgument, "a MIDI file with no note");
    if (laying.tracks.size() != played.size() || laying.inserts.size() != played.size() ||
        laying.rows.size() != played.size() || laying.noteIds.size() != noteCount(laying.song))
        return fail(ErrorCode::invalidArgument, "a channel, a row or a note without its identifier");
    for (std::size_t index = 0; index < played.size(); ++index)
        if (laying.tracks[index].isNil() || state.findTrack(laying.tracks[index]) != nullptr ||
            laying.inserts[index].isNil() || state.findTrack(laying.inserts[index]) != nullptr ||
            laying.rows[index].isNil())
            return fail(ErrorCode::conflict, "a channel, an insert or a row without a new identifier");
    if (laying.pattern.isNil() || state.findPattern(laying.pattern) != nullptr || laying.placement.isNil() ||
        state.findPlacement(laying.placement) != nullptr)
        return fail(ErrorCode::conflict, "the pattern or its block without a new identifier");

    std::vector<std::unique_ptr<Command>> out;
    if (takesTempo(state) && !laying.song.tempo.empty())
    {
        if (laying.tempoIds.size() + 1 < laying.song.tempo.size())
            return fail(ErrorCode::invalidArgument, "a tempo point without its identifier");
        if (!state.tempoPoints().empty())
            out.push_back(std::make_unique<SetTempoPointBpm>(state.tempoPoints().front().id,
                                                             laying.song.tempo.front().beatsPerMinute));
        for (std::size_t index = 1; index < laying.song.tempo.size(); ++index)
        {
            const auto beat = laying.atBeats + laying.song.tempo[index].startBeats;
            const auto bpm = laying.song.tempo[index].beatsPerMinute;
            // A point of the project already there: two on one beat are refused, so the file's tempo goes to
            // it.
            const auto there =
                std::find_if(state.tempoPoints().begin(),
                             state.tempoPoints().end(),
                             [beat](const TempoPoint& point) { return point.startBeats == beat; });
            if (there != state.tempoPoints().end())
                out.push_back(std::make_unique<SetTempoPointBpm>(there->id, bpm));
            else
                out.push_back(std::make_unique<InsertTempoPoint>(laying.tempoIds[index - 1], beat, bpm));
        }
        out.push_back(std::make_unique<SetTimeSignature>(laying.song.signature));
    }

    // A pattern lasts to the exact end of its last note, a bar at least: the bar of the
    // meter it will be played in, the file's when the project takes it.
    auto lengthBeats = takesTempo(state) ? laying.song.signature.beatsPerBar() : state.beatsPerBar();
    for (const auto* track : played)
        for (const auto& note : track->notes)
            lengthBeats = std::max(lengthBeats, note.startBeats + note.lengthBeats);

    for (std::size_t index = 0; index < played.size(); ++index)
    {
        out.push_back(std::make_unique<AddTrack>(
            laying.tracks[index],
            played[index]->name.empty() ? "MIDI " + std::to_string(index + 1) : played[index]->name,
            0.0,
            laying.inserts[index]));
        if (index < laying.instruments.size() && !keepsSynth(played[index]->name))
            out.push_back(std::make_unique<InsertPlugin>(
                laying.tracks[index], pianoInstance(laying.instruments[index]), 0));
    }
    out.push_back(std::make_unique<CreatePattern>(laying.pattern, freeName(state, laying.name), lengthBeats));
    for (std::size_t index = 0; index < played.size(); ++index)
        out.push_back(
            std::make_unique<AddPatternTrack>(laying.pattern, laying.rows[index], laying.tracks[index]));

    auto next = laying.noteIds.begin();
    for (std::size_t index = 0; index < played.size(); ++index)
    {
        for (auto note : played[index]->notes)
        {
            note.id = *next++;
            note.pitch = std::clamp(note.pitch, Note::lowestPitch, Note::highestPitch);
            note.velocity = std::clamp(note.velocity, Note::lowestVelocity, Note::highestVelocity);
            note.lyric.clear();
            out.push_back(std::make_unique<AddNote>(laying.rows[index], note));
        }
    }
    out.push_back(
        std::make_unique<PlacePattern>(laying.placement, laying.pattern, laying.atBeats, laying.lane));
    return out;
}

} // namespace daw::domain::midi
