// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/domain/copilot/NotesWriting.h"

#include "daw/domain/Tr.h"
#include "daw/domain/generation/Continuation.h"
#include "daw/domain/generation/Harmony.h"
#include "daw/domain/midi/Midi.h"
#include "daw/domain/mix/Decision.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <set>
#include <utility>

namespace daw::domain::copilot
{
namespace
{

constexpr double epsilon = 1e-6;

// What a range is read over when nothing says how long the line will be, and where the read stops.
constexpr int contextLeastBars = 4;
constexpr int contextMostBars = 16;
constexpr std::size_t contextMostKicks = 64;
constexpr std::size_t contextMostClasses = 4;

// General MIDI: the two bass drums of a kit played on one channel.
constexpr std::array<int, 2> kickKeys{35, 36};

std::string plain(double value)
{
    auto written = std::to_string(std::round(value * 1000.0) / 1000.0);
    written.erase(written.find_last_not_of('0') + 1);
    if (!written.empty() && written.back() == '.')
        written.pop_back();
    return written;
}

Error refused(std::size_t index, const std::string& what)
{
    return fail(ErrorCode::invalidPayload, "notes[" + std::to_string(index) + "] : " + what);
}

double thousandth(double value)
{
    return std::round(value * 1000.0) / 1000.0;
}

void inTime(std::vector<generation::GhostNote>& notes)
{
    std::sort(notes.begin(),
              notes.end(),
              [](const generation::GhostNote& left, const generation::GhostNote& right)
              {
                  return left.startBeats != right.startBeats ? left.startBeats < right.startBeats
                                                             : left.pitch < right.pitch;
              });
}

// « Am », « F », « Bdim »: the triad of the key on this degree, with the third that sounds when only one
// does: the mi majeur that closes a bar in la mineur is « E », its sol sharp heard, not the key's « Em ».
std::string chordName(generation::Chord chord, generation::Key key, const std::vector<int>& classes)
{
    const auto& scale = generation::scaleOf(key.mode);
    const auto degree = static_cast<std::size_t>(((chord.root % 7) + 7) % 7);
    const auto third = (scale[(degree + 2) % 7] - scale[degree] + 12) % 12;
    const auto root = key.tonic + scale[degree];
    const auto sounds = [&](int interval)
    { return std::find(classes.begin(), classes.end(), (root + interval) % 12) != classes.end(); };
    auto name = std::string{generation::tonicName(root)};
    if (sounds(4) && !sounds(3))
        return name;
    if (generation::isDiminished(chord, key))
        return name + "dim";
    return third == 3 || (sounds(3) && !sounds(4)) ? name + "m" : name;
}

// Where a list of notes may start, and what the model is told of a note that does not.
struct Span
{
    double from{0.0};
    double reach{0.0};
    std::string before; // of a start under `from`
    std::string past;   // after « elle commence au temps N », of a start at `reach` or later
};

// [[start, length, pitch, velocity]], every note checked, in time. All of them hold or none is read.
Result<std::vector<generation::GhostNote>> readNoteList(const Value* found, double bar, const Span& span)
{
    const auto* items = found != nullptr ? found->asArray() : nullptr;
    if (items == nullptr || items->empty())
        return fail(ErrorCode::invalidPayload, tr("notes : la liste des notes manque ou elle est vide"));
    if (items->size() > static_cast<std::size_t>(writtenNotesLimit))
        return fail(ErrorCode::invalidPayload,
                    tr("notes : {1} notes, {2} au plus sur une ligne", items->size(), writtenNotesLimit));

    std::vector<generation::GhostNote> notes;
    notes.reserve(items->size());
    for (std::size_t index = 0; index < items->size(); ++index)
    {
        const auto* fields = (*items)[index].asArray();
        if (fields == nullptr || fields->size() != 4)
            return refused(index, tr("quatre nombres attendus, [début, durée, hauteur, vélocité]"));
        std::array<double, 4> numbers{};
        for (std::size_t field = 0; field < numbers.size(); ++field)
        {
            auto number = (*fields)[field].asDouble();
            if (!number || !std::isfinite(number.value()))
                return refused(index, tr("quatre nombres attendus, [début, durée, hauteur, vélocité]"));
            numbers[field] = number.value();
        }
        const auto [start, length, pitch, velocity] = numbers;

        if (std::abs(pitch - std::round(pitch)) > epsilon || pitch < Note::lowestPitch ||
            pitch > Note::highestPitch)
            return refused(index, tr("la hauteur {1} n'existe pas, un entier de 0 à 127", plain(pitch)));
        if (std::abs(velocity - std::round(velocity)) > epsilon || velocity < Note::lowestVelocity ||
            velocity > Note::highestVelocity)
            return refused(index, tr("la vélocité {1} n'existe pas, un entier de 1 à 127", plain(velocity)));
        if (length < writtenShortestBeats - epsilon)
            return refused(index,
                           tr("la durée {1} est trop courte pour s'entendre, {2} temps au moins",
                              plain(length),
                              plain(writtenShortestBeats)));
        if (length > writtenBarsLimit * bar)
            return refused(index, tr("la durée {1} temps est plus longue qu'un pattern", plain(length)));
        if (start < span.from)
            return refused(index, span.before);
        if (start > span.reach - epsilon)
            return refused(index, tr("elle commence au temps {1}{2}", plain(start), span.past));

        generation::GhostNote note{};
        note.startBeats = start;
        note.lengthBeats = length;
        note.pitch = static_cast<int>(std::lround(pitch));
        note.velocity = static_cast<int>(std::lround(velocity));
        notes.push_back(note);
    }

    inTime(notes);
    for (std::size_t index = 1; index < notes.size(); ++index)
    {
        const auto& before = notes[index - 1];
        const auto& note = notes[index];
        if (note.pitch == before.pitch && note.startBeats - before.startBeats < epsilon)
            return fail(ErrorCode::invalidPayload,
                        tr("notes : la hauteur {1} est écrite deux fois au temps {2}",
                           note.pitch,
                           plain(note.startBeats)));
    }
    return notes;
}

} // namespace

Value notesValue(const std::vector<generation::GhostNote>& notes)
{
    Value::Array items;
    items.reserve(notes.size());
    for (const auto& note : notes)
        items.push_back(Value::array({Value{thousandth(note.startBeats)},
                                      Value{thousandth(note.lengthBeats)},
                                      Value{static_cast<std::int64_t>(note.pitch)},
                                      Value{static_cast<std::int64_t>(note.velocity)}}));
    return Value::array(std::move(items));
}

Value WrittenNotes::toValue(double beatsPerBar) const
{
    auto lowest = Note::highestPitch;
    auto highest = Note::lowestPitch;
    for (const auto& note : notes)
    {
        lowest = std::min(lowest, note.pitch);
        highest = std::max(highest, note.pitch);
    }
    return Value::object({{"written", Value{static_cast<std::int64_t>(notes.size())}},
                          {"lowest", Value{static_cast<std::int64_t>(lowest)}},
                          {"highest", Value{static_cast<std::int64_t>(highest)}},
                          {"lengthBeats", Value{lengthBeats}},
                          {"bars", Value{thousandth(lengthBeats / beatsPerBar)}},
                          {"replaced", Value{replace}}});
}

namespace
{

Result<WrittenNotes> readLine(const ProjectState& state, const Value& payload, generation::Role role);

} // namespace

Result<WrittenNotes> readWrittenNotes(const ProjectState& state, const Value& payload)
{
    auto role = payload.stringAt("role");
    if (!role)
        return role.error();
    if (role.value() == "melody")
        return readLine(state, payload, generation::Role::melody);
    if (role.value() == "bass")
        return readLine(state, payload, generation::Role::bass);
    if (role.value() == "chords")
        return readLine(state, payload, generation::Role::chords);
    return fail(ErrorCode::invalidPayload,
                tr("role : melody, bass ou chords ; une batterie s'écrit avec pattern.generate"));
}

Result<WrittenNotes> readWrittenHits(const ProjectState& state, const Value& payload)
{
    return readLine(state, payload, generation::Role::rhythm);
}

namespace
{

Result<WrittenNotes> readLine(const ProjectState& state, const Value& payload, generation::Role role)
{
    auto clipText = payload.stringAt("clipId");
    if (!clipText)
        return clipText.error();
    auto clipId = ClipId::parse(clipText.value());
    if (!clipId)
        return fail(clipId.error().code, "clipId: " + clipId.error().message);

    const auto* clip = state.findClip(clipId.value());
    auto patternId = state.patternOfClip(clipId.value());
    const auto* pattern = clip != nullptr && patternId ? state.findPattern(patternId.value()) : nullptr;
    if (pattern == nullptr)
        return fail(ErrorCode::notFound, tr("clipId : aucune ligne de ce nom dans le projet"));

    WrittenNotes written{};
    written.clipId = clipId.value();
    written.patternId = pattern->id;
    written.role = role;

    if (const auto* found = payload.find("replace"); found != nullptr && !found->isNull())
    {
        auto replace = found->asBool();
        if (!replace)
            return fail(ErrorCode::invalidPayload, tr("replace : vrai ou faux"));
        written.replace = replace.value();
    }

    const auto bar = state.beatsPerBar();
    const auto reach = pattern->lengthFixed ? pattern->lengthBeats : writtenBarsLimit * bar;
    auto notes = readNoteList(
        payload.find("notes"),
        bar,
        Span{0.0,
             reach,
             tr("elle commence avant le début du pattern"),
             pattern->lengthFixed
                 ? tr(", après la fin du pattern ({1} temps, fixés à la main : écris dans ces temps)",
                      plain(reach))
                 : tr(", {1} mesures au plus", writtenBarsLimit)});
    if (!notes)
        return notes.error();
    written.notes = std::move(notes).value();

    // Whole bars up to its last note: a loop of fifteen beats and a half is a line that limps. The note
    // that rings past the last bar is cut by the block, as any note is.
    written.lengthBeats = pattern->lengthBeats;
    if (!pattern->lengthFixed)
    {
        const auto bars = std::floor(written.notes.back().startBeats / bar + epsilon) + 1.0;
        written.lengthBeats = std::max(pattern->lengthBeats, bars * bar);
    }
    return written;
}

} // namespace

NotesContext notesContext(const ProjectState& state,
                          std::optional<ClipId> clip,
                          std::optional<PatternId> patternId,
                          const std::vector<TrackId>& unkept)
{
    NotesContext context{};
    context.bpm = state.tempoAt(0.0);
    context.beatsPerBar = state.beatsPerBar();
    const auto bar = context.beatsPerBar;
    const auto left = [&unkept](TrackId id)
    { return std::find(unkept.begin(), unkept.end(), id) != unkept.end(); };

    const auto* own = clip ? state.findClip(*clip) : nullptr;
    if (own != nullptr)
    {
        if (const auto holder = state.patternOfClip(own->id); holder)
            patternId = holder.value();
        for (const auto& note : own->notes)
            context.own.push_back({note.pitch, note.velocity, note.startBeats, note.lengthBeats});
        inTime(context.own);
    }
    const auto* pattern = patternId ? state.findPattern(*patternId) : nullptr;

    struct Heard
    {
        TrackId track{};
        int pitch{0};
        double start{0.0}; // from the start of the range
        double length{0.0};
    };
    std::vector<Heard> heard;

    // What the song plays between two of its beats, every block unfolded as the engine plays it.
    const auto fromSong = [&](double from, double to)
    {
        for (const auto& placement : state.arrangement())
        {
            const auto* laid = state.findPattern(placement.patternId);
            if (laid == nullptr || !state.lanePlays(placement.laneId))
                continue;
            const auto length = state.playedLength(placement);
            if (length <= 0.0 || placement.startBeats >= to || placement.startBeats + length <= from)
                continue;
            for (const auto& row : laid->clips)
            {
                if (left(row.trackId) || (own != nullptr && row.id == own->id))
                    continue;
                for (const auto& note : midi::playedNotes(
                         row.notes, placement.offsetBeats, length, laid->lengthBeats, placement.repeats))
                {
                    const auto start = std::max(placement.startBeats + note.startBeats, from);
                    const auto end = std::min(placement.startBeats + note.startBeats + note.lengthBeats, to);
                    if (end - start > epsilon)
                        heard.push_back({row.trackId, note.pitch, start - from, end - start});
                }
            }
        }
    };

    const auto bounded = [bar](double beats)
    { return std::clamp(beats, contextLeastBars * bar, contextMostBars * bar); };

    const Placement* block = nullptr;
    if (pattern != nullptr)
        for (const auto* candidate : state.placementsOf(pattern->id))
            if (state.lanePlays(candidate->laneId) &&
                (block == nullptr || candidate->startBeats < block->startBeats))
                block = candidate;

    if (block != nullptr)
    {
        context.laid = true;
        context.lengthBeats = bounded(state.playedLength(*block));
        fromSong(block->startBeats, block->startBeats + context.lengthBeats);
    }
    else if (pattern != nullptr)
    {
        context.lengthBeats = std::min(pattern->lengthBeats, contextMostBars * bar);
        for (const auto& row : pattern->clips)
        {
            if (left(row.trackId) || (own != nullptr && row.id == own->id))
                continue;
            for (const auto& note : row.notes)
                if (note.startBeats < context.lengthBeats - epsilon)
                    heard.push_back({row.trackId,
                                     note.pitch,
                                     note.startBeats,
                                     std::min(note.lengthBeats, context.lengthBeats - note.startBeats)});
        }
    }
    if (heard.empty() && block == nullptr)
    {
        // Nothing of its own to hear: the song from its start.
        double end = 0.0;
        for (const auto& placement : state.arrangement())
            if (state.lanePlays(placement.laneId))
                end = std::max(end, placement.startBeats + state.playedLength(placement));
        context.laid = end > 0.0;
        context.lengthBeats = bounded(end);
        fromSong(0.0, context.lengthBeats);
    }

    context.key = own != nullptr && pattern != nullptr
                      ? generation::keyOfRow(state, pattern->id, own->trackId, unkept)
                      : generation::keyOfSong(state, unkept);

    // The channels, each read once: what it is, and whether it says something of the harmony (the rule of
    // Context::of: not a sample, not a drum, not a row of one pitch).
    struct Channel
    {
        mix::RoleGuess role;
        bool drums{false};
        bool sample{false};
        std::set<int> pitches;
        int notes{0};
    };
    std::map<TrackId, Channel> channels;
    for (const auto& note : heard)
    {
        const auto [found, fresh] = channels.try_emplace(note.track);
        auto& channel = found->second;
        if (fresh)
        {
            channel.role = mix::guessRole(state, note.track, nullptr);
            channel.drums = generation::playsDrums(state, note.track);
            const auto* track = state.findTrack(note.track);
            channel.sample = track != nullptr && track->sample.has_value();
        }
        channel.pitches.insert(note.pitch);
        ++channel.notes;
    }
    const auto harmonic = [&channels](const Heard& note)
    {
        const auto& channel = channels.at(note.track);
        return !channel.sample && !channel.drums && channel.pitches.size() > 1;
    };

    const auto bars = static_cast<int>(std::ceil(context.lengthBeats / bar - epsilon));
    for (int index = 0; index < bars; ++index)
    {
        const auto from = index * bar;
        const auto to = from + bar;
        std::array<double, 12> weights{};
        std::vector<generation::WeightedPitch> sounding;
        std::optional<int> lowest;
        for (const auto& note : heard)
        {
            if (!harmonic(note))
                continue;
            const auto overlap = std::min(note.start + note.length, to) - std::max(note.start, from);
            if (overlap <= epsilon)
                continue;
            weights[static_cast<std::size_t>(((note.pitch % 12) + 12) % 12)] += overlap;
            sounding.push_back({note.pitch, overlap});
            lowest = lowest ? std::min(*lowest, note.pitch) : note.pitch;
        }
        if (sounding.empty())
            continue;

        NotesContext::Bar read{};
        read.bar = index + 1;
        std::vector<int> classes;
        for (int pitchClass = 0; pitchClass < 12; ++pitchClass)
            if (weights[static_cast<std::size_t>(pitchClass)] > epsilon)
                classes.push_back(pitchClass);
        std::stable_sort(classes.begin(),
                         classes.end(),
                         [&weights](int a, int b) {
                             return weights[static_cast<std::size_t>(a)] >
                                    weights[static_cast<std::size_t>(b)] + epsilon;
                         });
        if (classes.size() > contextMostClasses)
            classes.resize(contextMostClasses);
        read.classes = std::move(classes);
        read.bass = ((*lowest % 12) + 12) % 12;
        if (context.key)
            if (const auto chord = generation::detectChord(sounding, *context.key); chord)
                read.root = chord->root;
        context.bars.push_back(std::move(read));
    }

    std::set<double> kicks;
    for (const auto& note : heard)
    {
        const auto& channel = channels.at(note.track);
        const auto kit = channel.drums && channel.pitches.size() > 1;
        if ((!kit && channel.role.role == MixRole::kick) ||
            (kit && std::find(kickKeys.begin(), kickKeys.end(), note.pitch) != kickKeys.end()))
            kicks.insert(thousandth(note.start));
    }
    for (const auto hit : kicks)
    {
        if (context.kick.size() >= contextMostKicks)
            break;
        context.kick.push_back(hit);
    }

    for (const auto& track : state.tracks())
    {
        const auto found = channels.find(track.id);
        if (found == channels.end())
            continue;
        const auto& channel = found->second;
        context.lines.push_back({track.name,
                                 mix::roleLabel(channel.role.role),
                                 channel.notes,
                                 *channel.pitches.begin(),
                                 *channel.pitches.rbegin()});
    }
    return context;
}

Result<NotesContext>
notesContext(const ProjectState& state, const Value& payload, const std::vector<TrackId>& unkept)
{
    std::optional<ClipId> clip;
    if (const auto* found = payload.find("clipId"); found != nullptr && !found->isNull())
    {
        auto text = found->asString();
        auto parsed = text ? ClipId::parse(text.value()) : Result<ClipId>{text.error()};
        if (!parsed || state.findClip(parsed.value()) == nullptr)
            return fail(
                ErrorCode::notFound,
                tr("clipId : aucune ligne de ce nom dans le projet ; une ligne créée dans cette demande "
                   "n'existe pas encore, nomme son pattern ou rien"));
        clip = parsed.value();
    }
    std::optional<PatternId> pattern;
    if (const auto* found = payload.find("patternId"); found != nullptr && !found->isNull())
    {
        auto text = found->asString();
        auto parsed = text ? PatternId::parse(text.value()) : Result<PatternId>{text.error()};
        if (!parsed || state.findPattern(parsed.value()) == nullptr)
            return fail(ErrorCode::notFound,
                        tr("patternId : aucun pattern de ce nom dans le projet ; un pattern créé dans cette "
                           "demande n'existe pas encore, ne nomme rien"));
        pattern = parsed.value();
    }
    return notesContext(state, clip, pattern, unkept);
}

Value NotesContext::toValue() const
{
    const auto className = [](int pitchClass) { return Value{generation::tonicName(pitchClass)}; };

    Value::Array barValues;
    for (const auto& bar : bars)
    {
        Value::Array names;
        for (const auto pitchClass : bar.classes)
            names.push_back(className(pitchClass));
        Value::Object members{{"bar", Value{static_cast<std::int64_t>(bar.bar)}},
                              {"notes", Value::array(std::move(names))}};
        if (bar.bass)
            members.emplace_back("bass", className(*bar.bass));
        if (bar.root && key)
            members.emplace_back("chord", Value{chordName(generation::Chord{*bar.root}, *key, bar.classes)});
        barValues.push_back(Value::object(std::move(members)));
    }

    Value::Array kickValues;
    for (const auto hit : kick)
        kickValues.emplace_back(Value{hit});

    Value::Array lineValues;
    for (const auto& line : lines)
        lineValues.push_back(Value::object({{"name", Value{line.name}},
                                            {"role", Value{line.role}},
                                            {"notes", Value{static_cast<std::int64_t>(line.notes)}},
                                            {"lowest", Value{static_cast<std::int64_t>(line.lowest)}},
                                            {"highest", Value{static_cast<std::int64_t>(line.highest)}}}));

    Value::Object members{{"bpm", Value{bpm}},
                          {"beatsPerBar", Value{beatsPerBar}},
                          {"lengthBeats", Value{lengthBeats}},
                          {"inSong", Value{laid}},
                          {"bars", Value::array(std::move(barValues))},
                          {"kick", Value::array(std::move(kickValues))},
                          {"lines", Value::array(std::move(lineValues))}};
    if (key)
        members.emplace_back(
            "key",
            Value::object({{"tonic", Value{generation::tonicName(key->tonic)}},
                           {"mode", Value{key->mode == generation::Mode::major ? "major" : "minor"}}}));
    if (!own.empty())
    {
        members.emplace_back("line", notesValue(own));
    }
    return Value::object(std::move(members));
}

} // namespace daw::domain::copilot
