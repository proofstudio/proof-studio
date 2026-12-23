// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/domain/copilot/SongReading.h"

#include "daw/domain/Numbers.h"
#include "daw/domain/Tr.h"
#include "daw/domain/generation/Continuation.h"
#include "daw/domain/generation/Harmony.h"
#include "daw/domain/kit/Choice.h"
#include "daw/domain/midi/Midi.h"
#include "daw/domain/mix/Decision.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <set>
#include <sstream>

namespace daw::domain::copilot
{
namespace
{

double rounded(double value)
{
    return std::round(value * 10.0) / 10.0;
}

// Most of its notes out, a channel plays in another key, or is a drum named « Piste 3 », or a sample tuned
// elsewhere: wrong notes are a few, never most (the bench). Not said to the copilot either (the
// raw count made it say « 240 notes hors tonalité »).
bool mostOutOfKey(const ChannelReading& channel)
{
    return channel.notes > 0 &&
           static_cast<double>(channel.outOfKey) / static_cast<double>(channel.notes) > outOfKeyMostShare;
}

bool isDrum(MixRole role)
{
    return role == MixRole::kick || role == MixRole::snare || role == MixRole::hats ||
           role == MixRole::percussion;
}

// The part of a song a role plays, as a person names it.
std::string partOf(MixRole role)
{
    if (isDrum(role))
        return tr("batterie");
    switch (role)
    {
    case MixRole::bass:
        return tr("basse");
    case MixRole::chords:
        return tr("accords");
    case MixRole::melody:
    case MixRole::vocal:
        return tr("mélodie");
    default:
        return {};
    }
}

// Seconds from the start of the song to `beats`, through every tempo point.
double secondsAt(const ProjectState& state, double beats)
{
    const auto& points = state.tempoPoints();
    double seconds = 0.0;
    for (std::size_t index = 0; index < points.size(); ++index)
    {
        const auto from = points[index].startBeats;
        if (from >= beats)
            break;
        const auto to = index + 1 < points.size() ? std::min(points[index + 1].startBeats, beats) : beats;
        seconds += (to - from) * 60.0 / points[index].beatsPerMinute;
    }
    return seconds;
}

// What makes two patterns the same music, whatever their names: their rows, note for note.
std::string contentOf(const Pattern& pattern)
{
    std::ostringstream out;
    out << pattern.lengthBeats << '|';
    std::vector<const Clip*> rows;
    for (const auto& clip : pattern.clips)
        rows.push_back(&clip);
    std::sort(rows.begin(),
              rows.end(),
              [](const Clip* left, const Clip* right)
              { return left->trackId.toString() < right->trackId.toString(); });
    for (const auto* clip : rows)
    {
        out << clip->trackId.toString() << ':';
        auto notes = clip->notes;
        std::sort(notes.begin(),
                  notes.end(),
                  [](const Note& left, const Note& right)
                  {
                      return left.startBeats != right.startBeats ? left.startBeats < right.startBeats
                                                                 : left.pitch < right.pitch;
                  });
        for (const auto& note : notes)
            out << note.pitch << '@' << std::lround(note.startBeats * 96.0) << '/'
                << std::lround(note.lengthBeats * 96.0) << '/' << note.velocity << ',';
        out << ';';
    }
    return out.str();
}

struct Played
{
    double beats{0.0};
    int pitch{0};
};

// « A B C B D C A »: the letters, a run of one letter said once.
std::vector<char> formOf(const std::vector<char>& labels)
{
    std::vector<char> form;
    for (const auto label : labels)
        if (form.empty() || form.back() != label)
            form.push_back(label);
    return form;
}

// A part heard once, neither first nor last, in a form of four parts or more.
std::optional<char> bridgeOf(const std::vector<char>& form)
{
    if (form.size() < 4)
        return std::nullopt;
    for (std::size_t index = 1; index + 1 < form.size(); ++index)
        if (std::count(form.begin(), form.end(), form[index]) == 1)
            return form[index];
    return std::nullopt;
}

std::string spaced(const std::vector<char>& form)
{
    std::string out;
    for (const auto label : form)
    {
        if (!out.empty())
            out += ' ';
        out += label;
    }
    return out;
}

std::string listed(const std::vector<std::string>& words)
{
    std::string out;
    for (std::size_t index = 0; index < words.size(); ++index)
    {
        if (index > 0)
            out += index + 1 == words.size() ? tr(" et ") : ", ";
        out += words[index];
    }
    return out;
}

std::string barsWord(int bars)
{
    return tr("{1}{1<2| mesure| mesures}", bars);
}

std::optional<double> loudnessOver(const mix::StreamMeasure& measure, double fromSeconds, double toSeconds)
{
    const auto first = static_cast<std::size_t>(std::max(0.0, std::floor(fromSeconds / mix::hopSeconds)));
    const auto last =
        std::min(measure.hopWeighted.size(),
                 static_cast<std::size_t>(std::max(0.0, std::ceil(toSeconds / mix::hopSeconds))));
    if (first >= last)
        return std::nullopt;
    double sum = 0.0;
    for (auto hop = first; hop < last; ++hop)
        sum += measure.hopWeighted[hop];
    const auto mean = sum / static_cast<double>(last - first);
    return mean > 1e-12 ? -0.691 + 10.0 * std::log10(mean) : mix::silenceDb;
}

} // namespace

SongReading readSong(const ProjectState& state, const std::vector<TrackId>& unkept, const SongSound* sound)
{
    SongReading reading;
    reading.bpm = state.tempoAt(0.0);
    reading.beatsPerBar = state.beatsPerBar();
    const auto barBeats = reading.beatsPerBar;
    const auto left = [&unkept](TrackId id)
    { return std::find(unkept.begin(), unkept.end(), id) != unkept.end(); };

    // Every note as the song plays it, per channel; and what covers each bar.
    std::map<TrackId, std::vector<Played>> played;
    double end = 0.0;
    struct Block
    {
        const Pattern* pattern;
        double from;
        double to;
        double offset; // where in the pattern it starts: a block cut in two is two parts, not a repeat
    };
    std::vector<Block> blocks;
    for (const auto& placement : state.arrangement())
    {
        const auto* pattern = state.findPattern(placement.patternId);
        if (pattern == nullptr || !state.lanePlays(placement.laneId)) // a silenced line is not the song
            continue;
        const auto length = placement.lengthBeats.value_or(pattern->lengthBeats - placement.offsetBeats);
        if (length <= 0.0)
            continue;
        blocks.push_back(
            {pattern, placement.startBeats, placement.startBeats + length, placement.offsetBeats});
        end = std::max(end, placement.startBeats + length);
        for (const auto& clip : pattern->clips)
        {
            if (left(clip.trackId))
                continue;
            for (const auto& note : midi::playedNotes(
                     clip.notes, placement.offsetBeats, length, pattern->lengthBeats, placement.repeats))
                played[clip.trackId].push_back({placement.startBeats + note.startBeats, note.pitch});
        }
    }
    std::set<TrackId> withAudio;
    for (const auto& clip : state.audioClips())
    {
        if (left(clip.trackId) || !state.lanePlays(clip.laneId))
            continue;
        withAudio.insert(clip.trackId);
        const auto bpm = state.tempoAt(clip.startBeats);
        end = std::max(end, clip.startBeats + clip.sample.playedSeconds(bpm) * bpm / 60.0);
    }
    reading.bars = static_cast<int>(std::ceil(end / barBeats - 1e-9));
    reading.seconds = rounded(secondsAt(state, end));
    reading.key = generation::keyOfSong(state, unkept);

    // The channels.
    for (const auto& track : state.tracks())
    {
        if (left(track.id))
            continue;
        ChannelReading channel;
        channel.id = track.id;
        channel.name = track.name;
        channel.muted = track.muted;
        channel.audio = withAudio.count(track.id) > 0;
        const mix::StreamMeasure* measure = nullptr;
        if (sound != nullptr)
            if (const auto found = sound->tracks.find(track.id.toString()); found != sound->tracks.end())
                measure = &found->second;
        const auto role = mix::guessRole(state, track.id, measure);
        channel.role = role.role;
        channel.roleKnown = role.known;
        channel.because = role.because;
        const auto& notes = played[track.id];
        // A role only the notes give is a guess: it never makes « missing » say what the song lacks. A drum
        // among them is read as the mix reads it (tidy::classify).
        if (role.fromNotes)
        {
            channel.roleKnown = false;
            channel.because += tr(", pas sûr");
        }
        channel.notes = static_cast<int>(notes.size());
        if (!notes.empty())
        {
            const auto range =
                std::minmax_element(notes.begin(),
                                    notes.end(),
                                    [](const Played& a, const Played& b) { return a.pitch < b.pitch; });
            channel.lowest = range.first->pitch;
            channel.highest = range.second->pitch;
        }
        if (reading.key.has_value() && !isDrum(channel.role))
        {
            std::set<int> classes;
            std::set<int> bars;
            for (const auto& note : notes)
            {
                if (generation::inScale(note.pitch, *reading.key))
                    continue;
                ++channel.outOfKey;
                classes.insert(((note.pitch % 12) + 12) % 12);
                bars.insert(static_cast<int>(std::floor(note.beats / barBeats)) + 1);
            }
            channel.outOfKeyClasses.assign(classes.begin(), classes.end());
            for (const auto bar : bars)
                if (channel.outOfKeyBars.size() < 6)
                    channel.outOfKeyBars.push_back(bar);
        }
        if (measure != nullptr)
        {
            auto gain = track.volumeDb;
            if (state.isBus(track.output))
                if (const auto* insert = state.findStrip(track.output); insert != nullptr)
                    gain += insert->volumeDb;
            const auto heard = mix::gained(*measure, gain);
            if (heard.integratedLufs > mix::silenceDb)
                channel.heardLufs = rounded(heard.integratedLufs);
            if (heard.truePeakDb > mix::silenceDb)
                channel.peakDb = rounded(heard.truePeakDb);
        }
        reading.channels.push_back(std::move(channel));
    }

    // What is missing, said only when every channel that plays has a role known.
    bool allKnown = true;
    std::set<std::string> parts;
    for (const auto& channel : reading.channels)
    {
        const bool plays = channel.notes > 0 || withAudio.count(channel.id) > 0;
        if (!plays)
            continue;
        allKnown = allKnown && channel.roleKnown;
        if (const auto part = partOf(channel.role); !part.empty())
            parts.insert(part);
    }
    if (allKnown && reading.bars > 0)
        for (const std::string part : {tr("batterie"), tr("basse"), tr("accords"), tr("mélodie")})
            if (parts.count(part) == 0)
                reading.missing.emplace_back(part);

    // The sections: cut where the patterns that play change, or where the channels that play change for
    // more than a bar (one long pattern whose parts come in one after the other).
    const auto bars = static_cast<std::size_t>(std::max(0, reading.bars));
    std::vector<std::set<std::string>> patternsIn(bars);
    std::vector<std::set<TrackId>> channelsIn(bars);
    std::vector<std::set<TrackId>> audioIn(bars);
    std::map<const Pattern*, std::string> contents;
    for (const auto& block : blocks)
    {
        for (std::size_t bar = 0; bar < bars; ++bar)
        {
            const auto from = static_cast<double>(bar) * barBeats;
            if (block.from < from + barBeats - 1e-9 && block.to > from + 1e-9)
                patternsIn[bar].insert(block.pattern->id.toString());
        }
        if (contents.count(block.pattern) == 0)
            contents[block.pattern] = contentOf(*block.pattern);
    }
    for (const auto& [track, notes] : played)
        for (const auto& note : notes)
            if (const auto bar = static_cast<std::size_t>(std::max(0.0, std::floor(note.beats / barBeats)));
                bar < bars)
                channelsIn[bar].insert(track);
    for (const auto& track : withAudio)
        for (const auto& clip : state.audioClips())
            if (clip.trackId == track && state.lanePlays(clip.laneId))
            {
                const auto bpm = state.tempoAt(clip.startBeats);
                const auto to = clip.startBeats + clip.sample.playedSeconds(bpm) * bpm / 60.0;
                for (std::size_t bar = 0; bar < bars; ++bar)
                    if (clip.startBeats < static_cast<double>(bar + 1) * barBeats &&
                        to > static_cast<double>(bar) * barBeats)
                    {
                        channelsIn[bar].insert(track);
                        audioIn[bar].insert(track);
                    }
            }
    // A bar alone that differs from both its neighbours, which agree, is a fill, not a section.
    for (std::size_t bar = 1; bar + 1 < bars; ++bar)
        if (channelsIn[bar] != channelsIn[bar - 1] && channelsIn[bar - 1] == channelsIn[bar + 1] &&
            patternsIn[bar] == patternsIn[bar - 1])
            channelsIn[bar] = channelsIn[bar - 1];

    std::map<std::string, char> letters;
    const auto patternById = [&state](const std::string& id) -> const Pattern*
    {
        for (const auto& pattern : state.patterns())
            if (pattern.id.toString() == id)
                return &pattern;
        return nullptr;
    };
    for (std::size_t bar = 0; bar < bars;)
    {
        auto last = bar;
        while (last + 1 < bars && patternsIn[last + 1] == patternsIn[bar] &&
               channelsIn[last + 1] == channelsIn[bar])
            ++last;
        SectionReading section;
        section.fromBar = static_cast<int>(bar) + 1;
        section.toBar = static_cast<int>(last) + 1;
        std::vector<std::string> keyParts;
        for (const auto& id : patternsIn[bar])
            if (const auto* pattern = patternById(id); pattern != nullptr)
            {
                section.patterns.push_back(pattern->name);
                keyParts.push_back(contents[pattern]);
            }
        std::sort(keyParts.begin(), keyParts.end());
        std::string key;
        for (const auto& part : keyParts)
            key += part + '#';
        for (const auto& track : channelsIn[bar])
            key += track.toString() + ',';
        if (letters.count(key) == 0)
        {
            // A to Z, then a to z: two sections that share a letter are the same music (remarksOf).
            const auto rank = std::min<std::size_t>(letters.size(), 51);
            letters[key] = static_cast<char>(rank < 26 ? 'A' + rank : 'a' + (rank - 26));
        }
        section.label = letters[key];
        for (const auto& channel : reading.channels)
            if (channelsIn[bar].count(channel.id) > 0)
            {
                section.playing.push_back(channel.id);
                // A channel with notes too keeps its place in the section: its clip may start later in it.
                for (auto at = bar; at <= last; ++at)
                    if (audioIn[at].count(channel.id) > 0)
                    {
                        section.audio.push_back(channel.id);
                        break;
                    }
            }
        const auto from = static_cast<double>(bar) * barBeats;
        const auto to = static_cast<double>(last + 1) * barBeats;
        // How many times the most laid part of its patterns starts in it: two long patterns side by side are
        // not a loop, nor a long one cut in two.
        std::map<std::pair<const Pattern*, double>, int> starts;
        for (const auto& block : blocks)
            if (block.from >= from - 1e-9 && block.from < to - 1e-9)
                section.laid = std::max(section.laid, ++starts[{block.pattern, block.offset}]);
        for (const auto& [track, notes] : played)
        {
            const auto count =
                std::count_if(notes.begin(),
                              notes.end(),
                              [&](const Played& note) { return note.beats >= from && note.beats < to; });
            if (count > 0)
                section.notesPerBar[track] =
                    rounded(static_cast<double>(count) / static_cast<double>(last - bar + 1));
        }
        if (sound != nullptr)
            if (const auto level = loudnessOver(sound->master, secondsAt(state, from), secondsAt(state, to));
                level)
                section.loudnessLufs = rounded(*level);
        reading.sections.push_back(std::move(section));
        bar = last + 1;
    }
    std::vector<char> labels;
    for (const auto& section : reading.sections)
        labels.push_back(section.label);
    reading.bridge = bridgeOf(formOf(labels));

    // The sound.
    if (sound != nullptr)
    {
        reading.sound = true;
        reading.loudnessLufs = rounded(sound->master.integratedLufs);
        reading.truePeakDb = rounded(sound->master.truePeakDb);
        std::vector<mix::StreamMeasure> heard;
        std::vector<TrackId> who;
        const ChannelReading* kick = nullptr;
        const ChannelReading* bass = nullptr;
        std::vector<mix::StreamMeasure> kickBass(2);
        for (const auto& channel : reading.channels)
        {
            const auto found = sound->tracks.find(channel.id.toString());
            if (found == sound->tracks.end() || channel.muted || !channel.heardLufs.has_value())
                continue;
            const auto* track = state.findTrack(channel.id);
            auto gain = track->volumeDb;
            if (state.isBus(track->output))
                if (const auto* insert = state.findStrip(track->output); insert != nullptr)
                    gain += insert->volumeDb;
            heard.push_back(mix::gained(found->second, gain));
            who.push_back(channel.id);
            if (channel.role == MixRole::kick && kick == nullptr)
            {
                kick = &channel;
                kickBass[0] = heard.back();
            }
            if (channel.role == MixRole::bass && bass == nullptr)
            {
                bass = &channel;
                kickBass[1] = heard.back();
            }
        }
        for (const auto& overlap : mix::overlaps(heard))
        {
            if (overlap.share < overlapWorthNaming || reading.overlaps.size() >= 4)
                continue;
            reading.overlaps.push_back({who[overlap.first],
                                        who[overlap.second],
                                        mix::bandName(overlap.band),
                                        rounded(overlap.share)});
        }
        if (kick != nullptr && bass != nullptr)
            if (const auto margin = mix::hitMarginDb(kickBass[0], kickBass[1], mix::kickBand(kickBass[0]));
                margin)
                reading.kickOverBassDb = rounded(*margin);
    }

    // The reference that counts most.
    const auto& references = state.direction().references;
    if (!references.empty())
    {
        const auto chosen =
            std::max_element(references.begin(),
                             references.end(),
                             [](const auto& a, const auto& b) { return a.weight < b.weight; });
        const auto& read = chosen->reading;
        ReferenceReading reference;
        reference.name = read.name;
        reference.bpm = read.bpm;
        reference.key = read.key;
        std::vector<char> theirs;
        for (const auto& section : read.sections)
            theirs.push_back(section.label);
        reference.form = spaced(formOf(theirs));
        reference.bridge = bridgeOf(formOf(theirs));
        if (read.loudnessLufs > mix::silenceDb)
            reference.loudnessLufs = rounded(read.loudnessLufs);
        reading.reference = std::move(reference);
    }
    return reading;
}

Value SongReading::toValue() const
{
    const auto nameOf = [this](TrackId id)
    {
        for (const auto& channel : channels)
            if (channel.id == id)
                return channel.name;
        return id.toString();
    };

    Value::Array channelValues;
    for (const auto& channel : channels)
    {
        Value::Object members{{"id", Value{channel.id.toString()}},
                              {"name", Value{channel.name}},
                              {"role", Value{mix::roleLabel(channel.role)}},
                              {"roleKnown", Value{channel.roleKnown}},
                              {"because", Value{channel.because}},
                              {"notes", Value{static_cast<std::int64_t>(channel.notes)}}};
        if (channel.muted)
            members.emplace_back("muted", Value{true});
        if (channel.audio)
            members.emplace_back("audio", Value{true});
        if (channel.notes > 0)
        {
            members.emplace_back("lowest", Value{static_cast<std::int64_t>(channel.lowest)});
            members.emplace_back("highest", Value{static_cast<std::int64_t>(channel.highest)});
        }
        if (channel.outOfKey > 0 && !mostOutOfKey(channel))
        {
            Value::Array names;
            for (const auto pitchClass : channel.outOfKeyClasses)
                names.emplace_back(Value{kit::noteName(pitchClass)});
            Value::Array where;
            for (const auto bar : channel.outOfKeyBars)
                where.emplace_back(Value{static_cast<std::int64_t>(bar)});
            members.emplace_back("outOfKey",
                                 Value::object({{"count", Value{static_cast<std::int64_t>(channel.outOfKey)}},
                                                {"notes", Value::array(std::move(names))},
                                                {"bars", Value::array(std::move(where))}}));
        }
        if (channel.heardLufs)
            members.emplace_back("heardLufs", Value{*channel.heardLufs});
        if (channel.peakDb)
            members.emplace_back("peakDb", Value{*channel.peakDb});
        channelValues.push_back(Value::object(std::move(members)));
    }

    Value::Array sectionValues;
    for (const auto& section : sections)
    {
        Value::Array patternNames;
        for (const auto& name : section.patterns)
            patternNames.emplace_back(Value{name});
        Value::Array who;
        for (const auto& id : section.playing)
            who.emplace_back(Value{nameOf(id)});
        Value::Object density;
        for (const auto& [id, perBar] : section.notesPerBar)
            density.emplace_back(nameOf(id), Value{perBar});
        Value::Object members{
            {"bars", Value{std::to_string(section.fromBar) + "-" + std::to_string(section.toBar)}},
            {"label", Value{std::string(1, section.label)}},
            {"patterns", Value::array(std::move(patternNames))},
            {"playing", Value::array(std::move(who))},
            {"notesPerBar", Value::object(std::move(density))}};
        if (!section.audio.empty())
        {
            Value::Array heard;
            for (const auto& id : section.audio)
                heard.emplace_back(Value{nameOf(id)});
            members.emplace_back("audio", Value::array(std::move(heard)));
        }
        if (section.loudnessLufs)
            members.emplace_back("loudnessLufs", Value{*section.loudnessLufs});
        sectionValues.push_back(Value::object(std::move(members)));
    }

    std::vector<char> labels;
    for (const auto& section : sections)
        labels.push_back(section.label);
    Value::Array missingValues;
    for (const auto& part : missing)
        missingValues.emplace_back(Value{part});

    Value::Object members{{"bpm", Value{rounded(bpm)}},
                          {"bars", Value{static_cast<std::int64_t>(bars)}},
                          {"seconds", Value{seconds}},
                          {"key", key ? Value{generation::describe(*key)} : Value{}},
                          {"form", Value{spaced(formOf(labels))}},
                          {"channels", Value::array(std::move(channelValues))},
                          {"sections", Value::array(std::move(sectionValues))},
                          {"missing", Value::array(std::move(missingValues))}};
    if (bridge)
        members.emplace_back("bridge", Value{std::string(1, *bridge)});

    Value::Object soundMembers{{"measured", Value{sound}}};
    if (sound)
    {
        if (loudnessLufs)
            soundMembers.emplace_back("loudnessLufs", Value{*loudnessLufs});
        if (truePeakDb)
            soundMembers.emplace_back("truePeakDb", Value{*truePeakDb});
        Value::Array overlapValues;
        for (const auto& overlap : overlaps)
            overlapValues.push_back(Value::object(
                {{"between", Value::array({Value{nameOf(overlap.first)}, Value{nameOf(overlap.second)}})},
                 {"band", Value{overlap.band}},
                 {"share", Value{overlap.share}}}));
        soundMembers.emplace_back("overlaps", Value::array(std::move(overlapValues)));
        if (kickOverBassDb)
            soundMembers.emplace_back("kickOverBassDb", Value{*kickOverBassDb});
    }
    members.emplace_back("sound", Value::object(std::move(soundMembers)));

    if (reference)
    {
        Value::Object referenceMembers{{"name", Value{reference->name}}, {"form", Value{reference->form}}};
        if (reference->bpm)
            referenceMembers.emplace_back("bpm", Value{rounded(*reference->bpm)});
        if (reference->key)
            referenceMembers.emplace_back("key", Value{generation::describe(*reference->key)});
        if (reference->loudnessLufs)
            referenceMembers.emplace_back("loudnessLufs", Value{*reference->loudnessLufs});
        if (reference->bridge)
            referenceMembers.emplace_back("bridge", Value{std::string(1, *reference->bridge)});
        members.emplace_back("reference", Value::object(std::move(referenceMembers)));
    }

    Value::Array found;
    for (const auto& remark : remarksOf(*this))
        found.emplace_back(Value{remark.sentence});
    members.emplace_back("findings", Value::array(std::move(found)));
    return Value::object(std::move(members));
}

std::string SongReading::summary() const
{
    std::vector<char> labels;
    for (const auto& section : sections)
        labels.push_back(section.label);
    auto out = barsWord(bars);
    if (key)
        out += ", " + generation::inSentence(*key);
    if (!labels.empty())
        out += ", " + spaced(formOf(labels));
    if (sound && loudnessLufs && truePeakDb)
        out += tr(", {1} LUFS, crête {2} dBTP", written(*loudnessLufs), written(*truePeakDb));
    else
        out += tr(", le son pas encore mesuré");
    return out;
}

std::vector<Remark> remarksOf(const SongReading& reading)
{
    std::vector<Remark> remarks;
    if (reading.bars < remarkLeastBars)
        return remarks;
    const auto present = [&reading](const std::string& part)
    { return std::find(reading.missing.begin(), reading.missing.end(), part) == reading.missing.end(); };
    const auto presentParts = [&present]
    {
        static const std::array<std::pair<const char*, const char*>, 4> parts{
            {{trKey("batterie"), trKey("une batterie")},
             {trKey("basse"), trKey("une basse")},
             {trKey("accords"), trKey("des accords")},
             {trKey("mélodie"), trKey("une mélodie")}}};
        std::vector<std::string> said;
        for (const auto& [part, words] : parts)
            if (present(tr(part)))
                said.emplace_back(tr(words));
        return listed(said);
    };

    if (!reading.missing.empty())
    {
        if (!present(tr("basse")) && present(tr("batterie")))
            remarks.push_back({"sans-basse",
                               tr(present(tr("accords"))
                                      ? "Ton morceau n'a pas de basse : {1} sur {2}, rien sous les accords."
                                      : "Ton morceau n'a pas de basse : {1} sur {2}.",
                                  presentParts(),
                                  barsWord(reading.bars))});
        if (!present(tr("mélodie")) && present(tr("accords")))
            remarks.push_back({"sans-melodie",
                               tr("Ton morceau n'a pas de mélodie : {1} sur {2}, rien au-dessus.",
                                  presentParts(),
                                  barsWord(reading.bars))});
    }

    // The same music a long time, laid again and again.
    for (std::size_t first = 0; first < reading.sections.size();)
    {
        auto last = first;
        while (last + 1 < reading.sections.size() &&
               reading.sections[last + 1].label == reading.sections[first].label)
            ++last;
        const auto& opening = reading.sections[first];
        const auto runBars = reading.sections[last].toBar - opening.fromBar + 1;
        int laid = 0;
        bool audio = false;
        for (auto index = first; index <= last; ++index)
        {
            laid += reading.sections[index].laid;
            audio = audio || !reading.sections[index].audio.empty();
        }
        // A block laid once does not repeat: one long pattern whose parts change is not a loop. Nor is a loop
        // under an audio clip, whose content is not read (a voice changes over it).
        if (runBars >= sameContentBars && laid >= 2 && !audio && !opening.playing.empty())
        {
            const std::string span = tr("de la mesure {1} à la mesure {2}, {3} sans changement.",
                                        opening.fromBar,
                                        reading.sections[last].toBar,
                                        barsWord(runBars));
            const auto quoted = [](const std::vector<std::string>& names)
            {
                std::vector<std::string> out;
                for (const auto& name : names)
                    out.push_back(domain::quoted(name));
                return listed(out);
            };
            // Other patterns under the same notes: the chorus written as the verse again.
            const auto other = std::find_if(reading.sections.begin() + static_cast<std::ptrdiff_t>(first),
                                            reading.sections.begin() + static_cast<std::ptrdiff_t>(last) + 1,
                                            [&opening](const SectionReading& section)
                                            { return section.patterns != opening.patterns; });
            if (other != reading.sections.begin() + static_cast<std::ptrdiff_t>(last) + 1)
                remarks.push_back({"meme-contenu",
                                   tr("{1} rejoue {2} note pour note : {3}",
                                      quoted(other->patterns),
                                      quoted(opening.patterns),
                                      span)});
            else
                remarks.push_back(
                    {"meme-contenu",
                     tr("Ton morceau répète la même chose ({1}) {2}", quoted(opening.patterns), span)});
            break;
        }
        first = last + 1;
    }

    for (const auto& channel : reading.channels)
    {
        if (channel.notes == 0 || channel.outOfKey < outOfKeyLeast || !reading.key.has_value())
            continue;
        const auto share = static_cast<double>(channel.outOfKey) / static_cast<double>(channel.notes);
        if (share < outOfKeyShare || mostOutOfKey(channel))
            continue;
        std::vector<std::string> names;
        for (const auto pitchClass : channel.outOfKeyClasses)
            names.emplace_back(kit::noteName(pitchClass));
        std::vector<std::string> where;
        for (const auto bar : channel.outOfKeyBars)
            where.push_back(std::to_string(bar));
        remarks.push_back({"hors-tonalite:" + channel.id.toString(),
                           tr("« {1} » joue des {2} hors de {3} ({4} notes sur {5}), mesures {6}.",
                              channel.name,
                              listed(names),
                              generation::inSentence(*reading.key),
                              channel.outOfKey,
                              channel.notes,
                              listed(where))});
    }

    if (reading.sound)
    {
        for (const auto& melody : reading.channels)
        {
            if (melody.role != MixRole::melody || !melody.roleKnown || !melody.heardLufs || melody.muted)
                continue;
            for (const auto& chords : reading.channels)
            {
                if (chords.role != MixRole::chords || !chords.heardLufs || chords.muted || chords.notes == 0)
                    continue;
                const auto under = *chords.heardLufs - *melody.heardLufs;
                const bool sameRegister = melody.lowest <= chords.highest && chords.lowest <= melody.highest;
                if (under >= hiddenUnderDb && sameRegister)
                {
                    remarks.push_back({"melodie-cachee:" + melody.id.toString(),
                                       tr("Ta mélodie « {1} » est {2} dB sous tes accords « {3} », dans leur "
                                          "registre : ils la couvrent.",
                                          melody.name,
                                          written(under),
                                          chords.name)});
                    break;
                }
            }
        }
        if (reading.truePeakDb && *reading.truePeakDb > clippingPeakDb)
            remarks.push_back({"crete",
                               tr("Le master dépasse 0 dB : sa crête est à +{1} dBTP, il sature.",
                                  written(*reading.truePeakDb))});
    }

    if (reading.reference && reading.reference->bridge && !reading.bridge)
        remarks.push_back(
            {"pont",
             tr("Ta référence « {1} » a un pont (sa partie {2}, entendue une fois) ; ton morceau n'en a pas.",
                reading.reference->name,
                std::string(1, *reading.reference->bridge))});
    return remarks;
}

std::string chosenSentence(const std::vector<Remark>& remarks, const std::string& id)
{
    const auto chosen =
        std::find_if(remarks.begin(), remarks.end(), [&id](const Remark& remark) { return remark.id == id; });
    return chosen != remarks.end() ? chosen->sentence : std::string{};
}

} // namespace daw::domain::copilot
