// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/domain/direction/Arrangement.h"

#include "daw/domain/Numbers.h"
#include "daw/domain/Tr.h"
#include "daw/domain/commands/PatternCommands.h"
#include "daw/domain/mix/Decision.h"
#include "daw/domain/project/ProjectState.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <map>

namespace daw::domain::direction
{

namespace
{

constexpr std::size_t drums = drumsStem;
constexpr std::size_t bass = bassStem;
constexpr std::size_t other = otherStem;

std::optional<std::size_t> stemOf(MixRole role)
{
    switch (role)
    {
    case MixRole::kick:
    case MixRole::snare:
    case MixRole::hats:
    case MixRole::percussion:
        return drums;
    case MixRole::bass:
        return bass;
    case MixRole::chords:
    case MixRole::melody:
        return other;
    case MixRole::vocal:
    case MixRole::fx:
        break;
    }
    return std::nullopt;
}

Said stemWord(std::size_t stem)
{
    return tr(stem == drums ? "batterie" : stem == bass ? "basse" : "le reste");
}

// The lowest first: what a quiet section gives up before the rest.
int depth(std::size_t stem)
{
    return stem == bass ? 0 : stem == drums ? 1 : 2;
}

std::string bars(const GridSection& section)
{
    constexpr double beatsPerBar = 4.0;
    const auto first = firstBar(section, beatsPerBar);
    const auto last = lastBar(section, beatsPerBar);
    return first == last ? tr("mesure {1}", first) : tr("mesures {1} à {2}", first, last);
}

} // namespace

Arrangement arrangeLikeReference(const ProjectState& state, const std::vector<TrackId>& unkept)
{
    Arrangement out;
    const auto& direction = state.direction();
    if (direction.references.empty())
    {
        out.refused = tr("Aucune référence : ajoute-en une au panneau Direction (F11).");
        return out;
    }
    const auto combined = combine(direction);
    const auto grid = onGrid(combined);
    if (grid.empty() || grid.size() != combined.sections.size())
    {
        out.refused = tr("La référence n'a pas de sections sur des mesures : aucun tempo n'y a été lu.");
        return out;
    }

    // The patterns that follow a stem, in the project's order: none without a note, none on a channel
    // not kept yet.
    std::vector<Arranged> arranged;
    const Pattern* drumsKept = nullptr;
    double drumsDensity = 0.0;
    const auto notesOf = [](const Pattern& pattern)
    {
        std::size_t count = 0;
        for (const auto& clip : pattern.clips)
            count += clip.notes.size();
        return count;
    };
    for (const auto& pattern : state.patterns())
    {
        const auto waits =
            std::any_of(pattern.clips.begin(),
                        pattern.clips.end(),
                        [&unkept](const Clip& clip)
                        { return std::find(unkept.begin(), unkept.end(), clip.trackId) != unkept.end(); });
        if (notesOf(pattern) == 0 || waits)
            continue;
        for (const auto& clip : pattern.clips)
        {
            const auto guess = mix::guessRole(state, clip.trackId, nullptr);
            const auto stem = guess.known ? stemOf(guess.role) : std::nullopt;
            if (!stem)
                continue;
            const auto* track = state.findTrack(clip.trackId);
            arranged.push_back({pattern.id,
                                pattern.lengthBeats,
                                *stem,
                                !pattern.name.empty() ? pattern.name
                                : track != nullptr    ? track->name
                                                      : ""});
            if (*stem == drums)
            {
                const auto density =
                    static_cast<double>(notesOf(pattern)) / std::max(pattern.lengthBeats / 4.0, 1e-3);
                if (drumsKept == nullptr || density > drumsDensity)
                {
                    drumsKept = &pattern;
                    drumsDensity = density;
                }
            }
            break;
        }
    }
    // What these patterns played before goes, a drum pattern left out too; the rest stays.
    for (const auto& placement : state.arrangement())
        if (std::any_of(arranged.begin(),
                        arranged.end(),
                        [&placement](const Arranged& item) { return item.pattern == placement.patternId; }))
            out.removed.push_back(placement.id);
    // One drum pattern at a time: two of them laid together play over each other.
    if (drumsKept != nullptr)
        std::erase_if(arranged,
                      [drumsKept](const Arranged& item)
                      { return item.stem == drums && item.pattern != drumsKept->id; });
    if (arranged.empty())
    {
        out.refused = tr("Aucun pattern de batterie, de basse ou d'accords à poser.");
        return out;
    }

    auto removed = std::move(out.removed);
    out = arrange(combined.sections, grid, arranged);
    out.removed = std::move(removed);

    const auto bpm = state.tempoAt(0.0);
    if (std::abs(*combined.sectionsBpm - bpm) > tempoSaidFrom)
        out.said.push_back(
            tr("La référence joue à {1} BPM, le projet à {2} : ses sections gardent leurs mesures, pas leurs "
               "secondes ; posée sous le morceau, elle ne tombe pas sur elles.",
               static_cast<int>(std::lround(*combined.sectionsBpm)),
               static_cast<int>(std::lround(bpm))));
    return out;
}

Arrangement arrange(const std::vector<Section>& sections,
                    const std::vector<GridSection>& grid,
                    const std::vector<Arranged>& arranged)
{
    Arrangement out;
    // Per letter, the mean activity of each stem and the mean level.
    struct Letter
    {
        std::array<double, 4> activity{};
        double loudness{0.0};
        int count{0};
    };
    std::map<char, Letter> letters;
    double loudest = -1000.0;
    for (const auto& section : sections)
    {
        auto& letter = letters[section.label];
        for (std::size_t stem = 0; stem < 4; ++stem)
            letter.activity[stem] += section.activity[stem];
        letter.loudness += section.loudnessDb;
        ++letter.count;
    }
    for (auto& [label, letter] : letters)
    {
        for (auto& share : letter.activity)
            share /= letter.count;
        letter.loudness /= letter.count;
        loudest = std::max(loudest, letter.loudness);
    }

    // The choice of each letter.
    std::map<char, std::pair<std::vector<const Arranged*>, bool>> chosen;
    for (const auto& [label, letter] : letters)
    {
        std::vector<const Arranged*> playing;
        for (const auto& item : arranged)
            if (letter.activity[item.stem] >= playsFrom)
                playing.push_back(&item);
        const auto quieter = letter.loudness < loudest - quieterDb && playing.size() > 1;
        if (quieter)
        {
            auto byDepth = playing;
            std::stable_sort(byDepth.begin(),
                             byDepth.end(),
                             [](const Arranged* a, const Arranged* b)
                             { return depth(a->stem) < depth(b->stem); });
            const auto drop = playing.size() / 2;
            const std::vector<const Arranged*> dropped(byDepth.begin(),
                                                       byDepth.begin() + static_cast<std::ptrdiff_t>(drop));
            std::erase_if(playing,
                          [&dropped](const Arranged* item)
                          { return std::find(dropped.begin(), dropped.end(), item) != dropped.end(); });
        }
        chosen[label] = {playing, quieter};
    }

    for (const auto& section : grid)
    {
        const auto& [playing, quieter] = chosen[section.label];
        ArrangedSection made{section, {}, quieter};
        std::string names;
        for (const auto* item : playing)
        {
            made.patterns.push_back(item->pattern);
            names += (names.empty() ? "" : ", ") + item->name;
            const auto length = std::max(item->lengthBeats, 1e-3);
            for (auto start = section.fromBeats; start < section.toBeats - 1e-9; start += length)
            {
                Laying laying{item->pattern, start, std::nullopt};
                if (section.toBeats - start < length - 1e-9)
                    laying.lengthBeats = section.toBeats - start;
                out.laid.push_back(laying);
            }
        }
        auto said = std::string{section.label} + ", " + bars(section) + colon() +
                    (names.empty() ? std::string{tr("rien")} : names);
        if (quieter)
        {
            std::string left;
            for (const auto& item : arranged)
                if (letters[section.label].activity[item.stem] >= playsFrom &&
                    std::find(playing.begin(), playing.end(), &item) == playing.end())
                    left += (left.empty() ? "" : ", ") + item.name + " (" + stemWord(item.stem) + ")";
            said += tr(" ; plus calme : sans {1}", left);
        }
        out.said.push_back(said + ".");
        out.sections.push_back(std::move(made));
    }
    return out;
}

std::vector<std::unique_ptr<Command>> commandsOf(const Arrangement& arrangement)
{
    std::vector<std::unique_ptr<Command>> commands;
    for (const auto& placement : arrangement.removed)
        commands.push_back(std::make_unique<RemovePlacement>(placement));
    for (const auto& laying : arrangement.laid)
        commands.push_back(std::make_unique<PlacePattern>(
            PlacementId::generate(), laying.pattern, laying.startBeats, LaneId{}, 0.0, laying.lengthBeats));
    return commands;
}

} // namespace daw::domain::direction
