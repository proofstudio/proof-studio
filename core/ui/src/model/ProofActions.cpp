// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/ui/model/ProofActions.h"

#include "daw/domain/Numbers.h"
#include "daw/domain/Tr.h"
#include "daw/domain/direction/Direction.h"
#include "daw/domain/generation/Continuation.h"
#include "daw/domain/project/PatternNames.h"
#include "daw/domain/tidy/Roles.h"
#include "daw/ui/model/Inserts.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>

namespace daw::ui::proof
{
namespace
{

using domain::generation::Role;
using domain::generation::Transform;

struct Entry
{
    Action action;
    std::string_view label;
    std::optional<Transform> transform;
};

constexpr std::array entries{
    Entry{Action::variation, trKey("Une variation"), Transform::variation},
    Entry{Action::chordsBelow, trKey("Des accords dessous"), std::nullopt},
    Entry{Action::darker, trKey("Plus sombre"), Transform::darker},
    Entry{Action::brighter, trKey("Plus lumineux"), Transform::brighter},
    Entry{Action::humanize, trKey("Humaniser"), std::nullopt}, // the trial of Ctrl+H (domain::humanize)
    Entry{Action::calmer, trKey("Plus calme"), Transform::calmer},
    Entry{Action::busier, trKey("Plus chargé"), Transform::busier},
    Entry{Action::sameRhythm, trKey("Même rythme, autres notes"), Transform::keepRhythm},
    Entry{Action::otherRhythm, trKey("Mêmes notes, autre rythme"), Transform::keepPitches},
    Entry{Action::separateStems, trKey("Séparer en stems"), std::nullopt},
    Entry{Action::makeReference, trKey("En faire la référence"), std::nullopt},
    Entry{Action::mixLikeThis, trKey("Mixer comme ce morceau"), std::nullopt},
    Entry{Action::mixStrip, trKey("Mixer cette tranche"), std::nullopt},
    Entry{Action::mixSong, trKey("Mixer le morceau"), std::nullopt},
    Entry{Action::startFromSong, trKey("Partir d'un morceau"), std::nullopt},
    Entry{Action::arrange, trKey("Arranger comme la référence"), std::nullopt},
    Entry{Action::kit, trKey("Un kit dans mes samples"), std::nullopt},
    Entry{Action::buses, trKey("Proposer des inserts"), std::nullopt},
    Entry{Action::suite, trKey("La suite"), std::nullopt},
    Entry{Action::tune, trKey("Accorder en do"), std::nullopt},
    Entry{Action::replace, trKey("Remplacer ce son"), std::nullopt},
    Entry{Action::transcribe, trKey("En faire des notes"), std::nullopt},
    Entry{Action::sing, trKey("Chanter"), std::nullopt},
    Entry{Action::readSong, trKey("Lire mon morceau"), std::nullopt},
};

[[nodiscard]] const Entry& entryOf(Action action) noexcept
{
    return entries[static_cast<std::size_t>(action)];
}

// « 2 mesures », « 1,5 mesure »: a length read in bars.
[[nodiscard]] std::string bars(double beats, double beatsPerBar)
{
    const auto count = beats / std::max(1.0, beatsPerBar);
    if (std::abs(count - std::round(count)) < 1e-6)
        return tr("{1} {1|mesure|mesures}", std::lround(count));
    return tr("{1}{2<2| mesure| mesures}", domain::written(count, 1), domain::written(count, 1));
}

[[nodiscard]] std::string join(const std::vector<std::string>& parts)
{
    std::string out;
    for (const auto& part : parts)
    {
        if (part.empty())
            continue;
        out += (out.empty() ? "" : " · ") + part;
    }
    return out;
}

// The key in words, as the suite says it: one reading, in the domain.
[[nodiscard]] std::string said(const std::optional<domain::generation::Key>& key)
{
    return key.has_value() ? domain::generation::describe(*key) : std::string{};
}

[[nodiscard]] const domain::Clip* rowOf(const domain::Pattern& pattern, domain::TrackId track)
{
    return pattern.findClipForTrack(track);
}

// What is chosen, if it is still there: an undo or a removal can take it
// away, and the panel then speaks of the song, as with nothing chosen.
Focus live(const domain::ProjectState& state, const Focus& focus)
{
    auto gone = false;
    switch (focus.kind)
    {
    case Focus::Kind::block:
    case Focus::Kind::notes:
    {
        const auto* placement = state.findPlacement(focus.placement);
        gone = placement == nullptr;
        // Notes whose row an undo took away (the chords of « Des accords
        // dessous »): their block is still there, and is what is chosen.
        const auto* pattern = gone ? nullptr : state.findPattern(placement->patternId);
        if (focus.kind == Focus::Kind::notes && pattern != nullptr && rowOf(*pattern, focus.track) == nullptr)
        {
            Focus block;
            block.kind = Focus::Kind::block;
            block.placement = focus.placement;
            return block;
        }
        break;
    }
    case Focus::Kind::channel:
        gone = state.findTrack(focus.track) == nullptr;
        break;
    case Focus::Kind::audioClip:
        gone = state.findAudioClip(focus.audio) == nullptr;
        break;
    case Focus::Kind::strip:
        gone = state.findStrip(focus.track) == nullptr;
        break;
    case Focus::Kind::nothing:
    case Focus::Kind::several:
    default:
        break;
    }
    return gone ? Focus{} : focus;
}

[[nodiscard]] int notesBetween(const domain::Clip* row, double from, double to)
{
    if (row == nullptr)
        return 0;
    return static_cast<int>(std::count_if(row->notes.begin(),
                                          row->notes.end(),
                                          [&](const domain::Note& note) {
                                              return note.startBeats >= from - 1e-9 &&
                                                     note.startBeats < to - 1e-9;
                                          }));
}

[[nodiscard]] std::string quoted(std::string_view kind, std::string_view name)
{
    return std::string{kind} + " " + domain::quoted(name);
}

} // namespace

std::optional<Target> targetOf(const domain::ProjectState& state, const Focus& chosen)
{
    const auto focus = live(state, chosen);
    const domain::Pattern* pattern = nullptr;
    if (focus.kind == Focus::Kind::block || focus.kind == Focus::Kind::notes)
    {
        const auto* placement = state.findPlacement(focus.placement);
        pattern = placement != nullptr ? state.findPattern(placement->patternId) : nullptr;
    }
    else if (focus.kind == Focus::Kind::channel)
    {
        // The pattern on screen when it has the channel, else the channel's
        // own: the first that has notes on it, a pattern per channel being the
        // rule of the canvas.
        pattern = state.findPattern(focus.pattern);
        if (pattern != nullptr && pattern->findClipForTrack(focus.track) == nullptr)
            pattern = nullptr;
        for (const auto& candidate : state.patterns())
        {
            if (pattern != nullptr)
                break;
            const auto* row = candidate.findClipForTrack(focus.track);
            if (row != nullptr && !row->notes.empty())
                pattern = &candidate;
        }
    }
    if (pattern == nullptr || pattern->clips.empty())
        return std::nullopt;

    Target target{pattern->id, focus.track, 0.0, pattern->lengthBeats};
    if (focus.kind == Focus::Kind::notes)
    {
        target.fromBeats = focus.fromBeats;
        target.toBeats = focus.toBeats;
    }
    else if (focus.kind == Focus::Kind::block)
    {
        // The pattern's own row: the first with notes. Rows are appended, and
        // « Des accords dessous » adds the chords after it.
        const auto own = std::find_if(pattern->clips.begin(),
                                      pattern->clips.end(),
                                      [](const domain::Clip& row) { return !row.notes.empty(); });
        target.track = (own != pattern->clips.end() ? own : pattern->clips.begin())->trackId;
    }
    if (rowOf(*pattern, target.track) == nullptr)
        return std::nullopt;
    return target;
}

namespace
{

// What the generator writes on that track: its role in the mix, else what its
// name, its sound or its notes say; a sample channel plays a rhythm.
Role roleOf(const domain::ProjectState& state, domain::TrackId track)
{
    const auto* found = state.findTrack(track);
    if (found == nullptr)
        return Role::melody;
    if (found->sample.has_value())
        return Role::rhythm;
    if (found->role.has_value())
    {
        switch (*found->role)
        {
        case domain::MixRole::kick:
        case domain::MixRole::snare:
        case domain::MixRole::hats:
        case domain::MixRole::percussion:
            return Role::rhythm;
        case domain::MixRole::bass:
            return Role::bass;
        case domain::MixRole::chords:
            return Role::chords;
        case domain::MixRole::melody:
        case domain::MixRole::vocal:
        case domain::MixRole::fx:
        default:
            return Role::melody;
        }
    }
    return domain::tidy::generationRole(domain::tidy::classifyTrack(state, track).family)
        .value_or(Role::melody);
}

} // namespace

domain::TrackId chordsChannel(const domain::ProjectState& state, domain::TrackId besides)
{
    for (const auto& track : state.tracks())
    {
        if (track.id != besides && !track.sample.has_value() && track.role == domain::MixRole::chords)
            return track.id;
    }
    for (const auto& track : state.tracks())
    {
        if (track.id == besides || track.sample.has_value() || track.role.has_value())
            continue;
        const auto family = domain::tidy::classifyTrack(state, track.id).family;
        if (family == domain::tidy::Family::chords || family == domain::tidy::Family::pad)
            return track.id;
    }
    return {};
}

namespace
{

// What the notes of the chosen thing offer.
[[nodiscard]] std::vector<Action> notesDoors(const domain::ProjectState& state, const Focus& chosen)
{
    const auto focus = live(state, chosen);
    switch (focus.kind)
    {
    case Focus::Kind::nothing:
    {
        std::vector<Action> out{Action::startFromSong};
        if (const auto& direction = state.direction();
            !direction.empty() && !domain::direction::combine(direction).sections.empty())
            out.push_back(Action::arrange);
        // Nothing in the song, nothing to mix nor to send to a bus: a new project has its
        // « Synth » channel and no block.
        if (state.arrangement().empty() && state.audioClips().empty())
            out.push_back(Action::kit);
        else
        {
            // « Lire mon morceau » first: with a direction, « Proposer des inserts » falls past the
            // fifth.
            out.insert(out.begin(), Action::readSong);
            out.insert(out.end(), {Action::mixSong, Action::kit, Action::buses});
        }
        return out;
    }
    case Focus::Kind::audioClip:
        if (state.findAudioClip(focus.audio) == nullptr)
            return {};
        return {Action::separateStems, Action::transcribe, Action::makeReference, Action::mixLikeThis};
    case Focus::Kind::strip:
        if (focus.track == state.master().id)
            return {Action::mixSong};
        return state.isBus(focus.track) ? std::vector<Action>{Action::mixStrip} : std::vector<Action>{};
    case Focus::Kind::several:
        return {};
    case Focus::Kind::block:
    case Focus::Kind::notes:
    case Focus::Kind::channel:
    default:
        break;
    }

    const auto target = targetOf(state, focus);
    if (!target.has_value())
        return {};
    const auto* pattern = state.findPattern(target->pattern);
    if (notesBetween(rowOf(*pattern, target->track), target->fromBeats, target->toBeats) == 0)
        return {}; // nothing to rework: an empty block offers nothing

    // « Chanter », when a note of the row has a word (Ctrl+L): shown() puts it first.
    const auto* row = rowOf(*pattern, target->track);
    const auto sings =
        row != nullptr && std::any_of(row->notes.begin(),
                                      row->notes.end(),
                                      [](const domain::Note& note) { return !note.lyric.empty(); });
    auto doors = [&]() -> std::vector<Action>
    {
        switch (roleOf(state, target->track))
        {
        case Role::rhythm:
            return {Action::suite,
                    Action::variation,
                    Action::busier,
                    Action::calmer,
                    Action::humanize,
                    Action::otherRhythm};
        case Role::chords:
            return {Action::suite,
                    Action::variation,
                    Action::darker,
                    Action::brighter,
                    Action::humanize,
                    Action::sameRhythm,
                    Action::calmer,
                    Action::busier,
                    Action::otherRhythm};
        case Role::melody:
        case Role::bass:
        default:
            return {Action::suite,
                    Action::variation,
                    Action::chordsBelow,
                    Action::darker,
                    Action::humanize,
                    Action::calmer,
                    Action::brighter,
                    Action::busier,
                    Action::sameRhythm,
                    Action::otherRhythm};
        }
    }();
    if (sings)
        doors.push_back(Action::sing);
    return doors;
}

} // namespace

std::vector<Action> candidates(const domain::ProjectState& state, const Focus& chosen)
{
    // A sampler channel: its tuning when its sound has a clear pitch, another sound, then what its
    // notes offer.
    auto out = notesDoors(state, chosen);
    if (const auto* track = chosen.kind == Focus::Kind::channel ? state.findTrack(chosen.track) : nullptr;
        track != nullptr && track->sample.has_value())
    {
        out.insert(out.begin(), Action::replace);
        if (chosen.pitched)
            out.insert(out.begin(), Action::tune);
    }
    return out;
}

std::vector<Action> shown(const domain::ProjectState& state, const Focus& focus, const Kept& kept)
{
    auto out = candidates(state, focus);
    const auto count = [&kept](Action action)
    {
        const auto found = kept.find(key(action));
        return found != kept.end() ? found->second : 0;
    };
    auto total = 0;
    for (const auto& [name, times] : kept)
        total += times;
    if (total >= keptBeforeOrdering)
        std::stable_sort(
            out.begin(), out.end(), [&](Action lhs, Action rhs) { return count(lhs) > count(rhs); });
    // « La suite » stays first on a block, whatever was kept (a drum block too);
    // on a sampler channel, its tuning, then another sound.
    // « Chanter » before them all, on a block whose notes have lyrics.
    // « Lire mon morceau » first on the song.
    for (const auto first : {Action::suite, Action::replace, Action::tune, Action::sing, Action::readSong})
        if (const auto found = std::find(out.begin(), out.end(), first); found != out.end())
            std::rotate(out.begin(), found, found + 1);
    if (out.size() > shownAtMost)
        out.resize(shownAtMost);
    return out;
}

Headline
headline(const domain::ProjectState& state, const Focus& chosen, const std::vector<domain::TrackId>& unkept)
{
    const auto focus = live(state, chosen);
    const auto perBar = state.beatsPerBar();
    switch (focus.kind)
    {
    case Focus::Kind::block:
    case Focus::Kind::notes:
    case Focus::Kind::channel:
    {
        const auto target = targetOf(state, focus);
        const auto* pattern = target.has_value() ? state.findPattern(target->pattern) : nullptr;
        const auto* track =
            target.has_value() ? state.findTrack(target->track) : state.findTrack(focus.track);
        if (focus.kind == Focus::Kind::channel)
        {
            return {quoted(tr("Canal"), track != nullptr ? track->name : std::string{}),
                    pattern != nullptr ? join({quoted("pattern", domain::shownName(state, *pattern)),
                                               bars(pattern->lengthBeats, perBar)})
                                       : std::string{}};
        }
        if (pattern == nullptr || track == nullptr)
        {
            // A block whose pattern has no row yet.
            const auto* placement = state.findPlacement(focus.placement);
            const auto* empty = placement != nullptr ? state.findPattern(placement->patternId) : nullptr;
            if (focus.kind == Focus::Kind::block && empty != nullptr)
                return {quoted(tr("Bloc"), domain::shownName(state, *empty)), tr("vide")};
            return {tr("Rien de choisi"), {}};
        }

        const auto role = roleOf(state, track->id);
        const auto* row = rowOf(*pattern, track->id);
        const auto what = role == Role::rhythm
                              ? tr("{1} {1|coup|coups}", notesBetween(row, 0.0, pattern->lengthBeats))
                              : said(domain::generation::keyOfRow(state, pattern->id, track->id, unkept));
        if (focus.kind == Focus::Kind::notes)
        {
            const auto first = static_cast<int>(std::floor(focus.fromBeats / perBar + 1e-9)) + 1;
            const auto last = std::max(first, static_cast<int>(std::ceil(focus.toBeats / perBar - 1e-9)));
            return {tr("{1} {1|note|notes}", focus.count) + " · " + track->name,
                    join({first == last ? tr("mesure {1}", first) : tr("mesures {1} à {2}", first, last),
                          std::string{domain::generation::describe(role)}})};
        }
        const auto* placement = state.findPlacement(focus.placement);
        const auto empty = row == nullptr || row->notes.empty();
        return {
            quoted(tr("Bloc"), domain::shownName(state, *pattern)),
            join({bars(placement != nullptr ? state.playedLength(*placement) : pattern->lengthBeats, perBar),
                  empty ? std::string{tr("vide")} : std::string{domain::generation::describe(role)},
                  empty ? std::string{} : what})};
    }
    case Focus::Kind::audioClip:
    {
        const auto* clip = state.findAudioClip(focus.audio);
        if (clip == nullptr)
            return {tr("Rien de choisi"), {}};
        const auto seconds =
            static_cast<int>(std::lround(clip->sample.playedSeconds(state.tempoAt(clip->startBeats))));
        char length[16];
        std::snprintf(length, sizeof length, "%d:%02d", seconds / 60, seconds % 60);
        return {quoted(tr("Clip"), clip->sample.name),
                join({length, tr("mesure {1}", static_cast<int>(clip->startBeats / perBar) + 1)})};
    }
    case Focus::Kind::strip:
    {
        if (focus.track == state.master().id)
            return {"Master", tr("le morceau entier")};
        const auto* bus = state.findStrip(focus.track);
        if (bus == nullptr)
            return {tr("Rien de choisi"), {}};
        const auto feeding =
            std::count_if(state.tracks().begin(),
                          state.tracks().end(),
                          [&](const domain::Track& track) { return track.output == bus->id; });
        return {tr("Insert {1}", inserts::label(state, bus->id)),
                join({tr("{1} {1|canal|canaux}", feeding), tr("{1} {1|effet|effets}", bus->plugins.size())})};
    }
    case Focus::Kind::several:
        return {tr("{1} {1|bloc choisi|blocs choisis}", focus.count),
                tr("Choisis un seul bloc pour le retoucher")};
    case Focus::Kind::nothing:
    default:
    {
        const auto bpm = state.tempoAt(0.0);
        const auto tempo = domain::written(bpm, std::abs(bpm - std::round(bpm)) < 0.05 ? 0 : 1) + " BPM";
        return {tr("Le morceau"),
                join({tempo,
                      said(domain::generation::keyOfSong(state, unkept)),
                      tr("{1} {1|canal|canaux}", state.tracks().size())})};
    }
    }
}

std::string_view label(Action action) noexcept
{
    return tr(entryOf(action).label);
}

std::string_view key(Action action) noexcept
{
    if (const auto transform = entryOf(action).transform; transform.has_value())
        return domain::generation::nameOf(*transform);
    switch (action)
    {
    case Action::chordsBelow:
        return "chords_below";
    case Action::humanize:
        return domain::generation::humanizeName;
    case Action::separateStems:
        return "stems";
    case Action::makeReference:
        return "reference";
    case Action::mixLikeThis:
        return "mix_like";
    case Action::mixStrip:
        return "mix_strip";
    case Action::mixSong:
        return "mix_song";
    case Action::startFromSong:
        return "start_from_song";
    case Action::arrange:
        return "arrange";
    case Action::kit:
        return "kit";
    case Action::suite:
        return "suite";
    case Action::tune:
        return "tune";
    case Action::replace:
        return "replace";
    case Action::transcribe:
        return "notes";
    case Action::sing:
        return "sing";
    case Action::readSong:
        return "read_song";
    case Action::buses:
    default:
        return "buses";
    }
}

std::optional<Transform> transformOf(Action action) noexcept
{
    return entryOf(action).transform;
}

bool mixes(Action action) noexcept
{
    return action == Action::mixLikeThis || action == Action::mixStrip || action == Action::mixSong;
}

bool noMusic(const domain::ProjectState& state)
{
    if (!state.arrangement().empty() || !state.audioClips().empty())
        return false;
    for (const auto& pattern : state.patterns())
        for (const auto& clip : pattern.clips)
            if (!clip.notes.empty())
                return false;
    return true;
}

namespace
{

// The sentence card for what is chosen: a part the AI writes, never a drum (the generator's).
std::optional<Prompt> asked(const domain::ProjectState& state, const Focus& chosen)
{
    const auto focus = live(state, chosen);
    if (focus.kind == Focus::Kind::nothing)
    {
        if (noMusic(state))
            return std::nullopt; // the departures say how to start
        const auto& tracks = state.tracks();
        if (std::any_of(tracks.begin(),
                        tracks.end(),
                        [&state](const domain::Track& track)
                        { return roleOf(state, track.id) == Role::bass; }))
            return std::nullopt;
        return Prompt{Prompt::Kind::ask, {}, tr("Ajoute une basse"), tr("Ajoute une basse au morceau.")};
    }
    if (focus.kind != Focus::Kind::block && focus.kind != Focus::Kind::notes &&
        focus.kind != Focus::Kind::channel)
        return std::nullopt;
    const auto target = targetOf(state, focus);
    const auto* track = state.findTrack(target.has_value() ? target->track : focus.track);
    if (track == nullptr || state.isBus(track->id))
        return std::nullopt;
    const std::string on = tr(" sur le canal « {1} ».", track->name);
    switch (roleOf(state, track->id))
    {
    case Role::melody:
        return Prompt{Prompt::Kind::ask, {}, tr("Écris une mélodie ici"), tr("Écris une mélodie{1}", on)};
    case Role::bass:
        return Prompt{Prompt::Kind::ask, {}, tr("Écris une basse ici"), tr("Écris une basse{1}", on)};
    case Role::chords:
        return Prompt{Prompt::Kind::ask, {}, tr("Écris des accords ici"), tr("Écris des accords{1}", on)};
    case Role::rhythm:
    default:
        return std::nullopt;
    }
}

} // namespace

std::vector<Prompt> prompts(const domain::ProjectState& state, const Focus& focus, const Kept& kept)
{
    std::vector<Prompt> out;
    if (noMusic(state))
    {
        out.push_back({Prompt::Kind::beat, {}, tr("Fais-moi un beat"), {}});
        out.push_back({Prompt::Kind::firstBeat, {}, tr("Ton premier beat"), {}});
    }
    // The sentence card before the doors: a short panel hides the last cards, as it hid the last doors.
    if (auto sentence = asked(state, focus); sentence.has_value())
        out.push_back(std::move(*sentence));
    for (const auto action : shown(state, focus, kept))
        out.push_back({Prompt::Kind::door, action, std::string{label(action)}, {}});
    if (out.size() > promptsAtMost)
        out.resize(promptsAtMost);
    return out;
}

} // namespace daw::ui::proof
