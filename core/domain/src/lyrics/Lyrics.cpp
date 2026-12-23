// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/domain/lyrics/Lyrics.h"

#include <algorithm>
#include <cstddef>

namespace daw::domain::lyrics
{

namespace
{

constexpr std::string_view held = "-";

bool continues(const std::string& syllable)
{
    return syllable.size() > 1 && syllable.back() == '-';
}

} // namespace

std::vector<std::string> split(std::string_view line)
{
    std::vector<std::string> syllables;
    std::size_t at = 0;
    while (at < line.size())
    {
        const auto end = line.find_first_of(" \t\r\n", at);
        const auto word = line.substr(at, end == std::string_view::npos ? std::string_view::npos : end - at);
        at = end == std::string_view::npos ? line.size() : end + 1;
        if (word.empty())
            continue;
        if (word == held)
        {
            syllables.emplace_back(held);
            continue;
        }
        std::size_t from = 0;
        while (from < word.size())
        {
            const auto hyphen = word.find('-', from);
            if (hyphen == std::string_view::npos)
            {
                syllables.emplace_back(word.substr(from));
                break;
            }
            // « a--b » or a leading hyphen: no empty syllable, the hyphen stays with what is before.
            if (hyphen > from)
                syllables.emplace_back(word.substr(from, hyphen - from + 1));
            from = hyphen + 1;
        }
    }
    return syllables;
}

std::string line(const std::vector<std::string>& syllables)
{
    std::string text;
    auto joined = false;
    for (const auto& syllable : syllables)
    {
        if (syllable.empty())
            continue;
        if (!text.empty() && (!joined || syllable == held))
            text += ' ';
        text += syllable;
        joined = continues(syllable);
    }
    return text;
}

std::vector<std::string> words(const std::vector<std::string>& syllables)
{
    std::vector<std::string> sung(syllables.size());
    std::size_t at = 0;
    std::string before;
    while (at < syllables.size())
    {
        if (syllables[at].empty() || syllables[at] == held)
        {
            sung[at++] = before;
            continue;
        }
        // One word: its syllables up to the first that does not continue, held notes inside it too.
        std::string word;
        auto last = at;
        for (auto next = at; next < syllables.size(); ++next)
        {
            const auto& syllable = syllables[next];
            if (syllable.empty() || syllable == held)
                continue;
            word += continues(syllable) ? syllable.substr(0, syllable.size() - 1) : syllable;
            last = next;
            if (!continues(syllable))
                break;
        }
        for (; at <= last; ++at)
            sung[at] = word;
        before = word;
    }
    return sung;
}

std::vector<Sung> sung(std::vector<Note> notes)
{
    std::stable_sort(notes.begin(),
                     notes.end(),
                     [](const Note& a, const Note& b) {
                         return a.startBeats != b.startBeats ? a.startBeats < b.startBeats
                                                             : a.pitch < b.pitch;
                     });
    std::vector<std::string> syllables;
    syllables.reserve(notes.size());
    for (const auto& note : notes)
        syllables.push_back(note.lyric);
    const auto whole = words(syllables);

    std::vector<Sung> phrase;
    auto open = false; // the word before is not finished: the next syllable is its own
    for (std::size_t index = 0; index < notes.size(); ++index)
    {
        const auto& syllable = syllables[index];
        const auto rest = syllable.empty() || syllable == held;
        if (!whole[index].empty())
            phrase.push_back({notes[index].startBeats,
                              notes[index].lengthBeats,
                              notes[index].pitch,
                              whole[index],
                              rest || open});
        if (!rest)
            open = continues(syllable);
    }
    return phrase;
}

} // namespace daw::domain::lyrics
