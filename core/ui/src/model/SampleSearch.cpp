// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/ui/model/SampleSearch.h"

#include "daw/domain/Tr.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <map>

namespace daw::ui
{
namespace
{

// How much each kind of meeting is worth. A family is worth less than a typo:
// "kcik" is certainly a kick, "club" is only probably what a person who typed
// "house" wants.
constexpr double sameWord = 1.0;
constexpr double prefixWord = 0.85;
constexpr double typoWord = 0.7;
constexpr double familyWord = 0.6;

// A word found in a folder rather than in the file name counts a little less:
// the folder speaks for every file in it, the name for one.
constexpr double folderWeight = 0.8;

// Under this length a prefix or a typo would match nearly anything: "h" is the
// start of "house" and of "hat".
constexpr std::size_t shortestFuzzy = 3;

// The families: words a sample pack uses for the same thing. By hand, and
// meant to grow: a word belongs to at most one family.
const std::vector<std::vector<std::string_view>>& families()
{
    static const std::vector<std::vector<std::string_view>> table{
        // Sounds.
        {"kick", "kik", "kck", "bd", "bassdrum"},
        {"snare", "snr", "sd", "rim", "rimshot"},
        {"hat", "hihat", "hh", "hats", "openhat", "closedhat", "oh", "ch"},
        {"clap", "clp", "cp", "snap"},
        {"perc", "percussion", "shaker", "tamb", "tambourine", "conga", "bongo"},
        {"808", "sub", "subbass"},
        {"bass", "bassline", "reese"},
        {"crash", "cymbal", "ride", "cym"},
        {"tom", "toms"},
        {"vox", "vocal", "vocals", "voice", "chant"},
        {"fx", "sfx", "riser", "impact", "sweep", "downlifter", "uplifter"},
        {"loop", "loops", "groove"},
        {"oneshot", "shot", "hit"},
        {"pad", "pads", "atmo", "ambient"},
        {"lead", "leads", "synth", "pluck"},
        {"chord", "chords", "keys", "piano"},
        // Styles.
        {"house", "club", "deep", "techhouse", "garage", "disco", "dance", "edm", "techno", "minimal"},
        {"trap", "drill", "rage", "phonk"},
        {"hiphop", "rap", "boombap", "lofi", "oldschool"},
        {"dnb", "jungle", "breakbeat", "breaks", "break", "neurofunk"},
        {"rnb", "soul", "neosoul"},
        {"afro", "afrobeat", "afrobeats", "amapiano", "afrohouse"},
    };
    return table;
}

[[nodiscard]] bool sameFamily(std::string_view lhs, std::string_view rhs)
{
    for (const auto& family : families())
    {
        const auto has = [&family](std::string_view word)
        { return std::find(family.begin(), family.end(), word) != family.end(); };
        if (has(lhs))
            return has(rhs);
    }
    return false;
}

// Damerau-Levenshtein on short words, with an early exit: only "is it one
// edit away" is ever asked.
[[nodiscard]] bool oneEditApart(std::string_view lhs, std::string_view rhs)
{
    if (lhs.size() > rhs.size())
        std::swap(lhs, rhs);
    if (rhs.size() - lhs.size() > 1)
        return false;

    if (lhs.size() == rhs.size())
    {
        std::size_t first = 0;
        while (first < lhs.size() && lhs[first] == rhs[first])
            ++first;
        if (first == lhs.size())
            return true;

        // One letter changed, or two neighbours swapped.
        if (lhs.substr(first + 1) == rhs.substr(first + 1))
            return true;
        return first + 1 < lhs.size() && lhs[first] == rhs[first + 1] && lhs[first + 1] == rhs[first] &&
               lhs.substr(first + 2) == rhs.substr(first + 2);
    }

    // One letter more in rhs.
    std::size_t first = 0;
    while (first < lhs.size() && lhs[first] == rhs[first])
        ++first;
    return lhs.substr(first) == rhs.substr(first + 1);
}

[[nodiscard]] bool isAsciiLetter(char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

[[nodiscard]] bool isDigit(char c)
{
    return c >= '0' && c <= '9';
}

[[nodiscard]] double bestIn(std::string_view query, const std::vector<std::string>& words)
{
    double best = 0.0;
    for (const auto& word : words)
        best = std::max(best, wordMatch(query, word));
    return best;
}

} // namespace

std::vector<std::string> searchWords(std::string_view text)
{
    std::vector<std::string> words;
    std::string current;

    // 0 nothing yet, 1 letters, 2 digits, 3 anything else kept (UTF-8 bytes).
    int kind = 0;
    const auto flush = [&words, &current]
    {
        if (!current.empty())
            words.push_back(std::move(current));
        current.clear();
    };

    for (const auto c : text)
    {
        const auto byte = static_cast<unsigned char>(c);
        const auto next = isAsciiLetter(c) ? 1 : (isDigit(c) ? 2 : (byte >= 0x80 ? 3 : 0));
        if (next == 0)
        {
            flush();
            kind = 0;
            continue;
        }

        // A letter after a letter, or a non-ASCII byte next to a letter, stays
        // in the word: "Café" is one word. Letters and digits part.
        const auto joins = next == kind || (next == 3 && kind == 1) || (next == 1 && kind == 3);
        if (!joins)
            flush();
        kind = next == 3 ? 1 : next;
        current.push_back(isAsciiLetter(c) ? static_cast<char>(c | 0x20) : c);
    }
    flush();
    return words;
}

double wordMatch(std::string_view query, std::string_view word)
{
    if (query.empty() || word.empty())
        return 0.0;
    if (query == word)
        return sameWord;

    const auto shorter = std::min(query.size(), word.size());
    if (shorter >= shortestFuzzy && (word.starts_with(query) || query.starts_with(word)))
        return prefixWord;
    if (shorter >= shortestFuzzy + 1 && oneEditApart(query, word))
        return typoWord;
    if (sameFamily(query, word))
        return familyWord;
    return 0.0;
}

std::vector<SearchHit>
searchSamples(const std::vector<SearchEntry>& entries, std::string_view query, std::size_t limit)
{
    const auto wanted = searchWords(query);
    std::vector<SearchHit> hits;
    if (wanted.empty() || limit == 0)
        return hits;

    for (std::size_t index = 0; index < entries.size(); ++index)
    {
        const auto& entry = entries[index];
        double total = 0.0;
        for (const auto& word : wanted)
            total += std::max(bestIn(word, entry.nameWords), folderWeight * bestIn(word, entry.folderWords));

        if (total > 0.0)
            hits.push_back({index, total / static_cast<double>(wanted.size())});
    }

    std::sort(hits.begin(),
              hits.end(),
              [&entries](const SearchHit& lhs, const SearchHit& rhs)
              {
                  if (lhs.score != rhs.score)
                      return lhs.score > rhs.score;
                  const auto& left = entries[lhs.entry];
                  const auto& right = entries[rhs.entry];
                  if (left.nameWords.size() != right.nameWords.size())
                      return left.nameWords.size() < right.nameWords.size();
                  return left.path < right.path;
              });

    if (hits.size() > limit)
        hits.resize(limit);
    return hits;
}

void rankFacts(std::vector<SearchEntry>& entries)
{
    // By role, the samples without one together.
    std::map<int, std::vector<SoundFacts*>> byRole;
    for (auto& entry : entries)
        if (entry.facts.has_value())
            byRole[entry.facts->role ? static_cast<int>(*entry.facts->role) : -1].push_back(&*entry.facts);

    const auto rank = [](std::vector<SoundFacts*>& group, auto value, int SoundFacts::*out)
    {
        if (group.size() < 3)
            return;
        std::stable_sort(group.begin(),
                         group.end(),
                         [&value](const SoundFacts* lhs, const SoundFacts* rhs)
                         { return value(*lhs) < value(*rhs); });
        const auto third = group.size() / 3;
        for (std::size_t at = 0; at < group.size(); ++at)
            group[at]->*out = at < third ? -1 : (at >= group.size() - third ? 1 : 0);
    };

    for (auto& [role, group] : byRole)
    {
        rank(group, [](const SoundFacts& facts) { return facts.features.centroidHz; }, &SoundFacts::bright);
        rank(
            group, [](const SoundFacts& facts) { return facts.features.lengthSeconds; }, &SoundFacts::length);
        rank(group, [](const SoundFacts& facts) { return facts.features.tailSeconds; }, &SoundFacts::ample);
    }
}

SoundQuery readQuery(std::string_view text)
{
    using domain::kit::Role;
    SoundQuery query;

    // By spaces: « la# » keeps its sharp, which searchWords would drop.
    std::vector<std::string> spoken;
    {
        std::string current;
        for (const auto c : text)
        {
            if (c == ' ' || c == '\t')
            {
                if (!current.empty())
                    spoken.push_back(std::move(current));
                current.clear();
            }
            else
                current.push_back(isAsciiLetter(c) ? static_cast<char>(c | 0x20) : c);
        }
        if (!current.empty())
            spoken.push_back(std::move(current));
    }

    static const std::array<std::pair<std::string_view, int>, 8> notes{
        {{"do", 0}, {"r\xc3\xa9", 2}, {"re", 2}, {"mi", 4}, {"fa", 5}, {"sol", 7}, {"la", 9}, {"si", 11}}};
    // Only in English: on a French screen « dark » or « short » stays a word of a pack's name.
    const auto english = language() == Language::english;
    const auto noteOf = [english](std::string_view word) -> std::optional<int>
    {
        const auto sharp = word.ends_with('#');
        if (sharp)
            word.remove_suffix(1);
        for (const auto& [name, pitch] : notes)
            if (word == name)
                return (pitch + (sharp ? 1 : 0)) % 12;
        constexpr std::array<int, 7> letters{9, 11, 0, 2, 4, 5, 7}; // a to g
        if (english && word.size() == 1 && word.front() >= 'a' && word.front() <= 'g')
            return (letters[static_cast<std::size_t>(word.front() - 'a')] + (sharp ? 1 : 0)) % 12;
        return std::nullopt;
    };

    const auto addRole = [&query](std::initializer_list<Role> roles, const std::string& word)
    {
        query.roles.insert(query.roles.end(), roles);
        query.readings.push_back(word);
        query.nameFallback.push_back(word);
    };
    const auto addLevel = [&query](int& level, int value, const std::string& word)
    {
        level = value;
        query.readings.push_back(word);
    };

    for (std::size_t at = 0; at < spoken.size(); ++at)
    {
        const auto& word = spoken[at];
        const auto next = at + 1 < spoken.size() ? std::string_view{spoken[at + 1]} : std::string_view{};

        if (word == "kick" || word == "kicks")
            addRole({Role::kick}, word);
        else if (word == "snare" || word == "snares")
            addRole({Role::snare}, word);
        else if (word == "clap" || word == "claps")
            addRole({Role::clap}, word);
        else if ((word == "charley" || word == "charleys" || word == "hat" || word == "hats") &&
                 next == "ouvert")
        {
            addRole({Role::openHat}, word + " ouvert");
            ++at;
        }
        else if (english && word == "open" && (next == "hat" || next == "hats" || next == "hi-hat"))
        {
            addRole({Role::openHat}, "open " + std::string{next});
            ++at;
        }
        else if (english && word == "hi-hat")
            addRole({Role::closedHat, Role::openHat}, word);
        else if (word == "charley" || word == "charleys" || word == "hat" || word == "hats")
            addRole({Role::closedHat, Role::openHat}, word);
        else if (word == "perc" || word == "percs" || word == "percussion" || word == "percussions")
            addRole({Role::percussion}, word);
        else if (word == "808" || word == "808s")
            addRole({Role::bass808}, word);
        else if (word == "sombre" || (english && word == "dark"))
            addLevel(query.bright, -1, word);
        else if (word == "clair" || (english && word == "bright"))
            addLevel(query.bright, 1, word);
        else if (word == "court" || (english && word == "short"))
            addLevel(query.length, -1, word);
        else if (word == "long")
            addLevel(query.length, 1, word);
        else if (word == "sec" || (english && word == "dry"))
            addLevel(query.ample, -1, word);
        else if (word == "ample" || (english && word == "roomy"))
            addLevel(query.ample, 1, word);
        else if (word == "boucle" || word == "boucles" || word == "loop" || word == "loops")
        {
            query.loop = true;
            query.readings.push_back(word);
            query.nameFallback.emplace_back("loop");
        }
        else if ((word == "en" || (english && word == "in")) && noteOf(next).has_value())
        {
            query.pitchClass = noteOf(next);
            query.readings.push_back(word + " " + std::string{next});
            ++at;
        }
        else if (word.ends_with('#') && noteOf(word).has_value())
        {
            query.pitchClass = noteOf(word);
            query.readings.push_back(word);
        }
        else if (word.size() >= 2 && word.size() <= 3 && std::all_of(word.begin(), word.end(), isDigit) &&
                 std::atoi(word.c_str()) >= 60 && std::atoi(word.c_str()) <= 200)
        {
            query.bpm = std::atof(word.c_str());
            query.readings.push_back(word);
            query.nameFallback.push_back(word);
        }
        else
            for (auto& part : searchWords(word))
                query.names.push_back(std::move(part));
    }
    return query;
}

std::vector<std::size_t> searchSounds(const std::vector<SearchEntry>& entries,
                                      const SoundQuery& query,
                                      const std::function<bool(const SearchEntry&)>& within)
{
    const auto measureAsked =
        query.bright != 0 || query.length != 0 || query.ample != 0 || query.pitchClass.has_value();

    const auto answers = [&query](const SearchEntry& entry)
    {
        const auto& facts = *entry.facts;
        if (!query.roles.empty() &&
            (!facts.role.has_value() ||
             std::find(query.roles.begin(), query.roles.end(), *facts.role) == query.roles.end()))
            return false;
        if ((query.bright != 0 && facts.bright != query.bright) ||
            (query.length != 0 && facts.length != query.length) ||
            (query.ample != 0 && facts.ample != query.ample))
            return false;
        if (query.pitchClass.has_value())
        {
            const auto said = facts.loop.key.has_value()
                                  ? facts.loop.key->tonic
                                  : (facts.features.pitched ? facts.features.pitchClass : -1);
            if (said != *query.pitchClass)
                return false;
        }
        if (query.loop && !facts.loop.loop)
            return false;
        return !query.bpm.has_value() ||
               (facts.loop.bpm.has_value() && std::abs(*facts.loop.bpm - *query.bpm) <= bpmTolerance);
    };

    std::vector<SearchHit> hits;
    for (std::size_t index = 0; index < entries.size(); ++index)
    {
        const auto& entry = entries[index];
        if (within && !within(entry))
            continue;

        // Not measured: every word goes to the names, half a match still counts,
        // as searchSamples does; a word only a measure can answer leaves it out.
        const auto measured = entry.facts.has_value();
        if (measured ? !answers(entry) : measureAsked)
            continue;
        double total = 0.0;
        for (const auto& word : query.names)
            total += std::max(bestIn(word, entry.nameWords), folderWeight * bestIn(word, entry.folderWords));
        auto words = query.names.size();
        if (!measured)
        {
            for (const auto& word : query.nameFallback)
                total +=
                    std::max(bestIn(word, entry.nameWords), folderWeight * bestIn(word, entry.folderWords));
            words += query.nameFallback.size();
        }
        if (words == 0)
            hits.push_back({index, 1.0});
        else if (total > 0.0)
            hits.push_back({index, total / static_cast<double>(words)});
    }

    std::sort(hits.begin(),
              hits.end(),
              [&entries](const SearchHit& lhs, const SearchHit& rhs)
              {
                  if (lhs.score != rhs.score)
                      return lhs.score > rhs.score;
                  const auto& left = entries[lhs.entry];
                  const auto& right = entries[rhs.entry];
                  if (left.nameWords.size() != right.nameWords.size())
                      return left.nameWords.size() < right.nameWords.size();
                  return left.path < right.path;
              });

    std::vector<std::size_t> indices;
    indices.reserve(hits.size());
    for (const auto& hit : hits)
        indices.push_back(hit.entry);
    return indices;
}

void sortSounds(const std::vector<SearchEntry>& entries,
                std::vector<std::size_t>& indices,
                SoundColumn column,
                bool ascending)
{
    if (column == SoundColumn::relevance)
        return;

    // The number a column sorts by; nothing, for a sound that has none.
    const auto valueOf = [column](const SearchEntry& entry) -> std::optional<double>
    {
        if (!entry.facts.has_value())
            return std::nullopt;
        const auto& facts = *entry.facts;
        switch (column)
        {
        case SoundColumn::role:
            return facts.role.has_value() ? std::optional<double>{static_cast<double>(*facts.role)}
                                          : std::nullopt;
        case SoundColumn::pitch:
            if (facts.loop.key.has_value())
                return static_cast<double>(facts.loop.key->tonic);
            return facts.features.pitched
                       ? std::optional<double>{static_cast<double>(facts.features.pitchClass)}
                       : std::nullopt;
        case SoundColumn::seconds:
            return facts.seconds;
        case SoundColumn::brightness:
            return facts.features.centroidHz;
        case SoundColumn::tempo:
            return facts.loop.bpm;
        case SoundColumn::relevance:
        case SoundColumn::name:
            break;
        }
        return std::nullopt;
    };

    const auto nameOrder = [&entries](std::size_t lhs, std::size_t rhs)
    { return entries[lhs].path < entries[rhs].path; };

    if (column == SoundColumn::name)
    {
        std::stable_sort(indices.begin(),
                         indices.end(),
                         [&](std::size_t lhs, std::size_t rhs)
                         { return ascending ? nameOrder(lhs, rhs) : nameOrder(rhs, lhs); });
        return;
    }

    std::stable_sort(indices.begin(),
                     indices.end(),
                     [&](std::size_t lhs, std::size_t rhs)
                     {
                         const auto left = valueOf(entries[lhs]);
                         const auto right = valueOf(entries[rhs]);
                         if (left.has_value() != right.has_value())
                             return left.has_value(); // what has no value goes last, either way
                         if (!left.has_value() || *left == *right)
                             return nameOrder(lhs, rhs);
                         return ascending ? *left < *right : *right < *left;
                     });
}

} // namespace daw::ui
