// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/domain/humanize/Humanize.h"

#include "daw/domain/commands/NoteCommands.h"
#include "daw/domain/commands/NoteEditCommands.h"
#include "daw/domain/generation/Learning.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <initializer_list>
#include <map>
#include <numeric>
#include <string>

namespace daw::domain::humanize
{

namespace
{

// splitmix64: the same numbers on every compiler, which <random>'s distributions do not promise.
struct Chance
{
    std::uint64_t state{0};

    double next()
    {
        state += 0x9E3779B97F4A7C15ULL;
        auto z = state;
        z = (z ^ (z >> 30U)) * 0xBF58476D1CE4E5B9ULL;
        z = (z ^ (z >> 27U)) * 0x94D049BB133111EBULL;
        z ^= z >> 31U;
        return static_cast<double>(z >> 11U) / static_cast<double>(1ULL << 53U);
    }
    double between(double low, double high) { return low + (high - low) * next(); }
    double around(double reach) { return between(-reach, reach); }
};

// Notes struck within 10 ms of each other make a chord.
constexpr double togetherSeconds = 0.010;
constexpr double epsilon = 1e-6;

bool onBeat(double beats)
{
    return std::abs(beats - std::round(beats)) < epsilon;
}

bool names(const std::string& name, std::initializer_list<const char*> words)
{
    std::string lower;
    for (const auto c : name)
        lower.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    return std::any_of(words.begin(),
                       words.end(),
                       [&lower](const char* word) { return lower.find(word) != std::string::npos; });
}

} // namespace

Feel feelOf(const Track& track, const std::vector<Note>& notes)
{
    if (track.role.has_value())
    {
        switch (*track.role)
        {
        case MixRole::kick:
            return Feel::kick;
        case MixRole::snare:
            return Feel::snare;
        case MixRole::hats:
            return Feel::hats;
        case MixRole::bass:
            return Feel::bass;
        case MixRole::chords:
            return Feel::chords;
        case MixRole::melody:
        case MixRole::vocal:
            return Feel::melody;
        case MixRole::percussion:
        case MixRole::fx:
            return Feel::percussion;
        }
    }
    if (notes.empty())
        return Feel::melody;
    switch (generation::roleOfRow(track, notes))
    {
    case generation::Role::bass:
        return Feel::bass;
    case generation::Role::chords:
        return Feel::chords;
    case generation::Role::melody:
        return Feel::melody;
    case generation::Role::rhythm:
        break;
    }
    if (names(track.name, {"kick", "kik", "bd"}))
        return Feel::kick;
    if (names(track.name, {"snare", "clap", "sd"}))
        return Feel::snare;
    if (names(track.name, {"hat", "hh"}))
        return Feel::hats;
    return Feel::percussion;
}

std::vector<Moved> plan(const std::vector<Note>& notes, const Settings& settings)
{
    const auto count = notes.size();
    const auto amount = std::clamp(settings.amount, 0.0, 1.0);
    const auto perMs = std::max(settings.beatsPerSecond, epsilon) / 1000.0;
    const auto bar = static_cast<double>(std::max(1, settings.beatsPerBar));

    // The chance drawn in an order of the notes, not of the caller's list.
    std::vector<std::size_t> order(count);
    std::iota(order.begin(), order.end(), std::size_t{0});
    std::stable_sort(order.begin(),
                     order.end(),
                     [&notes](std::size_t a, std::size_t b)
                     {
                         return notes[a].startBeats != notes[b].startBeats
                                    ? notes[a].startBeats < notes[b].startBeats
                                    : notes[a].pitch < notes[b].pitch;
                     });

    // The notes struck together, each group low to high.
    std::vector<std::vector<std::size_t>> groups;
    for (const auto index : order)
    {
        if (groups.empty() || notes[index].startBeats - notes[groups.back().front()].startBeats >
                                  togetherSeconds * perMs * 1000.0)
            groups.emplace_back();
        groups.back().push_back(index);
    }

    Chance chance{settings.seed};
    std::vector<double> shift(count, 0.0);  // milliseconds
    std::vector<double> accent(count, 0.0); // velocity

    for (std::size_t g = 0; g < groups.size(); ++g)
    {
        const auto& group = groups[g];
        const auto& first = notes[group.front()];
        const auto inBar = std::fmod(first.startBeats, bar);

        if (settings.feel == Feel::chords)
        {
            // A low note a fifth and more under the rest is the left hand: struck first; the right
            // hand's chord follows, spread low to high on a beat, high to low off it (the hand going back).
            const auto whole = chance.around(4.0);
            const auto common = chance.around(3.0);
            const auto left = group.size() >= 3 && notes[group[1]].pitch - notes[group[0]].pitch > 7;
            std::vector<std::size_t> right(group.begin() + (left ? 1 : 0), group.end());
            if (!onBeat(first.startBeats))
                std::reverse(right.begin(), right.end());
            auto at = whole + (left ? chance.between(4.0, 8.0) : 0.0);
            for (const auto index : right)
            {
                shift[index] = at;
                at += chance.between(3.0, 6.0);
            }
            if (left)
            {
                shift[group.front()] = whole;
                accent[group.front()] = common - 5.0;
            }
            for (const auto index : right)
                accent[index] = common - 4.0;
            accent[group.back()] = common + 4.0;
            if (!left)
                accent[group.front()] = common + 2.0;
            continue;
        }

        for (const auto index : group)
        {
            const auto& note = notes[index];
            const auto offBeat = !onBeat(note.startBeats);
            switch (settings.feel)
            {
            case Feel::melody:
            {
                // The note after it, in the order of the notes: a phrase ends on a rest of a beat.
                const auto next = g + 1 < groups.size() ? &notes[groups[g + 1].front()] : nullptr;
                const auto ends =
                    next == nullptr || next->startBeats - (note.startBeats + note.lengthBeats) >= 1.0;
                const auto runs = next != nullptr && note.lengthBeats < 1.0 && next->pitch > note.pitch &&
                                  next->startBeats - note.startBeats < 1.0;
                shift[index] = chance.around(5.0) + (runs ? -chance.between(2.0, 5.0) : 0.0) +
                               (ends ? chance.between(3.0, 7.0) : 0.0);
                const auto strong = std::abs(inBar) < epsilon                                      ? 7.0
                                    : settings.beatsPerBar == 4 && std::abs(inBar - 2.0) < epsilon ? 4.0
                                    : offBeat                                                      ? -4.0
                                                                                                   : 0.0;
                accent[index] = chance.around(4.0) + strong + (ends ? -8.0 : 0.0);
                break;
            }
            case Feel::bass:
                shift[index] = chance.around(2.0) + (offBeat ? chance.between(1.0, 3.0) : 0.0);
                accent[index] =
                    chance.around(3.0) + (offBeat ? 0.0 : 4.0) + (note.lengthBeats < 0.375 ? -6.0 : 0.0);
                break;
            case Feel::kick:
                shift[index] = chance.around(1.5);
                accent[index] = chance.around(3.0) + (offBeat ? -3.0 : 3.0);
                break;
            case Feel::snare:
                // A ghost note, soft, a little ahead; the backbeat laid back.
                shift[index] = note.velocity < 60 ? -chance.between(1.0, 3.0) : chance.between(2.0, 5.0);
                accent[index] = chance.around(3.0);
                break;
            case Feel::hats:
            {
                const auto sixteenth = static_cast<int>(std::lround(note.startBeats * 4.0)) % 4;
                constexpr double pattern[4] = {1.0, 0.7, 0.85, 0.7};
                shift[index] = sixteenth % 2 == 1 ? chance.between(3.0, 8.0) : chance.around(1.5);
                accent[index] =
                    static_cast<double>(note.velocity) * (pattern[sixteenth] - 1.0) + chance.around(3.0);
                break;
            }
            case Feel::percussion:
            case Feel::chords:
                shift[index] = chance.around(3.0);
                accent[index] = chance.around(4.0);
                break;
            }
        }
    }

    std::vector<Moved> moved(count);
    for (std::size_t index = 0; index < count; ++index)
    {
        const auto& note = notes[index];
        const auto ms = std::clamp(shift[index] * amount, -maxMilliseconds, maxMilliseconds);
        const auto change = std::clamp(
            static_cast<int>(std::lround(accent[index] * amount)), -maxVelocityChange, maxVelocityChange);
        auto start = std::max(0.0, note.startBeats + ms * perMs);
        if (settings.patternLength > 0.0 &&
            note.startBeats + note.lengthBeats <= settings.patternLength + epsilon)
            start = std::min(start, std::max(note.startBeats, settings.patternLength - note.lengthBeats));
        // Ending with the pattern, earlier: the length read from the notes would shrink at the next edit
        // by hand, and the loop drift a few milliseconds each pass.
        if (settings.patternLength > 0.0 &&
            std::abs(note.startBeats + note.lengthBeats - settings.patternLength) <= epsilon)
            start = note.startBeats;
        moved[index] = {
            note.id, start, std::clamp(note.velocity + change, Note::lowestVelocity, Note::highestVelocity)};
    }

    // Never past another note of the same pitch: a note that ended before the next one still does,
    // pulled back if it must (by less than the next one's own shift, so within the bounds).
    std::map<int, std::vector<std::size_t>> byPitch;
    for (const auto index : order)
        byPitch[notes[index].pitch].push_back(index);
    for (auto& [pitch, same] : byPitch)
    {
        for (auto at = same.size(); at-- > 1;)
        {
            const auto earlier = same[at - 1];
            const auto later = same[at];
            if (notes[earlier].startBeats + notes[earlier].lengthBeats <= notes[later].startBeats + epsilon)
                moved[earlier].startBeats =
                    std::max(0.0,
                             std::min(moved[earlier].startBeats,
                                      moved[later].startBeats - notes[earlier].lengthBeats));
        }
        // Held at the start of the pattern, the earlier one pushes the later back where it was at most.
        for (std::size_t at = 1; at < same.size(); ++at)
        {
            const auto earlier = same[at - 1];
            const auto later = same[at];
            if (notes[earlier].startBeats + notes[earlier].lengthBeats <= notes[later].startBeats + epsilon)
                moved[later].startBeats =
                    std::max(moved[later].startBeats, moved[earlier].startBeats + notes[earlier].lengthBeats);
        }
    }
    return moved;
}

std::vector<std::unique_ptr<Command>> rowCommands(const ProjectState& state,
                                                  ClipId row,
                                                  const std::vector<NoteId>& picked,
                                                  std::optional<Feel> feel,
                                                  double amount,
                                                  std::uint64_t seed,
                                                  std::optional<Feel>* shown)
{
    std::vector<std::unique_ptr<Command>> commands;
    const auto* clip = state.findClip(row);
    if (clip == nullptr)
        return commands;
    const auto owner = state.patternOfClip(clip->id);
    const auto* pattern = owner ? state.findPattern(owner.value()) : nullptr;
    const auto* track = state.findTrack(clip->trackId);
    if (pattern == nullptr || track == nullptr)
        return commands;
    std::vector<Note> notes;
    for (const auto& note : clip->notes)
        if (picked.empty() || std::find(picked.begin(), picked.end(), note.id) != picked.end())
            notes.push_back(note);
    if (notes.empty())
        return commands;

    Settings settings{};
    settings.feel = feel.value_or(feelOf(*track, clip->notes));
    settings.amount = amount;
    settings.seed = seed;
    // The tempo where the pattern is laid: a few milliseconds, read at its first block.
    const auto placements = state.placementsOf(pattern->id);
    const auto* laid = placements.empty() ? nullptr : placements.front();
    settings.beatsPerSecond = state.tempoAt(laid != nullptr ? laid->startBeats : 0.0) / 60.0;
    settings.beatsPerBar = static_cast<int>(std::lround(state.beatsPerBar()));
    settings.patternLength = pattern->lengthBeats;
    if (shown != nullptr && !shown->has_value())
        *shown = settings.feel;

    const auto moved = plan(notes, settings);
    for (std::size_t index = 0; index < notes.size(); ++index)
    {
        if (std::abs(moved[index].startBeats - notes[index].startBeats) > 1e-9)
            commands.push_back(std::make_unique<MoveNote>(
                clip->id, notes[index].id, notes[index].pitch, moved[index].startBeats));
        if (moved[index].velocity != notes[index].velocity)
            commands.push_back(
                std::make_unique<SetNoteVelocity>(clip->id, notes[index].id, moved[index].velocity));
    }
    return commands;
}

} // namespace daw::domain::humanize
