// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "daw/domain/BlobRef.h"
#include "daw/domain/Ids.h"
#include "daw/domain/Value.h"
#include "daw/domain/direction/Direction.h"
#include "daw/domain/generation/Constraints.h"
#include "daw/domain/project/Automation.h"
#include "daw/domain/project/InternalEffects.h"
#include "daw/domain/project/ProjectState.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <random>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// Payloads drawn at random for every command of the registry, for the fuzz
// tests of the bus and of the store. Header only, and only the domain: the
// persistence tests include it too, and they link nothing else.
//
// Everything is drawn from the generator passed in, with `rng() % n` and never
// a standard distribution: their sequence is not the same from one standard
// library to the next, and a failing seed has to fail everywhere. For the same
// reason no expression draws twice: the order of two draws in one call is the
// compiler's to choose.

namespace daw::testing::fuzz
{

using Rng = std::mt19937_64;

// A fresh identifier drawn from the seed: reproducible, never nil.
[[nodiscard]] inline domain::Ulid nextUlid(Rng& rng)
{
    std::array<std::uint8_t, 16> bytes{};
    for (std::size_t half = 0; half < 2; ++half)
    {
        const std::uint64_t word = rng();
        for (std::size_t index = 0; index < 8; ++index)
            bytes[half * 8 + index] = static_cast<std::uint8_t>((word >> (8U * index)) & 0xFFU);
    }

    // The high bit set: never nil, and never one of the two identifiers every
    // project is born with (the tempo point at the origin, the master).
    bytes[0] = static_cast<std::uint8_t>(bytes[0] | 0x80U);
    return domain::Ulid{bytes};
}

namespace detail
{

using domain::Value;
using State = domain::ProjectState;
using Payload = std::optional<Value>;

// --- draws

[[nodiscard]] inline std::size_t below(Rng& rng, std::size_t count)
{
    return static_cast<std::size_t>(rng() % static_cast<std::uint64_t>(count));
}

[[nodiscard]] inline bool oneIn(Rng& rng, std::uint64_t chances)
{
    return rng() % chances == 0U;
}

[[nodiscard]] inline bool coin(Rng& rng)
{
    return oneIn(rng, 2U);
}

[[nodiscard]] inline int intIn(Rng& rng, int low, int high)
{
    return low + static_cast<int>(rng() % static_cast<std::uint64_t>(high - low + 1));
}

[[nodiscard]] inline double realIn(Rng& rng, double low, double high)
{
    const auto share = static_cast<double>(rng() % 1001U) / 1000.0;

    // Clamped: low + (high - low) can land one rounding above high.
    return std::clamp(low + (high - low) * share, low, high);
}

// A multiple of a quarter, from first/4 to last/4.
[[nodiscard]] inline double quarters(Rng& rng, std::uint64_t first, std::uint64_t last)
{
    return static_cast<double>(first + rng() % (last - first + 1U)) / 4.0;
}

// A place on the timeline, 0 to 64 beats: on the grid most of the time.
[[nodiscard]] inline double drawBeats(Rng& rng)
{
    if (oneIn(rng, 8U))
        return static_cast<double>(rng() % 64001U) / 1000.0;
    return quarters(rng, 0U, 256U);
}

[[nodiscard]] inline double drawLength(Rng& rng)
{
    return quarters(rng, 1U, 64U);
}

[[nodiscard]] inline double drawVolume(Rng& rng)
{
    return -24.0 + 0.5 * static_cast<double>(rng() % 61U);
}

[[nodiscard]] inline double drawPan(Rng& rng)
{
    return -1.0 + 0.125 * static_cast<double>(rng() % 17U);
}

[[nodiscard]] inline double drawCurve(Rng& rng)
{
    return -1.0 + 0.25 * static_cast<double>(rng() % 9U);
}

[[nodiscard]] inline double drawTempo(Rng& rng)
{
    return 20.0 + static_cast<double>(rng() % 281U);
}

[[nodiscard]] inline std::string drawName(Rng& rng)
{
    static constexpr std::array<std::string_view, 8> names{
        "Kick", "Snare", "Hats", "Bass", "Lead", "Pad", "Hook", ""};
    return std::string{names[below(rng, names.size())]};
}

// A beat none of those points sits on: tempo points and automation points
// alike are one per beat. Never 0, where the tempo point of the origin is.
[[nodiscard]] inline double freeBeat(const std::vector<double>& taken, Rng& rng)
{
    auto candidate = quarters(rng, 1U, 256U);
    for (int attempt = 0; attempt < 8 && std::find(taken.begin(), taken.end(), candidate) != taken.end();
         ++attempt)
        candidate = quarters(rng, 1U, 256U);
    return candidate;
}

// --- values

template <typename Id>
[[nodiscard]] inline Value idText(const Id& id)
{
    return Value{id.toString()};
}

[[nodiscard]] inline Value freshId(Rng& rng)
{
    return Value{nextUlid(rng).toString()};
}

[[nodiscard]] inline Value one(const char* key, Value value)
{
    return Value::object({{key, std::move(value)}});
}

// 64 lowercase hexadecimal characters: the shape of a BLAKE3 digest.
[[nodiscard]] inline std::string hexDigest(Rng& rng)
{
    static constexpr std::string_view digits = "0123456789abcdef";
    std::string digest;
    digest.reserve(domain::BlobRef::digestLength);
    while (digest.size() < domain::BlobRef::digestLength)
    {
        auto word = rng();
        for (int nibble = 0; nibble < 16; ++nibble)
        {
            digest.push_back(digits[static_cast<std::size_t>(word & 0xFU)]);
            word >>= 4U;
        }
    }
    return digest;
}

[[nodiscard]] inline Value blobValue(Rng& rng)
{
    const auto digest = hexDigest(rng);
    const auto byteCount = static_cast<std::int64_t>(1U + rng() % 100000U);
    return Value::object({{"digest", Value{digest}}, {"byteCount", Value{byteCount}}});
}

[[nodiscard]] inline Value emptyBlobValue()
{
    return Value::object({{"digest", Value{""}}, {"byteCount", Value{0}}});
}

// A SampleRef the domain accepts. No file behind it: the domain names bytes,
// it never reads them.
[[nodiscard]] inline Value sampleValue(Rng& rng)
{
    static constexpr std::array<std::string_view, 3> formats{"wav", "flac", "ogg"};
    const auto blob = blobValue(rng);
    const auto format = formats[below(rng, formats.size())];
    const auto seconds = quarters(rng, 1U, 16U);
    return Value::object({{"blob", blob},
                          {"name", Value{"Essai." + std::string{format}}},
                          {"format", Value{format}},
                          {"seconds", Value{seconds}}});
}

// --- what the state holds

template <typename T>
[[nodiscard]] inline const T* pick(const std::vector<T>& items, Rng& rng)
{
    return items.empty() ? nullptr : &items[below(rng, items.size())];
}

template <typename T>
[[nodiscard]] inline const T* pickPointer(const std::vector<const T*>& items, Rng& rng)
{
    return items.empty() ? nullptr : items[below(rng, items.size())];
}

// Channels and buses, and the master when the verb takes it.
[[nodiscard]] inline std::vector<const domain::Track*> allStrips(const State& state, bool withMaster)
{
    std::vector<const domain::Track*> strips;
    for (const auto& track : state.tracks())
        strips.push_back(&track);
    for (const auto& bus : state.buses())
        strips.push_back(&bus);
    if (withMaster)
        strips.push_back(&state.master());
    return strips;
}

[[nodiscard]] inline const domain::Track& anyStrip(const State& state, Rng& rng)
{
    const auto strips = allStrips(state, true); // never empty: the master is always there
    return *strips[below(rng, strips.size())];
}

[[nodiscard]] inline std::vector<const domain::Clip*> allClips(const State& state, bool withNotesOnly)
{
    std::vector<const domain::Clip*> clips;
    for (const auto& pattern : state.patterns())
    {
        for (const auto& clip : pattern.clips)
        {
            if (!withNotesOnly || !clip.notes.empty())
                clips.push_back(&clip);
        }
    }
    return clips;
}

struct NoteAt
{
    const domain::Clip* clip;
    const domain::Note* note;
};

[[nodiscard]] inline std::optional<NoteAt> pickNote(const State& state, Rng& rng)
{
    const auto* clip = pickPointer(allClips(state, true), rng);
    if (clip == nullptr)
        return std::nullopt;
    return NoteAt{clip, &clip->notes[below(rng, clip->notes.size())]};
}

// A run of neighbours: never the same note twice, which note.transpose does
// not undo cleanly and which is another test's subject.
[[nodiscard]] inline std::vector<const domain::Note*> someNotes(const domain::Clip& clip, Rng& rng)
{
    const auto first = below(rng, clip.notes.size());
    const auto count = 1U + below(rng, std::min<std::size_t>(3U, clip.notes.size() - first));
    std::vector<const domain::Note*> notes;
    for (std::size_t index = first; index < first + count; ++index)
        notes.push_back(&clip.notes[index]);
    return notes;
}

[[nodiscard]] inline Value idsOf(const std::vector<const domain::Note*>& notes)
{
    Value::Array ids;
    for (const auto* note : notes)
        ids.push_back(idText(note->id));
    return Value::array(std::move(ids));
}

[[nodiscard]] inline std::vector<const domain::PluginInstance*> allPlugins(const State& state)
{
    std::vector<const domain::PluginInstance*> plugins;
    for (const auto* strip : allStrips(state, true))
    {
        for (const auto& plugin : strip->plugins)
            plugins.push_back(&plugin);
    }
    return plugins;
}

// The parameters worth touching: the effect's own for an internal one, three
// plausible names for a hosted plugin, which accepts any.
[[nodiscard]] inline std::vector<std::string> parameterNames(const domain::PluginInstance& plugin)
{
    std::vector<std::string> names;
    // An instrument of Proof has none (schema 17).
    if (domain::isInternalInstrument(plugin))
        return names;
    if (plugin.ref.format == domain::PluginRef::internalFormat)
    {
        if (const auto* effect = domain::findInternalEffect(plugin.ref.identifier); effect != nullptr)
        {
            for (const auto& parameter : effect->parameters)
                names.emplace_back(parameter.id);
        }
    }
    if (names.empty())
        names = {"cutoff", "gain", "mix"};
    return names;
}

// In the unit of the parameter for an internal effect, 0..1 for a hosted one.
[[nodiscard]] inline double
parameterValue(const domain::PluginInstance& plugin, std::string_view paramId, Rng& rng)
{
    if (plugin.ref.format == domain::PluginRef::internalFormat)
    {
        const auto* effect = domain::findInternalEffect(plugin.ref.identifier);
        const auto* parameter = effect != nullptr ? effect->find(paramId) : nullptr;
        if (parameter != nullptr)
            return realIn(rng, parameter->minimum, parameter->maximum);
    }
    return static_cast<double>(rng() % 9U) / 8.0;
}

// A PluginInstance the domain accepts: the equaliser, the compressor, or an
// opaque VST3 named "Essai".
[[nodiscard]] inline Value pluginValue(Rng& rng)
{
    const auto id = freshId(rng);
    const auto bypassed = oneIn(rng, 4U);
    const auto kind = rng() % 4U; // 3: the piano of Proof (schema 17), refused wherever it cannot go

    // Only its ref is read: it lets the domain say which parameters exist.
    domain::PluginInstance probe;
    probe.ref.name = "Essai";
    if (kind == 0U)
    {
        probe.ref.format = std::string{domain::PluginRef::vst3Format};
        probe.ref.identifier = hexDigest(rng).substr(0, 32);
    }
    else
    {
        probe.ref.format = std::string{domain::PluginRef::internalFormat};
        probe.ref.identifier = std::string{kind == 1U   ? domain::internal::equaliser
                                           : kind == 2U ? domain::internal::compressor
                                                        : domain::internal::piano};
    }

    std::vector<std::pair<std::string, double>> chosen;
    const auto names = parameterNames(probe);
    for (const auto& parameter : names)
    {
        if (!oneIn(rng, 3U))
            continue;
        const auto value = parameterValue(probe, parameter, rng);
        chosen.emplace_back(parameter, value);
    }

    // Sorted by identifier, each once: the instance is refused otherwise.
    std::sort(chosen.begin(), chosen.end());
    Value::Array params;
    for (const auto& [paramId, value] : chosen)
        params.push_back(Value::object({{"paramId", Value{paramId}}, {"value", Value{value}}}));

    Value::Object members{{"id", id}, {"ref", probe.ref.toValue()}, {"bypassed", Value{bypassed}}};
    members.emplace_back("params", Value::array(std::move(params)));

    // An internal effect holds no captured state: its parameters are all of it.
    if (kind == 0U)
    {
        if (coin(rng))
            members.emplace_back("state", blobValue(rng));
        else
            members.emplace_back("state", emptyBlobValue());
    }
    return Value::object(std::move(members));
}

// The targets no automation line drives yet: one line per target at most.
[[nodiscard]] inline std::vector<domain::AutomationTarget> freeTargets(const State& state)
{
    std::vector<domain::AutomationTarget> unclaimed;
    const auto offer = [&state, &unclaimed](domain::AutomationTarget target)
    {
        if (state.findAutomationLineFor(target) == nullptr)
            unclaimed.push_back(std::move(target));
    };

    for (const auto* strip : allStrips(state, true))
    {
        offer(domain::AutomationTarget::volumeOf(strip->id));
        offer(domain::AutomationTarget::panOf(strip->id));
        for (const auto& plugin : strip->plugins)
        {
            for (auto& parameter : parameterNames(plugin))
                offer(domain::AutomationTarget::parameterOf(plugin.id, std::move(parameter)));
        }
    }
    return unclaimed;
}

[[nodiscard]] inline std::vector<const domain::AutomationLine*> linesWithPoints(const State& state)
{
    std::vector<const domain::AutomationLine*> lines;
    for (const auto& line : state.automation())
    {
        if (!line.points.empty())
            lines.push_back(&line);
    }
    return lines;
}

[[nodiscard]] inline std::vector<double> beatsOf(const domain::AutomationLine& line)
{
    std::vector<double> beats;
    for (const auto& point : line.points)
        beats.push_back(point.beats);
    return beats;
}

[[nodiscard]] inline std::vector<double> tempoBeats(const State& state)
{
    std::vector<double> beats;
    for (const auto& point : state.tempoPoints())
        beats.push_back(point.startBeats);
    return beats;
}

// Every tempo point but the one at the origin, which neither moves nor goes.
[[nodiscard]] inline std::vector<const domain::TempoPoint*> movableTempoPoints(const State& state)
{
    std::vector<const domain::TempoPoint*> points;
    for (const auto& point : state.tempoPoints())
    {
        if (point.id != State::originTempoPointId())
            points.push_back(&point);
    }
    return points;
}

// An offset on the grid, strictly inside the pattern: a block may not start
// at or past the end of what it plays.
[[nodiscard]] inline double offsetInside(const domain::Pattern& pattern, Rng& rng)
{
    const auto steps = static_cast<std::uint64_t>(std::ceil(pattern.lengthBeats * 4.0));
    return static_cast<double>(rng() % std::max<std::uint64_t>(steps, 1U)) / 4.0;
}

// Files the block on an existing line now and then; absent, the command
// chooses the line itself.
inline void maybeLane(Value::Object& members, const State& state, Rng& rng)
{
    const auto* lane = pick(state.lanes(), rng);
    if (lane != nullptr && oneIn(rng, 3U))
        members.emplace_back("laneId", idText(lane->id));
}

[[nodiscard]] inline domain::generation::Key drawKey(Rng& rng)
{
    const auto tonic = intIn(rng, 0, 11);
    const auto mode = coin(rng) ? domain::generation::Mode::major : domain::generation::Mode::minor;
    return domain::generation::Key{tonic, mode};
}

// --- tracks

[[nodiscard]] inline Payload trackAdd(const State&, Rng& rng)
{
    Value::Object members{{"trackId", freshId(rng)}};
    members.emplace_back("name", Value{drawName(rng)});
    members.emplace_back("volumeDb", Value{drawVolume(rng)});
    if (oneIn(rng, 3U))
        members.emplace_back("insertId", freshId(rng));
    return Value::object(std::move(members));
}

[[nodiscard]] inline Payload trackRemove(const State& state, Rng& rng)
{
    const auto* strip = pickPointer(allStrips(state, false), rng);
    if (strip == nullptr)
        return std::nullopt;
    return one("trackId", idText(strip->id));
}

[[nodiscard]] inline Payload trackRename(const State& state, Rng& rng)
{
    const auto& strip = anyStrip(state, rng);
    const auto name = drawName(rng);
    return Value::object({{"trackId", idText(strip.id)}, {"name", Value{name}}});
}

[[nodiscard]] inline Payload trackReorder(const State& state, Rng& rng)
{
    const auto* track = pick(state.tracks(), rng);
    if (track == nullptr)
        return std::nullopt;
    const auto index = intIn(rng, 0, 8);
    return Value::object({{"trackId", idText(track->id)}, {"index", Value{index}}});
}

[[nodiscard]] inline Payload trackSetVolume(const State& state, Rng& rng)
{
    const auto& strip = anyStrip(state, rng);
    const auto volume = drawVolume(rng);
    return Value::object({{"trackId", idText(strip.id)}, {"volumeDb", Value{volume}}});
}

[[nodiscard]] inline Payload trackSetPan(const State& state, Rng& rng)
{
    const auto& strip = anyStrip(state, rng);
    const auto position = drawPan(rng);
    return Value::object({{"trackId", idText(strip.id)}, {"pan", Value{position}}});
}

[[nodiscard]] inline Payload trackSetMuted(const State& state, Rng& rng)
{
    const auto& strip = anyStrip(state, rng);
    const auto muted = coin(rng);
    return Value::object({{"trackId", idText(strip.id)}, {"muted", Value{muted}}});
}

[[nodiscard]] inline Payload trackSetChannelPitch(const State& state, Rng& rng)
{
    const auto* track = pick(state.tracks(), rng);
    if (track == nullptr)
        return std::nullopt;
    const auto pitch = intIn(rng, domain::Note::lowestPitch, domain::Note::highestPitch);
    return Value::object({{"trackId", idText(track->id)}, {"pitch", Value{pitch}}});
}

[[nodiscard]] inline Payload trackSetRole(const State& state, Rng& rng)
{
    static constexpr std::array<std::string_view, 9> roles{
        "kick", "snare", "hats", "percussion", "bass", "chords", "melody", "vocal", "fx"};
    const auto& strip = anyStrip(state, rng);
    const auto cleared = oneIn(rng, 5U);
    auto role = cleared ? Value{} : Value{roles[below(rng, roles.size())]};
    return Value::object({{"trackId", idText(strip.id)}, {"role", role}});
}

[[nodiscard]] inline Payload trackSetSample(const State& state, Rng& rng)
{
    const auto* track = pick(state.tracks(), rng);
    if (track == nullptr)
        return std::nullopt;
    const auto cleared = oneIn(rng, 4U);
    const auto sample = cleared ? Value{} : sampleValue(rng);
    return Value::object({{"trackId", idText(track->id)}, {"sample", sample}});
}

// --- clips and notes

[[nodiscard]] inline Payload clipCreateMidi(const State& state, Rng& rng)
{
    const auto* track = pick(state.tracks(), rng);
    if (track == nullptr)
        return std::nullopt;
    const auto clipId = freshId(rng);
    const auto start = drawBeats(rng);
    const auto length = drawLength(rng);
    return Value::object({{"trackId", idText(track->id)},
                          {"clipId", clipId},
                          {"startBeats", Value{start}},
                          {"lengthBeats", Value{length}}});
}

[[nodiscard]] inline Payload noteAdd(const State& state, Rng& rng)
{
    const auto* clip = pickPointer(allClips(state, false), rng);
    if (clip == nullptr)
        return std::nullopt;
    const auto id = freshId(rng);
    const auto pitch = intIn(rng, 36, 84);
    const auto velocity = intIn(rng, domain::Note::lowestVelocity, domain::Note::highestVelocity);
    const auto start = quarters(rng, 0U, 64U);
    const auto length = quarters(rng, 1U, 16U);
    return Value::object({{"clipId", idText(clip->id)},
                          {"id", id},
                          {"pitch", Value{pitch}},
                          {"velocity", Value{velocity}},
                          {"startBeats", Value{start}},
                          {"lengthBeats", Value{length}}});
}

[[nodiscard]] inline Payload noteRemove(const State& state, Rng& rng)
{
    const auto at = pickNote(state, rng);
    if (!at.has_value())
        return std::nullopt;
    return Value::object({{"clipId", idText(at->clip->id)}, {"noteId", idText(at->note->id)}});
}

[[nodiscard]] inline Payload noteMove(const State& state, Rng& rng)
{
    const auto at = pickNote(state, rng);
    if (!at.has_value())
        return std::nullopt;
    const auto pitch = intIn(rng, domain::Note::lowestPitch, domain::Note::highestPitch);
    const auto start = quarters(rng, 0U, 64U);
    return Value::object({{"clipId", idText(at->clip->id)},
                          {"noteId", idText(at->note->id)},
                          {"pitch", Value{pitch}},
                          {"startBeats", Value{start}}});
}

[[nodiscard]] inline Payload noteResize(const State& state, Rng& rng)
{
    const auto at = pickNote(state, rng);
    if (!at.has_value())
        return std::nullopt;
    const auto length = quarters(rng, 1U, 16U);
    return Value::object(
        {{"clipId", idText(at->clip->id)}, {"noteId", idText(at->note->id)}, {"lengthBeats", Value{length}}});
}

[[nodiscard]] inline Payload noteSetVelocity(const State& state, Rng& rng)
{
    const auto at = pickNote(state, rng);
    if (!at.has_value())
        return std::nullopt;
    const auto velocity = intIn(rng, domain::Note::lowestVelocity, domain::Note::highestVelocity);
    return Value::object(
        {{"clipId", idText(at->clip->id)}, {"noteId", idText(at->note->id)}, {"velocity", Value{velocity}}});
}

[[nodiscard]] inline Payload noteSetLyrics(const State& state, Rng& rng)
{
    // A syllable, a held one, none; the same note twice now and then.
    static constexpr std::array<std::string_view, 4> syllables{"la", "-", "", "nuit"};
    const auto at = pickNote(state, rng);
    if (!at.has_value())
        return std::nullopt;
    Value::Array lyrics;
    for (auto count = intIn(rng, 1, 3); count > 0; --count)
    {
        const auto& note = at->clip->notes[static_cast<std::size_t>(
            intIn(rng, 0, static_cast<int>(at->clip->notes.size()) - 1))];
        const auto syllable = syllables[static_cast<std::size_t>(intIn(rng, 0, 3))];
        lyrics.push_back(
            Value::object({{"noteId", idText(note.id)}, {"lyric", Value{std::string{syllable}}}}));
    }
    return Value::object({{"clipId", idText(at->clip->id)}, {"lyrics", Value::array(std::move(lyrics))}});
}

[[nodiscard]] inline Payload noteSetGlide(const State& state, Rng& rng)
{
    // One to three notes of a clip, the same one twice now and then; gliding or not.
    const auto at = pickNote(state, rng);
    if (!at.has_value())
        return std::nullopt;
    Value::Array ids;
    for (auto count = intIn(rng, 1, 3); count > 0; --count)
        ids.push_back(idText(
            at->clip
                ->notes[static_cast<std::size_t>(intIn(rng, 0, static_cast<int>(at->clip->notes.size()) - 1))]
                .id));
    return Value::object({{"clipId", idText(at->clip->id)},
                          {"noteIds", Value::array(std::move(ids))},
                          {"glide", Value{intIn(rng, 0, 1) == 1}}});
}

[[nodiscard]] inline Payload noteQuantize(const State& state, Rng& rng)
{
    // Never a tiny grid: start / grid would leave the finite numbers.
    static constexpr std::array<double, 3> grids{0.25, 0.5, 1.0};
    const auto* clip = pickPointer(allClips(state, true), rng);
    if (clip == nullptr)
        return std::nullopt;
    const auto noteIds = idsOf(someNotes(*clip, rng));
    const auto grid = grids[below(rng, grids.size())];
    return Value::object({{"clipId", idText(clip->id)}, {"noteIds", noteIds}, {"gridBeats", Value{grid}}});
}

[[nodiscard]] inline Payload noteTranspose(const State& state, Rng& rng)
{
    const auto* clip = pickPointer(allClips(state, true), rng);
    if (clip == nullptr)
        return std::nullopt;
    const auto notes = someNotes(*clip, rng);

    // An octave at most, and never past the keyboard for the notes named.
    auto lowest = domain::Note::highestPitch;
    auto highest = domain::Note::lowestPitch;
    for (const auto* note : notes)
    {
        lowest = std::min(lowest, note->pitch);
        highest = std::max(highest, note->pitch);
    }
    const auto semitones =
        intIn(rng, std::max(-12, -lowest), std::min(12, domain::Note::highestPitch - highest));
    return Value::object(
        {{"clipId", idText(clip->id)}, {"noteIds", idsOf(notes)}, {"semitones", Value{semitones}}});
}

// --- transport

[[nodiscard]] inline Payload nothing(const State&, Rng&)
{
    return Value::object(Value::Object{});
}

[[nodiscard]] inline Payload transportSetPosition(const State&, Rng& rng)
{
    return one("positionBeats", Value{drawBeats(rng)});
}

[[nodiscard]] inline Payload transportSetLoop(const State&, Rng& rng)
{
    const auto looping = coin(rng);
    const auto start = quarters(rng, 0U, 128U);
    const auto length = drawLength(rng);
    return Value::object(
        {{"looping", Value{looping}}, {"startBeats", Value{start}}, {"endBeats", Value{start + length}}});
}

[[nodiscard]] inline Payload transportSetMode(const State& state, Rng& rng)
{
    const auto* pattern = pick(state.patterns(), rng);
    if (coin(rng))
        return Value::object({{"mode", Value{"song"}}, {"patternId", Value{""}}});
    return Value::object(
        {{"mode", Value{"pattern"}}, {"patternId", pattern != nullptr ? idText(pattern->id) : Value{""}}});
}

// --- automation

[[nodiscard]] inline Payload automationCreateLine(const State& state, Rng& rng)
{
    const auto targets = freeTargets(state);
    if (targets.empty())
        return std::nullopt;
    const auto& target = targets[below(rng, targets.size())];
    const auto lineId = freshId(rng);
    return Value::object({{"lineId", lineId}, {"target", target.toValue()}});
}

[[nodiscard]] inline Payload automationRemoveLine(const State& state, Rng& rng)
{
    const auto* line = pick(state.automation(), rng);
    if (line == nullptr)
        return std::nullopt;
    return one("lineId", idText(line->id));
}

[[nodiscard]] inline Payload automationAddPoint(const State& state, Rng& rng)
{
    const auto* line = pick(state.automation(), rng);
    if (line == nullptr)
        return std::nullopt;
    const auto pointId = freshId(rng);
    const auto beats = freeBeat(beatsOf(*line), rng);
    const auto value = realIn(rng, line->target.lowest(), line->target.highest());
    const auto curve = drawCurve(rng);
    return Value::object({{"lineId", idText(line->id)},
                          {"pointId", pointId},
                          {"beats", Value{beats}},
                          {"value", Value{value}},
                          {"curve", Value{curve}}});
}

[[nodiscard]] inline Payload automationMovePoint(const State& state, Rng& rng)
{
    const auto* line = pickPointer(linesWithPoints(state), rng);
    if (line == nullptr)
        return std::nullopt;
    const auto& point = line->points[below(rng, line->points.size())];
    const auto beats = freeBeat(beatsOf(*line), rng);
    const auto value = realIn(rng, line->target.lowest(), line->target.highest());
    return Value::object({{"lineId", idText(line->id)},
                          {"pointId", idText(point.id)},
                          {"beats", Value{beats}},
                          {"value", Value{value}}});
}

[[nodiscard]] inline Payload automationRemovePoint(const State& state, Rng& rng)
{
    const auto* line = pickPointer(linesWithPoints(state), rng);
    if (line == nullptr)
        return std::nullopt;
    const auto& point = line->points[below(rng, line->points.size())];
    return Value::object({{"lineId", idText(line->id)}, {"pointId", idText(point.id)}});
}

[[nodiscard]] inline Payload automationSetCurve(const State& state, Rng& rng)
{
    const auto* line = pickPointer(linesWithPoints(state), rng);
    if (line == nullptr)
        return std::nullopt;
    const auto& point = line->points[below(rng, line->points.size())];
    const auto curve = drawCurve(rng);
    return Value::object(
        {{"lineId", idText(line->id)}, {"pointId", idText(point.id)}, {"curve", Value{curve}}});
}

[[nodiscard]] inline Payload automationWrite(const State& state, Rng& rng)
{
    // Over a line that exists, or on a target that has none yet.
    const auto targets = freeTargets(state);
    const auto* line = pick(state.automation(), rng);
    if (line == nullptr && targets.empty())
        return std::nullopt;
    const bool onExisting = line != nullptr && (targets.empty() || coin(rng));
    const auto target = onExisting ? line->target : targets[below(rng, targets.size())];

    const auto lineId = freshId(rng);
    const auto from = quarters(rng, 0U, 128U);
    const auto span = quarters(rng, 0U, 64U);
    const auto to = from + span;

    // Spread over the range, so no two share a beat; one at most in an empty range.
    auto count = static_cast<int>(rng() % 4U);
    if (span == 0.0)
        count = std::min(count, 1);

    Value::Array points;
    for (int index = 0; index < count; ++index)
    {
        const auto beats =
            count == 1 ? from : from + span * static_cast<double>(index) / static_cast<double>(count - 1);
        const auto id = freshId(rng);
        const auto value = realIn(rng, target.lowest(), target.highest());
        const auto curve = drawCurve(rng);
        points.push_back(Value::object(
            {{"id", id}, {"beats", Value{beats}}, {"value", Value{value}}, {"curve", Value{curve}}}));
    }

    return Value::object({{"lineId", lineId},
                          {"target", target.toValue()},
                          {"fromBeats", Value{from}},
                          {"toBeats", Value{to}},
                          {"points", Value::array(std::move(points))}});
}

// --- plugins

[[nodiscard]] inline Payload pluginInsert(const State& state, Rng& rng)
{
    const auto& strip = anyStrip(state, rng);
    const auto index = intIn(rng, 0, 3);
    const auto plugin = pluginValue(rng);
    return Value::object({{"trackId", idText(strip.id)}, {"index", Value{index}}, {"plugin", plugin}});
}

[[nodiscard]] inline Payload pluginRemove(const State& state, Rng& rng)
{
    const auto* plugin = pickPointer(allPlugins(state), rng);
    if (plugin == nullptr)
        return std::nullopt;
    return one("pluginId", idText(plugin->id));
}

[[nodiscard]] inline Payload pluginMove(const State& state, Rng& rng)
{
    const auto* plugin = pickPointer(allPlugins(state), rng);
    if (plugin == nullptr)
        return std::nullopt;
    Value::Object members{{"pluginId", idText(plugin->id)}};
    members.emplace_back("index", Value{intIn(rng, 0, 3)});
    if (coin(rng))
        members.emplace_back("trackId", idText(anyStrip(state, rng).id));
    return Value::object(std::move(members));
}

[[nodiscard]] inline Payload pluginSetBypassed(const State& state, Rng& rng)
{
    const auto* plugin = pickPointer(allPlugins(state), rng);
    if (plugin == nullptr)
        return std::nullopt;
    const auto bypassed = coin(rng);
    return Value::object({{"pluginId", idText(plugin->id)}, {"bypassed", Value{bypassed}}});
}

// Any plugin, any strip or none: most are refused (not the internal compressor, its own strip).
[[nodiscard]] inline Payload pluginSetSidechain(const State& state, Rng& rng)
{
    const auto* plugin = pickPointer(allPlugins(state), rng);
    if (plugin == nullptr)
        return std::nullopt;
    Value::Object members{{"pluginId", idText(plugin->id)}};
    if (!state.tracks().empty() && coin(rng))
        members.emplace_back("sourceId", idText(state.tracks()[below(rng, state.tracks().size())].id));
    return Value::object(std::move(members));
}

[[nodiscard]] inline Payload pluginSetParameter(const State& state, Rng& rng)
{
    const auto* plugin = pickPointer(allPlugins(state), rng);
    if (plugin == nullptr)
        return std::nullopt;
    const auto names = parameterNames(*plugin);
    if (names.empty())
        return std::nullopt;
    const auto& paramId = names[below(rng, names.size())];
    const auto value = parameterValue(*plugin, paramId, rng);
    return Value::object(
        {{"pluginId", idText(plugin->id)}, {"paramId", Value{paramId}}, {"value", Value{value}}});
}

[[nodiscard]] inline Payload pluginCaptureState(const State& state, Rng& rng)
{
    const auto* plugin = pickPointer(allPlugins(state), rng);
    if (plugin == nullptr)
        return std::nullopt;

    // An internal effect refuses a captured state; "none" is the only one it takes.
    const bool none = plugin->ref.format == domain::PluginRef::internalFormat || oneIn(rng, 4U);
    const auto blob = none ? emptyBlobValue() : blobValue(rng);
    return Value::object({{"pluginId", idText(plugin->id)}, {"state", blob}});
}

// --- tempo and meter

[[nodiscard]] inline Payload tempoInsert(const State& state, Rng& rng)
{
    const auto pointId = freshId(rng);
    const auto start = freeBeat(tempoBeats(state), rng);
    const auto bpm = drawTempo(rng);
    return Value::object(
        {{"pointId", pointId}, {"startBeats", Value{start}}, {"beatsPerMinute", Value{bpm}}});
}

[[nodiscard]] inline Payload tempoRemove(const State& state, Rng& rng)
{
    const auto* point = pickPointer(movableTempoPoints(state), rng);
    if (point == nullptr)
        return std::nullopt;
    return one("pointId", idText(point->id));
}

[[nodiscard]] inline Payload tempoSetBpm(const State& state, Rng& rng)
{
    const auto* point = pick(state.tempoPoints(), rng);
    if (point == nullptr)
        return std::nullopt;
    const auto bpm = drawTempo(rng);
    return Value::object({{"pointId", idText(point->id)}, {"beatsPerMinute", Value{bpm}}});
}

[[nodiscard]] inline Payload tempoMove(const State& state, Rng& rng)
{
    const auto* point = pickPointer(movableTempoPoints(state), rng);
    if (point == nullptr)
        return std::nullopt;
    const auto start = freeBeat(tempoBeats(state), rng);
    return Value::object({{"pointId", idText(point->id)}, {"startBeats", Value{start}}});
}

[[nodiscard]] inline Payload projectSetTimeSignature(const State&, Rng& rng)
{
    static constexpr std::array<int, 5> denominators{1, 2, 4, 8, 16};
    const auto numerator =
        intIn(rng, domain::TimeSignature::lowestNumerator, domain::TimeSignature::highestNumerator);
    const auto denominator = denominators[below(rng, denominators.size())];
    return Value::object({{"numerator", Value{numerator}}, {"denominator", Value{denominator}}});
}

// --- patterns and placements

[[nodiscard]] inline Payload patternCreate(const State&, Rng& rng)
{
    Value::Object members{{"patternId", freshId(rng)}};
    members.emplace_back("name", Value{drawName(rng)});
    members.emplace_back("lengthBeats", Value{drawLength(rng)});
    if (coin(rng))
        members.emplace_back("ownLane", Value{coin(rng)});
    return Value::object(std::move(members));
}

[[nodiscard]] inline Payload patternPlace(const State& state, Rng& rng)
{
    const auto* pattern = pick(state.patterns(), rng);
    if (pattern == nullptr)
        return std::nullopt;
    Value::Object members{{"placementId", freshId(rng)}};
    members.emplace_back("patternId", idText(pattern->id));
    members.emplace_back("startBeats", Value{drawBeats(rng)});
    maybeLane(members, state, rng);
    if (oneIn(rng, 3U))
        members.emplace_back("offsetBeats", Value{offsetInside(*pattern, rng)});
    if (oneIn(rng, 3U))
        members.emplace_back("lengthBeats", Value{drawLength(rng)});
    if (coin(rng))
        members.emplace_back("repeats", Value{coin(rng)});
    return Value::object(std::move(members));
}

[[nodiscard]] inline Payload patternAddTrack(const State& state, Rng& rng)
{
    // A pattern holds one row per track: only the pairs still open.
    std::vector<std::pair<const domain::Pattern*, const domain::Track*>> pairs;
    for (const auto& pattern : state.patterns())
    {
        for (const auto& track : state.tracks())
        {
            if (pattern.findClipForTrack(track.id) == nullptr)
                pairs.emplace_back(&pattern, &track);
        }
    }
    if (pairs.empty())
        return std::nullopt;
    const auto& pair = pairs[below(rng, pairs.size())];
    const auto clipId = freshId(rng);
    return Value::object(
        {{"patternId", idText(pair.first->id)}, {"clipId", clipId}, {"trackId", idText(pair.second->id)}});
}

[[nodiscard]] inline Payload patternSetLength(const State& state, Rng& rng)
{
    const auto* pattern = pick(state.patterns(), rng);
    if (pattern == nullptr)
        return std::nullopt;
    Value::Object members{{"patternId", idText(pattern->id)}};
    members.emplace_back("lengthBeats", Value{drawLength(rng)});
    if (coin(rng))
        members.emplace_back("fixed", Value{coin(rng)});
    return Value::object(std::move(members));
}

[[nodiscard]] inline Payload patternRename(const State& state, Rng& rng)
{
    const auto* pattern = pick(state.patterns(), rng);
    if (pattern == nullptr)
        return std::nullopt;
    const auto name = drawName(rng);
    return Value::object({{"patternId", idText(pattern->id)}, {"name", Value{name}}});
}

[[nodiscard]] inline Payload patternRemove(const State& state, Rng& rng)
{
    const auto* pattern = pick(state.patterns(), rng);
    if (pattern == nullptr)
        return std::nullopt;
    return one("patternId", idText(pattern->id));
}

[[nodiscard]] inline Payload placementMove(const State& state, Rng& rng)
{
    const auto* placement = pick(state.arrangement(), rng);
    if (placement == nullptr)
        return std::nullopt;
    Value::Object members{{"placementId", idText(placement->id)}};
    members.emplace_back("startBeats", Value{drawBeats(rng)});
    maybeLane(members, state, rng);
    return Value::object(std::move(members));
}

[[nodiscard]] inline Payload placementTrim(const State& state, Rng& rng)
{
    const auto* placement = pick(state.arrangement(), rng);
    if (placement == nullptr)
        return std::nullopt;
    Value::Object members{{"placementId", idText(placement->id)}};
    members.emplace_back("startBeats", Value{drawBeats(rng)});
    const auto* pattern = state.findPattern(placement->patternId);
    if (pattern != nullptr && coin(rng))
        members.emplace_back("offsetBeats", Value{offsetInside(*pattern, rng)});
    if (coin(rng))
        members.emplace_back("lengthBeats", Value{drawLength(rng)});
    return Value::object(std::move(members));
}

[[nodiscard]] inline Payload placementSetRepeat(const State& state, Rng& rng)
{
    const auto* placement = pick(state.arrangement(), rng);
    if (placement == nullptr)
        return std::nullopt;
    const auto repeats = coin(rng);
    return Value::object({{"placementId", idText(placement->id)}, {"repeats", Value{repeats}}});
}

[[nodiscard]] inline Payload placementRemove(const State& state, Rng& rng)
{
    const auto* placement = pick(state.arrangement(), rng);
    if (placement == nullptr)
        return std::nullopt;
    return one("placementId", idText(placement->id));
}

// --- audio and samples

[[nodiscard]] inline Payload audioPlace(const State& state, Rng& rng)
{
    const auto* track = pick(state.tracks(), rng);
    if (track == nullptr)
        return std::nullopt;
    Value::Object members{{"clipId", freshId(rng)}};
    members.emplace_back("trackId", idText(track->id));
    members.emplace_back("sample", sampleValue(rng));
    members.emplace_back("startBeats", Value{drawBeats(rng)});
    maybeLane(members, state, rng);
    return Value::object(std::move(members));
}

[[nodiscard]] inline Payload audioMove(const State& state, Rng& rng)
{
    const auto* clip = pick(state.audioClips(), rng);
    if (clip == nullptr)
        return std::nullopt;
    Value::Object members{{"clipId", idText(clip->id)}};
    members.emplace_back("startBeats", Value{drawBeats(rng)});
    maybeLane(members, state, rng);
    return Value::object(std::move(members));
}

[[nodiscard]] inline Payload audioRemove(const State& state, Rng& rng)
{
    const auto* clip = pick(state.audioClips(), rng);
    if (clip == nullptr)
        return std::nullopt;
    return one("clipId", idText(clip->id));
}

[[nodiscard]] inline Payload sampleEdit(const State& state, Rng& rng)
{
    // What holds a sample to edit: an audio clip, or a sampler channel.
    struct Target
    {
        const char* key;
        std::string id;
        double seconds;
    };
    std::vector<Target> targets;
    for (const auto& clip : state.audioClips())
        targets.push_back(Target{"clipId", clip.id.toString(), clip.sample.seconds});
    for (const auto& track : state.tracks())
    {
        if (track.sample.has_value())
            targets.push_back(Target{"trackId", track.id.toString(), track.sample->seconds});
    }
    if (targets.empty())
        return std::nullopt;

    const auto& target = targets[below(rng, targets.size())];
    Value::Object members{{target.key, Value{target.id}}};
    if (oneIn(rng, 4U))
    {
        members.emplace_back("edit", Value{});
        return Value::object(std::move(members));
    }

    // Every key optional. Whatever is kept is half the file at least, and the
    // two fades a quarter of it at most: they always fit.
    static constexpr std::array<std::string_view, 3> stretches{"none", "tempo", "ratio"};
    Value::Object edit;
    if (coin(rng))
        edit.emplace_back("startSeconds", Value{target.seconds / 4.0});
    if (coin(rng))
        edit.emplace_back("endSeconds", Value{target.seconds * 0.75});
    if (coin(rng))
        edit.emplace_back("fadeInSeconds", Value{target.seconds / 8.0});
    if (coin(rng))
        edit.emplace_back("fadeOutSeconds", Value{target.seconds / 8.0});
    if (coin(rng))
        edit.emplace_back("reverse", Value{coin(rng)});
    if (coin(rng))
        edit.emplace_back("normalize", Value{coin(rng)});
    if (coin(rng))
        edit.emplace_back("pitchCents", Value{100.0 * static_cast<double>(intIn(rng, -24, 24))});
    if (coin(rng))
        edit.emplace_back("stretch", Value{stretches[below(rng, stretches.size())]});
    if (coin(rng))
        edit.emplace_back("ratio", Value{quarters(rng, 1U, 16U)});
    if (coin(rng))
        edit.emplace_back("sampleBpm", Value{20.0 + static_cast<double>(rng() % 980U)});
    if (coin(rng))
        edit.emplace_back("resample", Value{coin(rng)});
    members.emplace_back("edit", Value::object(std::move(edit)));
    return Value::object(std::move(members));
}

// --- the mixer

[[nodiscard]] inline Payload busAdd(const State&, Rng& rng)
{
    const auto busId = freshId(rng);
    const auto name = drawName(rng);
    return Value::object({{"busId", busId}, {"name", Value{name}}});
}

[[nodiscard]] inline Payload trackSetOutput(const State& state, Rng& rng)
{
    const auto* strip = pickPointer(allStrips(state, false), rng);
    if (strip == nullptr)
        return std::nullopt;

    // Only the buses that do not already lead back to the strip: a loop is refused.
    std::vector<const domain::Track*> outputs;
    for (const auto& bus : state.buses())
    {
        if (bus.id != strip->id && !state.reaches(bus.id, strip->id))
            outputs.push_back(&bus);
    }
    const auto toMaster = oneIn(rng, 3U);
    const auto* output = toMaster ? nullptr : pickPointer(outputs, rng);
    return Value::object(
        {{"trackId", idText(strip->id)}, {"output", output != nullptr ? idText(output->id) : Value{""}}});
}

[[nodiscard]] inline Payload trackSetSend(const State& state, Rng& rng)
{
    // A send that exists only changes level; a new one must not close a loop.
    std::vector<std::pair<const domain::Track*, const domain::Track*>> routes;
    for (const auto* strip : allStrips(state, false))
    {
        for (const auto& bus : state.buses())
        {
            if (bus.id == strip->id)
                continue;
            if (strip->findSend(bus.id) != nullptr || !state.reaches(bus.id, strip->id))
                routes.emplace_back(strip, &bus);
        }
    }
    if (routes.empty())
        return std::nullopt;
    const auto& route = routes[below(rng, routes.size())];
    const auto level = drawVolume(rng);
    return Value::object({{"trackId", idText(route.first->id)},
                          {"busId", idText(route.second->id)},
                          {"levelDb", Value{level}}});
}

[[nodiscard]] inline Payload trackRemoveSend(const State& state, Rng& rng)
{
    std::vector<std::pair<domain::TrackId, domain::TrackId>> sends;
    for (const auto* strip : allStrips(state, false))
    {
        for (const auto& send : strip->sends)
            sends.emplace_back(strip->id, send.bus);
    }
    if (sends.empty())
        return std::nullopt;
    const auto& send = sends[below(rng, sends.size())];
    return Value::object({{"trackId", idText(send.first)}, {"busId", idText(send.second)}});
}

[[nodiscard]] inline Payload trackSetSolo(const State& state, Rng& rng)
{
    const auto* strip = pickPointer(allStrips(state, false), rng);
    if (strip == nullptr)
        return std::nullopt;
    const auto soloed = coin(rng);
    return Value::object({{"trackId", idText(strip->id)}, {"soloed", Value{soloed}}});
}

// --- lanes

[[nodiscard]] inline Payload laneCreate(const State&, Rng& rng)
{
    const auto laneId = freshId(rng);
    const auto name = drawName(rng);
    const auto index = intIn(rng, 0, 8);
    return Value::object({{"laneId", laneId}, {"name", Value{name}}, {"index", Value{index}}});
}

[[nodiscard]] inline Payload laneRemove(const State& state, Rng& rng)
{
    const auto* lane = pick(state.lanes(), rng);
    if (lane == nullptr)
        return std::nullopt;
    return one("laneId", idText(lane->id));
}

[[nodiscard]] inline Payload laneRename(const State& state, Rng& rng)
{
    const auto* lane = pick(state.lanes(), rng);
    if (lane == nullptr)
        return std::nullopt;
    const auto name = drawName(rng);
    return Value::object({{"laneId", idText(lane->id)}, {"name", Value{name}}});
}

[[nodiscard]] inline Payload laneSetMuted(const State& state, Rng& rng)
{
    const auto* lane = pick(state.lanes(), rng);
    if (lane == nullptr)
        return std::nullopt;
    return Value::object({{"laneId", idText(lane->id)}, {"muted", Value{coin(rng)}}});
}

[[nodiscard]] inline Payload laneMove(const State& state, Rng& rng)
{
    const auto* lane = pick(state.lanes(), rng);
    if (lane == nullptr)
        return std::nullopt;
    const auto index = intIn(rng, 0, 8);
    return Value::object({{"laneId", idText(lane->id)}, {"index", Value{index}}});
}

// --- direction

[[nodiscard]] inline Payload directionSet(const State&, Rng& rng)
{
    // Built as the domain's own struct and written by its own toValue: the
    // payload then reads back into exactly what the command writes again.
    domain::direction::Direction wanted;
    wanted.amount = static_cast<double>(rng() % 9U) / 8.0;

    const auto references = rng() % 3U;
    for (std::uint64_t index = 0; index < references; ++index)
    {
        domain::direction::Reference reference;
        reference.reading.name = "Essai.wav";
        reference.reading.digest = hexDigest(rng);
        reference.reading.seconds = quarters(rng, 4U, 960U);
        if (coin(rng))
        {
            reference.reading.bpm = drawTempo(rng);
            reference.reading.bpmConfidence = 0.5;
        }
        if (coin(rng))
            reference.reading.key = drawKey(rng);
        reference.weight = quarters(rng, 1U, 8U);
        wanted.references.push_back(std::move(reference));
    }

    if (coin(rng))
        wanted.corrections.bpm = drawTempo(rng);
    if (coin(rng))
        wanted.corrections.key = drawKey(rng);
    return one("direction", wanted.toValue());
}

// --- the table

struct Entry
{
    std::string_view type;
    Payload (*make)(const State&, Rng&);
};

// In the order CommandRegistry::withBuiltinCommands registers them.
inline constexpr auto table = std::to_array<Entry>({
    {"track.add", &trackAdd},
    {"track.remove", &trackRemove},
    {"track.rename", &trackRename},
    {"track.reorder", &trackReorder},
    {"clip.create_midi", &clipCreateMidi},
    {"note.add", &noteAdd},
    {"note.remove", &noteRemove},
    {"note.move", &noteMove},
    {"note.resize", &noteResize},
    {"note.set_velocity", &noteSetVelocity},
    {"note.set_lyrics", &noteSetLyrics},
    {"note.set_glide", &noteSetGlide},
    {"note.quantize", &noteQuantize},
    {"note.transpose", &noteTranspose},
    {"track.set_volume", &trackSetVolume},
    {"track.set_pan", &trackSetPan},
    {"track.set_muted", &trackSetMuted},
    {"transport.play", &nothing},
    {"transport.stop", &nothing},
    {"transport.set_position", &transportSetPosition},
    {"transport.set_loop", &transportSetLoop},
    {"automation.create_line", &automationCreateLine},
    {"automation.remove_line", &automationRemoveLine},
    {"automation.add_point", &automationAddPoint},
    {"automation.move_point", &automationMovePoint},
    {"automation.remove_point", &automationRemovePoint},
    {"automation.set_curve", &automationSetCurve},
    {"automation.write", &automationWrite},
    {"transport.set_mode", &transportSetMode},
    {"plugin.insert", &pluginInsert},
    {"plugin.remove", &pluginRemove},
    {"plugin.move", &pluginMove},
    {"plugin.set_bypassed", &pluginSetBypassed},
    {"plugin.set_sidechain", &pluginSetSidechain},
    {"plugin.set_parameter", &pluginSetParameter},
    {"tempo.insert", &tempoInsert},
    {"tempo.remove", &tempoRemove},
    {"tempo.set_bpm", &tempoSetBpm},
    {"tempo.move", &tempoMove},
    {"project.set_time_signature", &projectSetTimeSignature},
    {"pattern.create", &patternCreate},
    {"pattern.place", &patternPlace},
    {"pattern.add_track", &patternAddTrack},
    {"pattern.set_length", &patternSetLength},
    {"pattern.rename", &patternRename},
    {"pattern.remove", &patternRemove},
    {"placement.move", &placementMove},
    {"placement.trim", &placementTrim},
    {"placement.set_repeat", &placementSetRepeat},
    {"placement.remove", &placementRemove},
    {"track.set_sample", &trackSetSample},
    {"audio.place", &audioPlace},
    {"audio.move", &audioMove},
    {"audio.remove", &audioRemove},
    {"sample.edit", &sampleEdit},
    {"track.set_channel_pitch", &trackSetChannelPitch},
    {"plugin.capture_state", &pluginCaptureState},
    {"bus.add", &busAdd},
    {"track.set_output", &trackSetOutput},
    {"track.set_send", &trackSetSend},
    {"track.remove_send", &trackRemoveSend},
    {"track.set_solo", &trackSetSolo},
    {"track.set_role", &trackSetRole},
    {"lane.create", &laneCreate},
    {"lane.remove", &laneRemove},
    {"lane.rename", &laneRename},
    {"lane.move", &laneMove},
    {"lane.set_muted", &laneSetMuted},
    {"direction.set", &directionSet},
});

static_assert(table.size() == 69, "one entry per command of the built-in registry");

// Breaks one member of a payload so that the bus has to refuse it: a number
// out of every bound, an identifier nothing answers to, or a missing key.
// Finite numbers only, and inside a 32-bit int: NaN, infinity and truncated
// integers are other tests' subjects.
[[nodiscard]] inline Value spoilt(const Value& payload, Rng& rng)
{
    const auto* object = payload.asObject();
    if (object == nullptr || object->empty())
        return payload;

    auto members = *object;
    const auto index = below(rng, members.size());
    const bool dropped = oneIn(rng, 3U);
    auto& member = members[index].second;
    if (!dropped && member.isInt())
        member = Value{-1};
    else if (!dropped && member.isNumber())
        member = Value{-1000.25};
    else if (!dropped && member.isString() && member.asString().value().size() == domain::Ulid::textLength)
        member = freshId(rng);
    else
        members.erase(members.begin() + static_cast<std::ptrdiff_t>(index));
    return Value::object(std::move(members));
}

} // namespace detail

// A payload for that type of command, drawn against the state as it is.
//   - valid most of the time: identifiers taken from the state, fresh ones from
//     nextUlid, numbers inside their bounds, short ASCII strings;
//   - about one time in ten, meant to be refused (see detail::spoilt);
//   - nothing when the state holds nothing to act on, or the type is unknown here.
// The same seed against the same state gives the same payload.
[[nodiscard]] inline std::optional<domain::Value>
payloadFor(std::string_view type, const domain::ProjectState& state, Rng& rng)
{
    for (const auto& entry : detail::table)
    {
        if (entry.type != type)
            continue;
        auto payload = entry.make(state, rng);
        if (payload.has_value() && detail::oneIn(rng, 10U))
            return detail::spoilt(*payload, rng);
        return payload;
    }
    return std::nullopt;
}

// The types payloadFor knows how to draw.
[[nodiscard]] inline const std::vector<std::string>& knownTypes()
{
    static const std::vector<std::string> types = []
    {
        std::vector<std::string> names;
        for (const auto& entry : detail::table)
            names.emplace_back(entry.type);
        return names;
    }();
    return types;
}

} // namespace daw::testing::fuzz
