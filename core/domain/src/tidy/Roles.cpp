// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/domain/tidy/Roles.h"

#include "daw/domain/Tr.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstddef>
#include <map>
#include <optional>
#include <set>
#include <tuple>
#include <utility>

namespace daw::domain::tidy
{
namespace
{

// Lower case, and split on anything that is not a letter or a digit: « Sub
// Bass 02 » is sub, bass, 02. Bytes above ASCII are kept as letters, so
// « Mélodie » stays one word.
[[nodiscard]] std::vector<std::string> wordsOf(std::string_view text)
{
    std::vector<std::string> words;
    std::string current;
    for (const auto c : text)
    {
        const auto byte = static_cast<unsigned char>(c);
        if (std::isalnum(byte) != 0 || byte >= 0x80)
        {
            current.push_back(static_cast<char>(std::tolower(byte)));
        }
        else if (!current.empty())
        {
            words.push_back(current);
            current.clear();
        }
    }
    if (!current.empty())
        words.push_back(current);
    return words;
}

struct Keyword
{
    std::string_view word;
    Family family;
};

// Drum words first: « bass drum » is a kick before it is a bass. Short words
// must match a whole word; four letters and more may start one or sit inside
// one (« hihat », « basses », « kick01 »).
// The French words are the names Proof gives its own channels (« Caisse claire »,
// « Charley », base::prepare): unread, the mix guessed them from their sound.
constexpr std::array<Keyword, 71> keywords{{
    {"kick", Family::kick},
    {"kik", Family::kick},
    {"bd", Family::kick},
    {"bassdrum", Family::kick},
    {"grossecaisse", Family::kick},
    {"snare", Family::snare},
    {"snr", Family::snare},
    {"sd", Family::snare},
    {"rim", Family::snare},
    {"caisse", Family::snare},
    {"clap", Family::clap},
    {"clp", Family::clap},
    {"hihat", Family::hat},
    {"hat", Family::hat},
    {"hh", Family::hat},
    {"charley", Family::hat},
    {"charleston", Family::hat},
    {"cymbal", Family::hat},
    {"ride", Family::hat},
    {"crash", Family::hat},
    {"perc", Family::percussion},
    {"tom", Family::percussion},
    {"shaker", Family::percussion},
    {"conga", Family::percussion},
    {"bongo", Family::percussion},
    {"cowbell", Family::percussion},
    {"tamb", Family::percussion},
    {"drum", Family::percussion},
    {"batterie", Family::percussion},
    {"kit", Family::percussion},
    {"808", Family::bass},
    {"bass", Family::bass},
    {"basse", Family::bass},
    {"sub", Family::bass},
    {"reese", Family::bass},
    {"chord", Family::chords},
    {"accord", Family::chords},
    {"keys", Family::chords},
    {"piano", Family::chords},
    {"rhodes", Family::chords},
    {"organ", Family::chords},
    {"orgue", Family::chords},
    {"stab", Family::chords},
    {"pad", Family::pad},
    {"nappe", Family::pad},
    {"string", Family::pad},
    {"cordes", Family::pad},
    {"atmo", Family::pad},
    {"ambient", Family::pad},
    {"lead", Family::melody},
    {"melod", Family::melody},
    {"mélod", Family::melody},
    {"pluck", Family::melody},
    {"bell", Family::melody},
    {"flute", Family::melody},
    {"arp", Family::melody},
    {"guitar", Family::melody},
    {"guitare", Family::melody},
    {"sax", Family::melody},
    {"topline", Family::melody},
    {"fx", Family::fx},
    {"sfx", Family::fx},
    {"riser", Family::fx},
    {"impact", Family::fx},
    {"sweep", Family::fx},
    {"noise", Family::fx},
    {"whoosh", Family::fx},
    {"vox", Family::vocal},
    {"vocal", Family::vocal},
    {"voix", Family::vocal},
    {"voice", Family::vocal},
}};

[[nodiscard]] bool matches(const std::string& token, std::string_view keyword)
{
    if (token == keyword)
        return true;
    if (keyword.size() < 3)
        return false;
    if (token.rfind(keyword, 0) == 0)
        return true;
    return keyword.size() >= 4 && token.find(keyword) != std::string::npos;
}

[[nodiscard]] Guess fromName(std::string_view name, Evidence evidence, double confidence)
{
    // Keywords outside, words inside: the order of the list decides, so a
    // drum word wins over the bass it contains. The words run together are
    // tried too, for « Bass Drum ».
    auto words = wordsOf(name);
    if (words.size() > 1)
    {
        std::string joined;
        for (const auto& word : words)
            joined += word;
        words.push_back(joined);
    }

    for (const auto& keyword : keywords)
    {
        for (const auto& token : words)
        {
            if (matches(token, keyword.word))
                return Guess{keyword.family, evidence, confidence, std::string{name}};
        }
    }
    return {};
}

[[nodiscard]] int polyphony(const std::vector<Note>& notes)
{
    // At each start, the notes begun less the notes ended: sorted, since the key reads every unnamed track's
    // notes at each change.
    std::vector<double> starts;
    std::vector<double> ends;
    for (const auto& note : notes)
    {
        starts.push_back(note.startBeats);
        ends.push_back(note.startBeats + note.lengthBeats);
    }
    std::sort(starts.begin(), starts.end());
    std::sort(ends.begin(), ends.end());

    std::ptrdiff_t most = 0;
    for (const auto at : starts)
        most = std::max(most,
                        (std::upper_bound(starts.begin(), starts.end(), at) - starts.begin()) -
                            (std::upper_bound(ends.begin(), ends.end(), at) - ends.begin()));
    return static_cast<int>(most);
}

// A drum played on a channel whose name says nothing (« Piste 1 »), read from its notes on the General MIDI
// keys, the ones a drum .mid, a transcription (transcription::Heard) and FL's FPC use: one key of the kick,
// one of the snare, the hats' keys, or a whole kit on one channel (two of these hitting together). A bass
// moves, a kit hits together; a bass held on one key of the kick or the snare (an 808 on C, a pedal on D) is
// what this cannot tell from a drum, so whatever it says stays a guess (without it, kick 36
// and snare 38 were read as basses; it lives here, so the mix and the rack read the drum the song's
// reading reads). The rows of every pattern, as every clue here, but a kit hits together within one pattern:
// piled, a bass on C in the verse and on D in the chorus at the same beats would hit together. The cymbals'
// keys (49 to 59) are a melody's too (E G A B, an E minor arpeggio): they count only beside a hat's key.
[[nodiscard]] std::optional<Family> drumOf(const std::vector<Note>& notes,
                                           const std::vector<std::size_t>& rows)
{
    enum Group
    {
        none,
        kick,
        snare,
        hats
    };
    const auto isHat = [](int pitch) { return pitch == 42 || pitch == 44 || pitch == 46; };
    const auto keyOf = [&isHat](int pitch)
    {
        if (pitch == 35 || pitch == 36)
            return kick;
        if (pitch >= 37 && pitch <= 40)
            return snare;
        // The hats and the cymbals: a crash hits with the kick and the hats.
        if (isHat(pitch) || pitch == 49 || pitch == 51 || pitch == 52 || pitch == 55 || pitch == 57 ||
            pitch == 59)
            return hats;
        return none;
    };
    const bool hatKey =
        std::any_of(notes.begin(), notes.end(), [&isHat](const Note& note) { return isHat(note.pitch); });
    const auto groupOf = [&keyOf, hatKey](int pitch)
    {
        const auto key = keyOf(pitch);
        return key == hats && !hatKey ? none : key;
    };
    constexpr int lowestDrumKey = 35;  // General MIDI's acoustic bass drum
    constexpr int highestDrumKey = 59; // General MIDI's ride cymbal 2
    constexpr double longestHitBeats = 1.0;
    // Together: within 25 ms at 120 BPM, past Humanize's 20 ms and a transcription's spread.
    constexpr double togetherBeats = 0.05;
    std::set<int> pitches;
    // The row, the beat, the note's group and whether it is on a drum's key at all.
    std::vector<std::tuple<std::size_t, double, Group, bool>> hits;
    for (std::size_t index = 0; index < notes.size(); ++index)
    {
        const auto& note = notes[index];
        // Held notes are not hits; a kit is short too (a low chord, 36-40-43 held, is no kit).
        if (note.pitch < lowestDrumKey || note.pitch > highestDrumKey ||
            note.lengthBeats > longestHitBeats + 1e-9)
            return std::nullopt;
        pitches.insert(note.pitch);
        const auto row =
            static_cast<std::size_t>(std::upper_bound(rows.begin(), rows.end(), index) - rows.begin());
        hits.emplace_back(row, note.startBeats, groupOf(note.pitch), keyOf(note.pitch) != none);
    }
    std::sort(hits.begin(), hits.end());
    bool kit = false;
    for (std::size_t first = 0; first < hits.size(); ++first)
    {
        const auto& [row, beat, group, drumKey] = hits[first];
        std::set<Group> groups;
        bool other = false;
        std::size_t last = first;
        for (; last < hits.size() && std::get<0>(hits[last]) == row &&
               std::get<1>(hits[last]) - beat <= togetherBeats;
             ++last)
        {
            other = other || !std::get<3>(hits[last]);
            if (std::get<2>(hits[last]) != none)
                groups.insert(std::get<2>(hits[last]));
        }
        // Three notes at once, one of them off the drum's keys: a chord stabbed low (36-40-43), not a kit.
        if (last - first >= 3 && other)
            return std::nullopt;
        kit = kit || groups.size() > 1;
    }
    if (kit)
        return Family::percussion;
    if (pitches.size() == 1 && groupOf(*pitches.begin()) == kick)
        return Family::kick;
    if (pitches.size() == 1 && groupOf(*pitches.begin()) == snare)
        return Family::snare;
    if (std::all_of(pitches.begin(), pitches.end(), [&groupOf](int pitch) { return groupOf(pitch) == hats; }))
        return Family::hat;
    return std::nullopt;
}

[[nodiscard]] Guess fromNotes(const std::vector<Note>& notes, const std::vector<std::size_t>& rows)
{
    if (notes.empty())
        return {};
    if (const auto drum = drumOf(notes, rows); drum.has_value())
        return Guess{*drum, Evidence::notes, 0.45, {}};

    std::vector<int> pitches;
    double length = 0.0;
    for (const auto& note : notes)
    {
        pitches.push_back(note.pitch);
        length += note.lengthBeats;
    }
    std::sort(pitches.begin(), pitches.end());
    const auto median = pitches[pitches.size() / 2];
    const auto meanLength = length / static_cast<double>(notes.size());

    // Chords sound together; held ones are a pad. Weaker than any name.
    if (polyphony(notes) >= 3)
        return Guess{meanLength >= 2.0 ? Family::pad : Family::chords, Evidence::notes, 0.45, {}};
    if (median < 48)
        return Guess{Family::bass, Evidence::notes, 0.4, {}};
    return Guess{Family::melody, Evidence::notes, 0.35, {}};
}

} // namespace

bool isDefaultName(std::string_view name)
{
    const auto words = wordsOf(name);
    if (words.empty())
        return true;
    if (words.size() > 2)
        return false;

    static constexpr std::array<std::string_view, 7> generic{
        "piste", "track", "canal", "channel", "insert", "ligne", "pattern"};
    const auto isGeneric =
        std::find(generic.begin(), generic.end(), std::string_view{words.front()}) != generic.end();
    const auto numbered =
        words.size() == 1 ||
        std::all_of(words.back().begin(),
                    words.back().end(),
                    [](char c) { return std::isdigit(static_cast<unsigned char>(c)) != 0; });
    return isGeneric && numbered;
}

Family familyOfName(std::string_view name)
{
    return fromName(name, Evidence::none, 0.0).family;
}

Guess classify(const Clues& clues)
{
    // The strongest witness speaks first: a name somebody chose, then what the
    // instrument or the sample calls itself, then the notes.
    if (!isDefaultName(clues.trackName))
    {
        if (auto guess = fromName(clues.trackName, Evidence::trackName, 0.9); guess.family != Family::unknown)
            return guess;
    }
    if (auto guess = fromName(clues.presetName, Evidence::presetName, 0.8); guess.family != Family::unknown)
        return guess;
    if (auto guess = fromName(clues.sampleName, Evidence::sampleName, 0.75); guess.family != Family::unknown)
        return guess;
    if (auto guess = fromName(clues.pluginName, Evidence::pluginName, 0.5); guess.family != Family::unknown)
        return guess;
    if (clues.sampleChannel)
        return Guess{Family::percussion, Evidence::sampleName, 0.3, clues.sampleName};
    return fromNotes(clues.notes, clues.rows);
}

Clues cluesOf(const ProjectState& state, TrackId track, const PresetNames& presets)
{
    Clues clues{};
    const auto* found = state.findTrack(track);
    if (found == nullptr)
        return clues;

    clues.trackName = found->name;
    if (presets)
        clues.presetName = presets(track);
    if (!found->plugins.empty())
        clues.pluginName = found->plugins.front().ref.name;
    if (found->sample.has_value())
    {
        clues.sampleChannel = true;
        clues.sampleName = found->sample->name;
    }
    for (const auto& pattern : state.patterns())
    {
        if (const auto* row = pattern.findClipForTrack(track); row != nullptr)
        {
            clues.rows.push_back(clues.notes.size());
            clues.notes.insert(clues.notes.end(), row->notes.begin(), row->notes.end());
        }
    }
    return clues;
}

Guess classifyTrack(const ProjectState& state, TrackId track, const PresetNames& presets)
{
    return classify(cluesOf(state, track, presets));
}

std::vector<TrackId> tracksOfLane(const ProjectState& state, LaneId lane)
{
    std::map<TrackId, std::size_t> notes;
    std::vector<TrackId> order;
    const auto count = [&](TrackId track, std::size_t amount)
    {
        if (notes.find(track) == notes.end())
            order.push_back(track);
        notes[track] += amount;
    };

    for (const auto& placement : state.arrangement())
    {
        if (placement.laneId != lane)
            continue;
        if (const auto* pattern = state.findPattern(placement.patternId); pattern != nullptr)
        {
            for (const auto& row : pattern->clips)
                count(row.trackId, row.notes.size());
        }
    }
    for (const auto& clip : state.audioClips())
    {
        if (clip.laneId == lane)
            count(clip.trackId, 1);
    }

    std::stable_sort(
        order.begin(), order.end(), [&notes](TrackId lhs, TrackId rhs) { return notes[lhs] > notes[rhs]; });
    return order;
}

Guess classifyLane(const ProjectState& state, LaneId lane, const PresetNames& presets)
{
    const auto* found = state.findLane(lane);
    if (found == nullptr)
        return {};

    if (!isDefaultName(found->name))
    {
        if (auto guess = fromName(found->name, Evidence::lineName, 0.95); guess.family != Family::unknown)
            return guess;
    }

    // Else the most confident reading of what it holds.
    Guess best{};
    for (const auto track : tracksOfLane(state, lane))
    {
        const auto guess = classifyTrack(state, track, presets);
        if (guess.confidence > best.confidence)
            best = guess;
    }
    for (const auto& clip : state.audioClips())
    {
        if (clip.laneId != lane)
            continue;
        if (auto guess = fromName(clip.sample.name, Evidence::sampleName, 0.75);
            guess.confidence > best.confidence)
            best = guess;
    }
    return best;
}

std::string suggestedName(Family family)
{
    switch (family)
    {
    case Family::kick:
        return tr("Kick");
    case Family::snare:
        return tr("Snare");
    case Family::clap:
        return tr("Clap");
    case Family::hat:
        return tr("Hi-hat");
    case Family::percussion:
        return tr("Percs");
    case Family::bass:
        return tr("Basse");
    case Family::chords:
        return tr("Accords");
    case Family::pad:
        return tr("Nappe");
    case Family::melody:
        return tr("Mélodie");
    case Family::fx:
        return tr("FX");
    case Family::vocal:
        return tr("Voix");
    case Family::unknown:
        break;
    }
    return {};
}

std::optional<generation::Role> generationRole(Family family)
{
    switch (family)
    {
    case Family::kick:
    case Family::snare:
    case Family::clap:
    case Family::hat:
    case Family::percussion:
        return generation::Role::rhythm;
    case Family::bass:
        return generation::Role::bass;
    case Family::chords:
    case Family::pad:
        return generation::Role::chords;
    case Family::melody:
        return generation::Role::melody;
    case Family::fx:
    case Family::vocal:
    case Family::unknown:
        break;
    }
    return std::nullopt;
}

std::string because(const Guess& guess)
{
    switch (guess.evidence)
    {
    case Evidence::lineName:
        return tr("d'après le nom de la ligne « {1} »", guess.clue);
    case Evidence::trackName:
        return tr("d'après le nom de la piste « {1} »", guess.clue);
    case Evidence::presetName:
        return tr("d'après le preset « {1} »", guess.clue);
    case Evidence::sampleName:
        return tr("d'après le sample « {1} »", guess.clue);
    case Evidence::pluginName:
        return tr("d'après le plugin « {1} »", guess.clue);
    case Evidence::notes:
        switch (guess.family)
        {
        case Family::kick:
            return tr("d'après ses notes, celles du kick en General MIDI");
        case Family::snare:
            return tr("d'après ses notes, celles de la caisse claire en General MIDI");
        case Family::hat:
            return tr("d'après ses notes, celles des charleys en General MIDI");
        case Family::percussion:
            return tr("d'après ses notes, celles d'une batterie en General MIDI");
        default:
            return tr("d'après ses notes");
        }
    case Evidence::none:
        break;
    }
    return {};
}

} // namespace daw::domain::tidy
