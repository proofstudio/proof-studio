// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/domain/base/Base.h"

#include "daw/domain/Tr.h"
#include "daw/domain/commands/AddNote.h"
#include "daw/domain/commands/DirectionCommands.h"
#include "daw/domain/commands/PatternCommands.h"
#include "daw/domain/commands/PluginCommands.h"
#include "daw/domain/commands/SampleCommands.h"
#include "daw/domain/commands/TempoCommands.h"
#include "daw/domain/commands/TrackCommands.h"
#include "daw/domain/direction/Arrangement.h"
#include "daw/domain/project/InternalEffects.h"
#include "daw/domain/project/PatternNames.h"

#include <algorithm>
#include <cctype>
#include <cmath>

namespace daw::domain::base
{
namespace
{

constexpr int patternBars = 4;
constexpr int looseBars = 8; // without sections: two blocks of each pattern

const Sound* soundOf(const Request& request, kit::Role role)
{
    return base::soundOf(request.kit, role);
}

direction::Combined referenceAlone(const direction::Reading& reading)
{
    direction::Direction alone;
    alone.references.push_back({reading, 1.0});
    return direction::combine(alone);
}

Value keyValue(const generation::Key& key)
{
    return Value::object(
        {{"tonic", Value{key.tonic}},
         {"mode", Value{std::string{key.mode == generation::Mode::major ? "major" : "minor"}}}});
}

} // namespace

const std::vector<DrumRow>& drumRows()
{
    // Six decibels of headroom: a kick, a snare and a hat struck together, and
    // the 808 under them, stay under 0 dBFS.
    static const std::vector<DrumRow> rows{
        {kit::Role::kick, "Kick", -6.0, &DrumPattern::kick},
        {kit::Role::snare, trKey("Caisse claire"), -8.0, &DrumPattern::snare},
        {kit::Role::closedHat, trKey("Charley"), -12.0, &DrumPattern::hat},
        {kit::Role::openHat, trKey("Charley ouvert"), -14.0, &DrumPattern::openHat},
        {kit::Role::percussion, "Percussion", -12.0, &DrumPattern::percussion},
    };
    return rows;
}

const Sound* soundOf(const std::vector<Sound>& kit, kit::Role role)
{
    for (const auto& sound : kit)
        if (sound.role == role)
            return &sound;
    if (role == kit::Role::snare) // a clap when the kit has no snare
        return soundOf(kit, kit::Role::clap);
    return nullptr;
}

int bassNote(int tonic, int pitchClass, bool sampled) noexcept
{
    const auto pitch = ((tonic % 12) + 12) % 12;
    if (!sampled)
        return 24 + pitch + (pitch < 4 ? 12 : 0); // E1 to D#2
    if (pitchClass < 0)
        return 60;
    auto offset = ((pitch - pitchClass) % 12 + 12) % 12;
    if (offset > 5)
        offset -= 12;
    return 60 + offset;
}

Plan plan(const Request& request)
{
    Plan out;
    const auto& reading = request.reading;

    out.bpm = request.uses.tempo && reading.bpm ? std::round(*reading.bpm) : request.projectBpm;
    out.bpm = std::clamp(out.bpm, 20.0, 999.0);

    if (request.uses.key && reading.key)
        out.key = *reading.key;
    else if (request.uses.key && !reading.keyCandidates.empty())
    {
        out.key = reading.keyCandidates.front();
        out.keyFrom = Plan::KeyFrom::candidate;
    }
    else if (const auto before = direction::combine(request.direction).key; before)
    {
        out.key = *before;
        out.keyFrom = Plan::KeyFrom::direction;
    }
    else
    {
        out.key = generation::Key{9, generation::Mode::minor};
        out.keyFrom = Plan::KeyFrom::fallback;
    }

    const auto candidates = drumsFor(out.bpm);
    out.drums = candidates[static_cast<std::size_t>(request.seed % candidates.size())];

    if (request.uses.structure)
    {
        const auto combined = referenceAlone(reading);
        const auto grid = direction::onGrid(combined);
        if (!grid.empty() && grid.size() == combined.sections.size())
        {
            out.sections = combined.sections;
            out.grid = grid;
        }
    }
    return out;
}

generation::RangeRequest chordsRequest(const Request& request)
{
    const auto planned = plan(request);
    generation::RangeRequest out;
    out.context.patternLength = patternBeats;
    out.context.beatsPerBar = 4.0;
    out.context.fromBeats = 0.0;
    out.context.toBeats = patternBeats;
    out.context.trackName = tr("Accords");

    using generation::Source;
    out.constraints.key = {planned.key, Source::imposed};
    out.constraints.resolution = {generation::Resolution::quarter, Source::imposed};
    out.constraints.density = {generation::Density::medium, Source::imposed};
    out.constraints.reg = {generation::Register::mid, Source::imposed};
    out.constraints.role = {generation::Role::chords, Source::imposed};
    out.constraints.form = {generation::Form::loop, Source::imposed};
    out.variant = static_cast<int>(request.seed % 1000U);
    return out;
}

Base prepare(const Request& request,
             const std::vector<generation::GhostNote>& chords,
             std::string_view chordsSource,
             const std::function<Ulid()>& nextId)
{
    Base out;
    out.plan = plan(request);
    const auto& planned = out.plan;
    const auto& drums = *planned.drums;
    auto& commands = out.commands;

    // The direction: the song added (its reading replaced when it is there
    // already), and what the person set aside written as a correction; a
    // correction from before gives way to what the song is the model for.
    auto direction = request.direction;
    std::erase_if(direction.references,
                  [&request](const direction::Reference& reference)
                  { return reference.reading.digest == request.reading.digest; });
    direction.references.push_back({request.reading, 1.0});
    if (!request.uses.tempo)
        direction.corrections.bpm = request.projectBpm;
    else if (request.reading.bpm)
        direction.corrections.bpm.reset();
    if (!request.uses.key || planned.keyFrom == Plan::KeyFrom::candidate)
        direction.corrections.key = planned.key;
    else if (request.reading.key)
        direction.corrections.key.reset();
    commands.push_back(std::make_unique<SetDirection>(direction));

    if (request.uses.tempo && request.reading.bpm)
        commands.push_back(
            std::make_unique<SetTempoPointBpm>(ProjectState::originTempoPointId(), planned.bpm));

    // The channels, each on its insert.
    const auto channel = [&](const std::string& name, double volumeDb, const Sound* sound)
    {
        const TrackId track{nextId()};
        commands.push_back(std::make_unique<AddTrack>(track, name, volumeDb, TrackId{nextId()}));
        if (sound != nullptr)
            commands.push_back(std::make_unique<SetTrackSample>(track, sound->sample));
        ++out.channels;
        return track;
    };
    auto names = request.patternNames;
    const auto pattern = [&]
    {
        const PatternId id{nextId()};
        // Four bars, not fixed: an edit by hand makes the length follow the
        // notes, as for every pattern.
        names.push_back(freePatternName(names));
        commands.push_back(std::make_unique<CreatePattern>(id, names.back(), patternBeats));
        return std::pair{id, names.back()};
    };
    const auto row = [&](PatternId id, TrackId track)
    {
        const ClipId clip{nextId()};
        commands.push_back(std::make_unique<AddPatternTrack>(id, clip, track));
        return clip;
    };
    const auto note = [&](ClipId clip, int pitch, double start, double length, int velocity)
    {
        Note made{};
        made.id = NoteId{nextId()};
        made.pitch = pitch;
        made.startBeats = start;
        made.lengthBeats = length;
        made.velocity = std::clamp(velocity, Note::lowestVelocity, Note::highestVelocity);
        commands.push_back(std::make_unique<AddNote>(clip, made));
    };

    // The drums: a row a sound of the kit that the pattern plays.
    std::vector<std::pair<TrackId, std::vector<Hit>>> drumChannels;
    Value::Array kitSaid;
    for (const auto& drumRow : drumRows())
    {
        const auto* sound = soundOf(request, drumRow.role);
        auto hits = hitsOf(drums.*drumRow.row, drums.swing, patternBars);
        if (sound == nullptr || hits.empty())
            continue;
        const auto name = drumRow.role == kit::Role::snare && sound->role == kit::Role::clap
                              ? std::string{"Clap"}
                              : std::string{tr(drumRow.name)};
        drumChannels.emplace_back(channel(name, drumRow.volumeDb, sound), std::move(hits));
        kitSaid.push_back(Value::object({{"role", Value{std::string{kit::tokenOf(sound->role)}}},
                                         {"name", Value{sound->sample.name}},
                                         {"digest", Value{sound->sample.blob.digest}}}));
    }
    const auto* bassSound = soundOf(request, kit::Role::bass808);
    const auto bassTrack = channel("808", -6.0, bassSound);
    if (bassSound != nullptr)
        kitSaid.push_back(Value::object({{"role", Value{std::string{kit::tokenOf(bassSound->role)}}},
                                         {"name", Value{bassSound->sample.name}},
                                         {"digest", Value{bassSound->sample.blob.digest}}}));
    const auto chordsTrack = channel(tr("Accords"), -12.0, nullptr);
    // On the piano of Proof, not the sine of the built-in synth.
    commands.push_back(std::make_unique<InsertPlugin>(chordsTrack, pianoInstance(PluginId{nextId()}), 0));

    std::vector<direction::Arranged> arranged;
    if (!drumChannels.empty())
    {
        const auto [id, name] = pattern();
        for (const auto& [track, hits] : drumChannels)
        {
            const auto clip = row(id, track);
            for (const auto& hit : hits)
                note(clip, 60, hit.beat, hit.length, hit.velocity);
        }
        arranged.push_back({id, patternBeats, direction::drumsStem, name});
    }

    // The 808: with every kick, on the tonic, held until the next one.
    {
        const auto [id, name] = pattern();
        const auto clip = row(id, bassTrack);
        const auto kicks = hitsOf(drums.kick, drums.swing, patternBars);
        const auto pitch = bassNote(
            planned.key.tonic, bassSound != nullptr ? bassSound->pitchClass : -1, bassSound != nullptr);
        for (std::size_t index = 0; index < kicks.size(); ++index)
        {
            const auto next = index + 1 < kicks.size() ? kicks[index + 1].beat : patternBeats;
            const auto length = std::clamp(next - kicks[index].beat, 0.25, 2.0);
            note(clip, pitch, kicks[index].beat, std::min(length, patternBeats - kicks[index].beat), 100);
        }
        arranged.push_back({id, patternBeats, direction::bassStem, name});
    }

    // The chords, as the source of notes answered, kept within the pattern.
    {
        const auto [id, name] = pattern();
        const auto clip = row(id, chordsTrack);
        for (const auto& chord : chords)
            if (chord.startBeats >= 0.0 && chord.startBeats < patternBeats)
                note(clip,
                     std::clamp(chord.pitch, Note::lowestPitch, Note::highestPitch),
                     chord.startBeats,
                     std::min(chord.lengthBeats, patternBeats - chord.startBeats),
                     chord.velocity);
        arranged.push_back({id, patternBeats, direction::otherStem, name});
    }

    // The blocks: along the song's sections, by the rules of the arrangement;
    // without them, eight bars.
    std::vector<direction::Laying> laid;
    if (!planned.sections.empty())
    {
        auto arrangement = direction::arrange(planned.sections, planned.grid, arranged);
        laid = std::move(arrangement.laid);
        out.sections = std::move(arrangement.said);
    }
    else
        for (const auto& item : arranged)
            for (double start = 0.0; start < looseBars * 4.0; start += patternBeats)
                laid.push_back({item.pattern, start, std::nullopt});
    double end = 0.0;
    for (const auto& laying : laid)
    {
        commands.push_back(std::make_unique<PlacePattern>(
            PlacementId{nextId()}, laying.pattern, laying.startBeats, LaneId{}, 0.0, laying.lengthBeats));
        end = std::max(end, laying.startBeats + laying.lengthBeats.value_or(patternBeats));
    }
    out.bars = static_cast<int>(std::ceil(end / 4.0 - 1e-9));

    const auto keyFrom = planned.keyFrom == Plan::KeyFrom::candidate   ? tr(" (la plus proche, pas sûre)")
                         : planned.keyFrom == Plan::KeyFrom::direction ? tr(" (celle de la Direction)")
                         : planned.keyFrom == Plan::KeyFrom::fallback
                             ? tr(" (par défaut : aucune tonalité lue)")
                             : "";
    out.said = tr("{1} BPM · {2}{3} · {4} · {5} canaux · {6} mesures",
                  static_cast<int>(planned.bpm),
                  generation::describe(planned.key),
                  keyFrom,
                  std::string{drums.name},
                  out.channels,
                  out.bars);

    out.provenance = Value::object(
        {{"porte", Value{std::string{"base"}}},
         {"seed", Value{static_cast<std::int64_t>(request.seed)}},
         {"reference",
          Value::object({{"digest", Value{request.reading.digest}}, {"name", Value{request.reading.name}}})},
         {"uses",
          Value::object({{"tempo", Value{request.uses.tempo}},
                         {"key", Value{request.uses.key}},
                         {"sound", Value{request.uses.sound}},
                         {"structure", Value{request.uses.structure}}})},
         {"bpm", Value{planned.bpm}},
         {"key", keyValue(planned.key)},
         {"drums",
          Value::object({{"family", Value{std::string{nameOf(drums.family)}}},
                         {"name", Value{std::string{drums.name}}}})},
         {"chords",
          Value::object({{"source", Value{std::string{chordsSource}}},
                         {"variant", Value{chordsRequest(request).variant}}})},
         {"kit", Value::array(std::move(kitSaid))},
         {"sections", Value{static_cast<std::int64_t>(planned.sections.size())}}});
    return out;
}

Base drumsOnKit(const std::vector<Sound>& kit,
                double bpm,
                std::uint64_t seed,
                const std::vector<std::string>& patternNames,
                const std::function<Ulid()>& nextId)
{
    Base out;
    out.plan.bpm = bpm;
    const auto candidates = drumsFor(bpm);
    out.plan.drums = candidates[static_cast<std::size_t>(seed % candidates.size())];
    const auto& drums = *out.plan.drums;
    auto& commands = out.commands;

    // A channel a sound, at the base's levels: the drums strike together.
    Request asked;
    asked.kit = kit;
    std::vector<std::pair<TrackId, std::vector<Hit>>> rows;
    Value::Array kitSaid;
    for (const auto& sound : kit)
    {
        const auto drumRow = std::find_if(drumRows().begin(),
                                          drumRows().end(),
                                          [&](const DrumRow& row)
                                          {
                                              const auto* played = soundOf(asked, row.role);
                                              return played != nullptr && played->role == sound.role;
                                          });
        const auto isBass = sound.role == kit::Role::bass808;
        const TrackId track{nextId()};
        const auto name = drumRow == drumRows().end() ? std::string{isBass ? "808" : kit::tokenOf(sound.role)}
                          : sound.role == kit::Role::clap ? std::string{"Clap"}
                                                          : std::string{tr(drumRow->name)};
        const auto volume = drumRow != drumRows().end() ? drumRow->volumeDb : isBass ? -6.0 : 0.0;
        commands.push_back(std::make_unique<AddTrack>(track, name, volume, TrackId{nextId()}));
        commands.push_back(std::make_unique<SetTrackSample>(track, sound.sample));
        ++out.channels;
        kitSaid.push_back(Value::object({{"role", Value{std::string{kit::tokenOf(sound.role)}}},
                                         {"name", Value{sound.sample.name}},
                                         {"digest", Value{sound.sample.blob.digest}}}));
        if (drumRow != drumRows().end())
            if (auto hits = hitsOf(drums.*(drumRow->row), drums.swing, patternBars); !hits.empty())
                rows.emplace_back(track, std::move(hits));
    }

    if (!rows.empty())
    {
        const PatternId id{nextId()};
        commands.push_back(std::make_unique<CreatePattern>(id, freePatternName(patternNames), patternBeats));
        for (const auto& [track, hits] : rows)
        {
            const ClipId clip{nextId()};
            commands.push_back(std::make_unique<AddPatternTrack>(id, clip, track));
            for (const auto& hit : hits)
            {
                Note made{};
                made.id = NoteId{nextId()};
                made.pitch = 60;
                made.startBeats = hit.beat;
                made.lengthBeats = hit.length;
                made.velocity = std::clamp(hit.velocity, Note::lowestVelocity, Note::highestVelocity);
                commands.push_back(std::make_unique<AddNote>(clip, made));
            }
        }
        for (double start = 0.0; start < looseBars * 4.0; start += patternBeats)
            commands.push_back(std::make_unique<PlacePattern>(
                PlacementId{nextId()}, id, start, LaneId{}, 0.0, std::nullopt));
        out.bars = looseBars;
    }

    out.said = tr("{1} BPM · {2} · {3} canaux · {4} mesures",
                  static_cast<int>(std::round(bpm)),
                  std::string{drums.name},
                  out.channels,
                  out.bars);
    out.provenance = Value::object({{"porte", Value{std::string{"kit"}}},
                                    {"seed", Value{static_cast<std::int64_t>(seed)}},
                                    {"bpm", Value{bpm}},
                                    {"drums",
                                     Value::object({{"family", Value{std::string{nameOf(drums.family)}}},
                                                    {"name", Value{std::string{drums.name}}}})},
                                    {"kit", Value::array(std::move(kitSaid))}});
    return out;
}

generation::RangeRequest drumRequest(kit::Role role, std::uint64_t seed)
{
    using generation::Density;
    using generation::Resolution;
    using generation::Source;
    generation::RangeRequest out;
    out.context.patternLength = patternBeats;
    out.context.beatsPerBar = 4.0;
    out.context.fromBeats = 0.0;
    out.context.toBeats = patternBeats;
    out.context.sampleChannel = true;
    out.context.channelPitch = 60;

    // A kick sparse on eighths, a snare sparse on quarters, a hat dense on sixteenths: the rack's three rows.
    auto resolution = Resolution::eighth;
    auto density = Density::sparse;
    if (role == kit::Role::snare)
        resolution = Resolution::quarter;
    else if (role == kit::Role::closedHat)
    {
        resolution = Resolution::sixteenth;
        density = Density::dense;
    }
    const auto row = std::find_if(
        drumRows().begin(), drumRows().end(), [role](const DrumRow& each) { return each.role == role; });
    out.context.trackName =
        row != drumRows().end() ? std::string{tr(row->name)} : std::string{kit::tokenOf(role)};
    out.constraints.resolution = {resolution, Source::imposed};
    out.constraints.density = {density, Source::imposed};
    out.constraints.reg = {generation::Register::mid, Source::imposed};
    out.constraints.role = {generation::Role::rhythm, Source::imposed};
    out.constraints.form = {generation::Form::loop, Source::imposed};
    out.variant = static_cast<int>((seed + static_cast<std::uint64_t>(role) * 7919U) % 1000U);
    return out;
}

DrumSounds drumSounds(std::vector<Sound> own, const std::function<std::vector<Sound>()>& proofs)
{
    // A row: the snare's, whether a snare or a clap plays it.
    const auto rowOf = [](kit::Role role) { return role == kit::Role::clap ? kit::Role::snare : role; };
    const auto isRow = [&rowOf](kit::Role role) {
        return rowOf(role) == kit::Role::kick || rowOf(role) == kit::Role::snare ||
               role == kit::Role::closedHat;
    };
    DrumSounds out;
    out.sounds = std::move(own);
    const auto lacks = [&out, &rowOf](kit::Role row)
    {
        return std::none_of(out.sounds.begin(),
                            out.sounds.end(),
                            [&](const Sound& sound) { return rowOf(sound.role) == row; });
    };
    const bool mine = !(lacks(kit::Role::kick) && lacks(kit::Role::snare) && lacks(kit::Role::closedHat));
    bool theirs = false;
    if (lacks(kit::Role::kick) || lacks(kit::Role::snare) || lacks(kit::Role::closedHat))
        for (auto& sound : proofs())
            if (isRow(sound.role) && lacks(rowOf(sound.role)))
            {
                out.sounds.push_back(std::move(sound));
                theirs = true;
            }
    out.from = mine && theirs ? tr("tes sons et ceux de Proof")
               : mine         ? tr("tes sons")
                              : tr("les sons de Proof");
    return out;
}

Base drumsWritten(const std::vector<Sound>& kit,
                  const std::vector<DrumLine>& lines,
                  const std::vector<std::string>& patternNames,
                  const std::function<Ulid()>& nextId)
{
    Base out;
    std::vector<std::pair<TrackId, const DrumLine*>> rows;
    std::vector<std::string> names; // what was written, said as it was: « kick, clap et charley »
    Value::Array kitSaid;
    for (const auto& line : lines)
    {
        const auto* sound = soundOf(kit, line.role);
        const auto row = std::find_if(drumRows().begin(),
                                      drumRows().end(),
                                      [&line](const DrumRow& each) { return each.role == line.role; });
        if (sound == nullptr || row == drumRows().end() || line.notes.empty())
            continue;
        const TrackId track{nextId()};
        const auto name = sound->role == kit::Role::clap ? std::string{"Clap"} : std::string{row->name};
        out.commands.push_back(std::make_unique<AddTrack>(track, name, row->volumeDb, TrackId{nextId()}));
        out.commands.push_back(std::make_unique<SetTrackSample>(track, sound->sample));
        ++out.channels;
        auto lower = name;
        std::transform(lower.begin(),
                       lower.end(),
                       lower.begin(),
                       [](unsigned char letter) { return static_cast<char>(std::tolower(letter)); });
        names.push_back(std::move(lower));
        kitSaid.push_back(Value::object({{"role", Value{std::string{kit::tokenOf(sound->role)}}},
                                         {"name", Value{sound->sample.name}},
                                         {"digest", Value{sound->sample.blob.digest}}}));
        rows.emplace_back(track, &line);
    }
    if (rows.empty())
        return out;

    const PatternId id{nextId()};
    out.commands.push_back(std::make_unique<CreatePattern>(id, freePatternName(patternNames), patternBeats));
    for (const auto& [track, line] : rows)
    {
        const ClipId clip{nextId()};
        out.commands.push_back(std::make_unique<AddPatternTrack>(id, clip, track));
        for (const auto& ghost : line->notes)
        {
            Note made{};
            made.id = NoteId{nextId()};
            made.pitch = 60; // a sample channel plays its sound on any key
            made.startBeats = ghost.startBeats;
            made.lengthBeats = ghost.lengthBeats;
            made.velocity = std::clamp(ghost.velocity, Note::lowestVelocity, Note::highestVelocity);
            out.commands.push_back(std::make_unique<AddNote>(clip, made));
        }
    }
    for (double start = 0.0; start < looseBars * 4.0; start += patternBeats)
        out.commands.push_back(
            std::make_unique<PlacePattern>(PlacementId{nextId()}, id, start, LaneId{}, 0.0, std::nullopt));
    out.bars = looseBars;
    std::string listed;
    for (std::size_t index = 0; index < names.size(); ++index)
        listed += (index == 0 ? "" : index + 1 == names.size() ? tr(" et ") : ", ") + names[index];
    out.said = tr("{1} · {2} mesures", listed, out.bars);
    out.provenance =
        Value::object({{"porte", Value{std::string{"batterie"}}}, {"kit", Value::array(std::move(kitSaid))}});
    return out;
}

} // namespace daw::domain::base
