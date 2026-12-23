// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/domain/base/Beat.h"

#include "daw/domain/Tr.h"
#include "daw/domain/commands/AddNote.h"
#include "daw/domain/commands/DirectionCommands.h"
#include "daw/domain/commands/LaneCommands.h"
#include "daw/domain/commands/NoteEditCommands.h"
#include "daw/domain/commands/PatternCommands.h"
#include "daw/domain/commands/PluginCommands.h"
#include "daw/domain/commands/SampleCommands.h"
#include "daw/domain/commands/TempoCommands.h"
#include "daw/domain/commands/TrackCommands.h"
#include "daw/domain/lyrics/Lyrics.h"
#include "daw/domain/project/InternalEffects.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace daw::domain::beat
{
namespace
{

constexpr int patternBars = 4;
constexpr double beatsPerBar = 4.0;
constexpr double dropBeats = 4.0; // the 808 leaves the last bar before a chorus
constexpr std::size_t mostLyrics = 8;

// The service's lists (services/src/daw_services/copilot/beat.py), the plan refused outside them.
constexpr std::array<const char*, 12> tonicNames{
    "C", "C#", "D", "Eb", "E", "F", "F#", "G", "Ab", "A", "Bb", "B"};
constexpr std::array<const char*, 4> soundWords{"dark", "bright", "short", "long"};

const char* familyName(base::Family family)
{
    switch (family)
    {
    case base::Family::trap:
        return "trap";
    case base::Family::drill:
        return "drill";
    case base::Family::boomBap:
        return "boom bap";
    case base::Family::afro:
        return "afro";
    case base::Family::pop:
        return "pop";
    case base::Family::lofi:
        return "lofi";
    case base::Family::drillFr: // the MCP door's alone, never a plan's
    case base::Family::reggaeton:
        break;
    }
    return "trap";
}

// The family's starting drums: the first for the verse, the second (busier) for the chorus.
std::vector<const base::DrumPattern*> drumsOf(base::Family family)
{
    std::vector<const base::DrumPattern*> out;
    for (const auto& drums : base::startingDrums())
        if (drums.family == family)
            out.push_back(&drums);
    return out;
}

generation::RangeRequest notesRequest(const Request& request,
                                      generation::Role role,
                                      generation::Resolution resolution,
                                      generation::Register reg,
                                      generation::Form form,
                                      std::string_view trackName)
{
    generation::RangeRequest out;
    out.context.patternLength = patternBeats;
    out.context.beatsPerBar = beatsPerBar;
    out.context.fromBeats = 0.0;
    out.context.toBeats = patternBeats;
    out.context.trackName = trackName;

    using generation::Source;
    out.constraints.key = {request.plan.key, Source::imposed};
    out.constraints.resolution = {resolution, Source::imposed};
    out.constraints.density = {generation::Density::medium, Source::imposed};
    out.constraints.reg = {reg, Source::imposed};
    out.constraints.role = {role, Source::imposed};
    out.constraints.form = {form, Source::imposed};
    out.variant = static_cast<int>(request.seed % 1000U);
    return out;
}

} // namespace

Result<Plan> Plan::fromValue(const Value& value)
{
    Plan plan;
    const auto family = value.stringAt("family");
    if (!family.ok())
        return family.error();
    bool known = false;
    for (const auto candidate : {base::Family::trap,
                                 base::Family::drill,
                                 base::Family::boomBap,
                                 base::Family::afro,
                                 base::Family::pop,
                                 base::Family::lofi})
        if (family.value() == familyName(candidate))
        {
            plan.family = candidate;
            known = true;
        }
    if (!known)
        return Error{ErrorCode::invalidArgument, tr("genre inconnu : {1}", family.value())};

    const auto bpm = value.doubleAt("bpm");
    if (!bpm.ok() || bpm.value() < leastBpm || bpm.value() > mostBpm)
        return Error{ErrorCode::invalidArgument, tr("tempo hors de 60 à 180")};
    plan.bpm = bpm.value();

    const auto tonic = value.stringAt("tonic");
    const auto found =
        tonic.ok() ? std::find(tonicNames.begin(), tonicNames.end(), tonic.value()) : tonicNames.end();
    if (found == tonicNames.end())
        return Error{ErrorCode::invalidArgument, tr("tonique inconnue")};
    plan.key.tonic = static_cast<int>(found - tonicNames.begin());

    const auto mode = value.stringAt("mode");
    if (!mode.ok() || (mode.value() != "minor" && mode.value() != "major"))
        return Error{ErrorCode::invalidArgument, tr("mode inconnu")};
    plan.key.mode = mode.value() == "major" ? generation::Mode::major : generation::Mode::minor;

    const auto form = value.stringAt("form");
    if (!form.ok() || (form.value() != "courte" && form.value() != "standard"))
        return Error{ErrorCode::invalidArgument, tr("forme inconnue")};
    plan.length = form.value() == "courte" ? Length::shortForm : Length::standard;

    if (const auto* words = value.find("words"); words != nullptr && words->asArray() != nullptr)
        for (const auto& word : *words->asArray())
        {
            const auto text = word.asString();
            if (!text.ok() ||
                std::find(soundWords.begin(), soundWords.end(), text.value()) == soundWords.end())
                return Error{ErrorCode::invalidArgument, tr("mot du son inconnu")};
            plan.words.push_back(text.value());
        }
    if (const auto* lyrics = value.find("lyrics"); lyrics != nullptr && lyrics->asArray() != nullptr)
        for (const auto& line : *lyrics->asArray())
            if (const auto text = line.asString();
                text.ok() && !text.value().empty() && plan.lyrics.size() < mostLyrics)
                plan.lyrics.push_back(text.value());
    if (const auto sentence = value.stringAt("sentence"); sentence.ok())
        plan.sentence = sentence.value();
    return plan;
}

Value Plan::toValue() const
{
    Value::Array wordsOut;
    for (const auto& word : words)
        wordsOut.push_back(Value{word});
    Value::Array lyricsOut;
    for (const auto& line : lyrics)
        lyricsOut.push_back(Value{line});
    return Value::object(
        {{"family", Value{std::string{familyName(family)}}},
         {"bpm", Value{bpm}},
         {"tonic", Value{std::string{tonicNames[static_cast<std::size_t>(key.tonic % 12)]}}},
         {"mode", Value{std::string{key.mode == generation::Mode::major ? "major" : "minor"}}},
         {"form", Value{std::string{length == Length::shortForm ? "courte" : "standard"}}},
         {"words", Value::array(std::move(wordsOut))},
         {"lyrics", Value::array(std::move(lyricsOut))},
         {"sentence", Value{sentence}}});
}

const std::vector<Section>& formOf(Length length)
{
    //                                   bars drums chorus bass  chords melody
    static const std::vector<Section> standard{{"Intro", 4, false, false, false, true, false},
                                               {"Couplet", 16, true, false, true, true, false},
                                               {"Refrain", 8, true, true, true, true, true},
                                               {"Couplet", 16, true, false, true, true, false},
                                               {"Refrain", 8, true, true, true, true, true},
                                               {"Outro", 4, false, false, false, true, true}};
    static const std::vector<Section> shortForm{{"Intro", 4, false, false, false, true, false},
                                                {"Refrain", 8, true, true, true, true, true},
                                                {"Couplet", 8, true, false, true, true, false},
                                                {"Refrain", 8, true, true, true, true, true}};
    return length == Length::shortForm ? shortForm : standard;
}

generation::RangeRequest chordsRequest(const Request& request)
{
    return notesRequest(request,
                        generation::Role::chords,
                        generation::Resolution::quarter,
                        generation::Register::mid,
                        generation::Form::loop,
                        tr("Accords"));
}

generation::RangeRequest melodyRequest(const Request& request)
{
    const auto fast = request.plan.family == base::Family::trap || request.plan.family == base::Family::drill;
    return notesRequest(request,
                        generation::Role::melody,
                        fast ? generation::Resolution::sixteenth : generation::Resolution::eighth,
                        generation::Register::high,
                        generation::Form::aab,
                        tr("Mélodie"));
}

Song compose(const Request& request,
             const std::vector<generation::GhostNote>& chords,
             const std::vector<generation::GhostNote>& melody,
             const std::function<Ulid()>& nextId)
{
    Song out;
    const auto& plan = request.plan;
    const auto& form = formOf(plan.length);
    const auto drums = drumsOf(plan.family);
    const auto* verseDrums = drums.front();
    const auto* chorusDrums = drums.size() > 1 ? drums[1] : drums.front();
    std::vector<std::string> patternNames;
    std::size_t lanes = 0;

    const auto step = [&](std::string what) -> Step&
    {
        out.steps.push_back({tr("Fais-moi un beat : {1}", what), {}, {}});
        return out.steps.back();
    };
    const auto lane = [&](Step& into, const std::string& name)
    {
        const LaneId id{nextId()};
        into.commands.push_back(std::make_unique<CreateLane>(id, name, lanes++));
        return id;
    };
    const auto channel = [&](Step& into, const std::string& name, double volumeDb, const base::Sound* sound)
    {
        const TrackId track{nextId()};
        into.commands.push_back(std::make_unique<AddTrack>(track, name, volumeDb, TrackId{nextId()}));
        if (sound != nullptr)
            into.commands.push_back(std::make_unique<SetTrackSample>(track, sound->sample));
        return track;
    };
    const auto pattern = [&](Step& into, const std::string& name)
    {
        const PatternId id{nextId()};
        patternNames.push_back(name);
        // On the step's lanes, a lane a part: no lane of its own.
        into.commands.push_back(std::make_unique<CreatePattern>(id, name, patternBeats, false));
        return id;
    };
    const auto row = [&](Step& into, PatternId id, TrackId track)
    {
        const ClipId clip{nextId()};
        into.commands.push_back(std::make_unique<AddPatternTrack>(id, clip, track));
        return clip;
    };
    const auto note = [&](Step& into, ClipId clip, int pitch, double start, double length, int velocity)
    {
        Note made{};
        made.id = NoteId{nextId()};
        made.pitch = std::clamp(pitch, Note::lowestPitch, Note::highestPitch);
        made.startBeats = start;
        made.lengthBeats = length;
        made.velocity = std::clamp(velocity, Note::lowestVelocity, Note::highestVelocity);
        into.commands.push_back(std::make_unique<AddNote>(clip, made));
    };
    const auto ghosts = [&](Step& into, ClipId clip, const std::vector<generation::GhostNote>& notes)
    {
        for (const auto& ghost : notes)
            if (ghost.startBeats >= 0.0 && ghost.startBeats < patternBeats)
                note(into,
                     clip,
                     ghost.pitch,
                     ghost.startBeats,
                     std::min(ghost.lengthBeats, patternBeats - ghost.startBeats),
                     ghost.velocity);
    };
    // A pattern laid along the sections that want it, a block every four bars; `cut` shortens the
    // block that ends just before a chorus.
    const auto lay = [&](Step& into, PatternId id, LaneId laneId, auto wants, bool cut)
    {
        double start = 0.0;
        for (std::size_t index = 0; index < form.size(); ++index)
        {
            const auto& section = form[index];
            const auto end = start + section.bars * beatsPerBar;
            if (wants(section))
                for (double at = start; at < end; at += patternBeats)
                {
                    std::optional<double> length;
                    // Before a chorus only: the outro has the melody too, never the chorus's drums.
                    const auto beforeChorus = index + 1 < form.size() && form[index + 1].chorusDrums;
                    if (cut && beforeChorus && at + patternBeats >= end)
                        length = patternBeats - dropBeats;
                    into.commands.push_back(
                        std::make_unique<PlacePattern>(PlacementId{nextId()}, id, at, laneId, 0.0, length));
                }
            start = end;
        }
        out.bars = static_cast<int>(start / beatsPerBar);
    };

    // 1. The tempo and the key, as the direction's corrections: no reference, nothing guessed.
    {
        auto& tempo = step(tr("le tempo"));
        tempo.commands.push_back(
            std::make_unique<SetTempoPointBpm>(ProjectState::originTempoPointId(), plan.bpm));
        direction::Direction direction;
        direction.corrections.bpm = plan.bpm;
        direction.corrections.key = plan.key;
        tempo.commands.push_back(std::make_unique<SetDirection>(direction));
        tempo.said = tr("{1} BPM, {2} : un double-clic sur le tempo le saisit.",
                        static_cast<int>(std::round(plan.bpm)),
                        generation::describe(plan.key));
    }

    // 2. The drums: a channel a sound the family's drums play, a verse and a chorus pattern.
    {
        auto& drumStep = step(tr("la batterie"));
        const auto drumLane = lane(drumStep, tr("Batterie"));
        std::vector<std::pair<TrackId, const base::DrumRow*>> channels;
        for (const auto& drumRow : base::drumRows())
        {
            const auto* sound = base::soundOf(request.kit, drumRow.role);
            if (sound == nullptr)
                continue;
            if (base::hitsOf(verseDrums->*drumRow.row, verseDrums->swing, patternBars).empty() &&
                base::hitsOf(chorusDrums->*drumRow.row, chorusDrums->swing, patternBars).empty())
                continue;
            const auto name = drumRow.role == kit::Role::snare && sound->role == kit::Role::clap
                                  ? std::string{"Clap"}
                                  : std::string{tr(drumRow.name)};
            channels.emplace_back(channel(drumStep, name, drumRow.volumeDb, sound), &drumRow);
        }
        const auto drumPattern = [&](const base::DrumPattern* drums, const std::string& name)
        {
            const auto id = pattern(drumStep, name);
            for (const auto& [track, drumRow] : channels)
            {
                const auto hits = base::hitsOf(drums->*(drumRow->row), drums->swing, patternBars);
                if (hits.empty())
                    continue;
                const auto clip = row(drumStep, id, track);
                for (const auto& hit : hits)
                    note(drumStep, clip, 60, hit.beat, hit.length, hit.velocity);
            }
            return id;
        };
        if (!channels.empty())
        {
            const auto verse = drumPattern(verseDrums, tr("Batterie couplet"));
            const auto chorus = drumPattern(chorusDrums, tr("Batterie refrain"));
            lay(drumStep, verse, drumLane, [](const Section& s) { return s.drums && !s.chorusDrums; }, false);
            lay(drumStep, chorus, drumLane, [](const Section& s) { return s.drums && s.chorusDrums; }, false);
        }
        drumStep.said =
            tr("Batterie {1} ({2}, puis {3} au refrain) : un clic dans la rangée d'un son pose un coup.",
               familyName(plan.family),
               std::string{verseDrums->name},
               std::string{chorusDrums->name});
    }

    // 3. The 808 on the tonic with every kick, out the bar before a chorus; the chords on Proof's piano.
    {
        auto& harmony = step(tr("la 808 et les accords"));
        const auto bassLane = lane(harmony, "808");
        const auto chordsLane = lane(harmony, tr("Accords"));
        const auto* bassSound = base::soundOf(request.kit, kit::Role::bass808);
        const auto bassTrack = channel(harmony, "808", -6.0, bassSound);
        out.bassTrack = bassTrack;
        const auto chordsTrack = channel(harmony, tr("Accords"), -12.0, nullptr);
        harmony.commands.push_back(
            std::make_unique<InsertPlugin>(chordsTrack, pianoInstance(PluginId{nextId()}), 0));

        const auto bass = pattern(harmony, "808");
        const auto bassClip = row(harmony, bass, bassTrack);
        const auto kicks = base::hitsOf(verseDrums->kick, verseDrums->swing, patternBars);
        const auto pitch = base::bassNote(
            plan.key.tonic, bassSound != nullptr ? bassSound->pitchClass : -1, bassSound != nullptr);
        for (std::size_t index = 0; index < kicks.size(); ++index)
        {
            const auto next = index + 1 < kicks.size() ? kicks[index + 1].beat : patternBeats;
            const auto length = std::clamp(next - kicks[index].beat, 0.25, 2.0);
            note(harmony,
                 bassClip,
                 pitch,
                 kicks[index].beat,
                 std::min(length, patternBeats - kicks[index].beat),
                 100);
        }
        const auto chordsPattern = pattern(harmony, tr("Accords"));
        ghosts(harmony, row(harmony, chordsPattern, chordsTrack), chords);
        lay(harmony, bass, bassLane, [](const Section& s) { return s.bass; }, true);
        lay(harmony, chordsPattern, chordsLane, [](const Section& s) { return s.chords; }, false);
        harmony.said =
            tr("La 808 sur la tonique, coupée la mesure d'avant le refrain ; les accords au piano de "
               "Proof : un double-clic sur un bloc ouvre ses notes.");
    }

    // 4. The melody, in the chorus and the outro, on Proof's piano: the voice will sing it.
    {
        auto& lead = step(tr("la mélodie"));
        const auto melodyLane = lane(lead, tr("Mélodie"));
        out.melodyTrack = channel(lead, tr("Mélodie"), -10.0, nullptr);
        lead.commands.push_back(
            std::make_unique<InsertPlugin>(out.melodyTrack, pianoInstance(PluginId{nextId()}), 0));
        out.melodyPattern = pattern(lead, tr("Mélodie"));
        out.melodyClip = row(lead, out.melodyPattern, out.melodyTrack);
        ghosts(lead, out.melodyClip, melody);
        double start = 0.0;
        for (const auto& section : form)
        {
            if (section.melody)
                break;
            start += section.bars * beatsPerBar;
        }
        out.firstChorusBeats = start;
        lay(lead, out.melodyPattern, melodyLane, [](const Section& s) { return s.melody; }, false);
        lead.said =
            tr("La mélodie du refrain, au piano : écris des notes à la main, la suite en gris propose la "
               "fin, Tab la garde.");
    }

    Value::Array kitSaid;
    for (const auto& sound : request.kit)
        kitSaid.push_back(Value::object({{"role", Value{std::string{kit::tokenOf(sound.role)}}},
                                         {"name", Value{sound.sample.name}},
                                         {"digest", Value{sound.sample.blob.digest}}}));
    out.provenance = Value::object({{"porte", Value{std::string{"beat"}}},
                                    {"seed", Value{static_cast<std::int64_t>(request.seed)}},
                                    {"plan", plan.toValue()},
                                    {"kit", Value::array(std::move(kitSaid))}});
    return out;
}

std::unique_ptr<Command> lyricsOn(const Plan& plan, ClipId clip, std::vector<Note> notes)
{
    std::vector<std::string> syllables;
    for (const auto& line : plan.lyrics)
        for (auto& syllable : lyrics::split(line))
            if (syllable.size() <= Note::longestLyric)
                syllables.push_back(std::move(syllable));
    if (syllables.empty() || notes.empty())
        return nullptr;
    std::stable_sort(notes.begin(),
                     notes.end(),
                     [](const Note& a, const Note& b) {
                         return a.startBeats != b.startBeats ? a.startBeats < b.startBeats
                                                             : a.pitch < b.pitch;
                     });
    std::vector<SetNoteLyrics::Lyric> laid;
    for (std::size_t index = 0; index < notes.size(); ++index)
        laid.emplace_back(notes[index].id, index < syllables.size() ? syllables[index] : std::string{"-"});
    return std::make_unique<SetNoteLyrics>(clip, std::move(laid));
}

} // namespace daw::domain::beat
