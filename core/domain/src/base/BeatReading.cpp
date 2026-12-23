// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/domain/Tr.h"
#include "daw/domain/base/Beat.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <initializer_list>
#include <string_view>
#include <utility>

// « Fais-moi un beat » without a model: the closed forms of a
// sentence, « trap sombre à 140 en fa mineur » or “dark trap at 140 in F minor”, read by rules, offline, in
// both languages whatever the one of the screen. It was the copilot's Python,
// which does not run without a key. Judged by the frozen bench (services/bench/beat/phrases-v1.json).

namespace daw::domain::beat
{
namespace
{

using Words = std::vector<std::string>;

// The words of a text, lower case, without accents; anything that is neither a letter, a digit nor « # »
// parts two words (« fais-moi », « l'été »).
Words wordsOf(std::string_view text)
{
    // Latin-1's U+00E0 to U+00FF; '.' for what is no letter.
    static constexpr std::string_view bare{"aaaaaa.ceeeeiiii.nooooo.ouuuuy.y"};
    Words out;
    std::string word;
    const auto end = [&]
    {
        if (!word.empty())
            out.push_back(std::exchange(word, {}));
    };
    for (std::size_t index = 0; index < text.size(); ++index)
    {
        const auto byte = static_cast<unsigned char>(text[index]);
        const auto next = index + 1 < text.size() ? static_cast<unsigned char>(text[index + 1]) : 0U;
        if (byte < 0x80U)
        {
            if (std::isalnum(byte) != 0 || byte == '#')
                word += static_cast<char>(std::tolower(byte));
            else
                end();
        }
        else if (byte == 0xC3U && next >= 0x80U && next <= 0xBFU)
        {
            const auto letter = bare[(next - 0x80U) % 0x20U];
            if (letter == '.')
                end();
            else
                word += letter;
            ++index;
        }
        // An accent typed apart from its letter (U+0300 to U+036F): left out, the word goes on.
        else if ((byte == 0xCCU && next >= 0x80U) || (byte == 0xCDU && next <= 0xAFU))
            ++index;
        else if (byte >= 0xC0U)
            end(); // the bytes after it, 0x80 to 0xBF, say nothing
    }
    end();
    return out;
}

bool isOne(std::string_view word, std::initializer_list<std::string_view> of)
{
    return std::find(of.begin(), of.end(), word) != of.end();
}

bool starts(std::string_view word, std::initializer_list<std::string_view> with)
{
    return std::any_of(
        with.begin(), with.end(), [word](std::string_view start) { return word.starts_with(start); });
}

template <typename Says>
bool anyWord(const Words& words, Says says)
{
    return std::any_of(words.begin(), words.end(), says);
}

// How many words ask for the song at the head of the sentence, « fais-moi un beat », “make me a beat”; 0 when
// none does.
std::size_t askedBy(const Words& words)
{
    const auto at = [&words](std::size_t index)
    { return index < words.size() ? std::string_view{words[index]} : std::string_view{}; };
    const std::size_t from = at(0) == "proof" ? 1 : 0;
    if (isOne(at(from), {"make", "give"}))
    {
        auto next = from + (at(from + 1) == "me" ? 2U : 1U);
        if (!isOne(at(next++), {"a", "an"}))
            return 0;
        // A « track » alone is a line of the Canvas, or a channel said loosely.
        const auto whole = isOne(at(next), {"whole", "full"});
        if (whole && at(++next) == "track")
            return next + 1;
        const auto asks = [&at](std::size_t noun)
        {
            return isOne(at(noun), {"beat", "song", "instrumental", "prod"}) && !isOne(at(noun + 1),
                                                                                       {"shorter",
                                                                                        "longer",
                                                                                        "louder",
                                                                                        "quieter",
                                                                                        "faster",
                                                                                        "slower",
                                                                                        "better",
                                                                                        "repeat",
                                                                                        "loop"});
        };
        if (asks(next))
            return next + 1;
        // English says what the beat is before it, « a dark trap beat »: four words at most, none of which
        // asks for one part or goes on to something else. The count stops before them: they say something.
        for (auto noun = next; noun <= next + 4; ++noun)
        {
            if (asks(noun))
                return next;
            if (isOne(at(noun), {"",      "for",   "to",     "in",    "of",      "with",   "on",    "this",
                                 "the",   "my",    "that",   "like",  "between", "chorus", "verse", "bridge",
                                 "intro", "outro", "hook",   "drum",  "drums",   "kick",   "snare", "hat",
                                 "bass",  "808",   "melody", "chord", "chords",  "sound"}))
                return 0;
        }
        return 0;
    }
    if (!isOne(at(from), {"fais", "fait", "fai"}) || at(from + 1) != "moi" ||
        !isOne(at(from + 2), {"un", "une"}))
        return 0;
    if (isOne(at(from + 3), {"beat", "morceau", "instru", "prod"}))
        return from + 4;
    return at(from + 3) == "son" && at(from + 4) == "entier" ? from + 5 : 0;
}

std::optional<base::Family> familyIn(const Words& words)
{
    const auto said = [&words](std::string_view word)
    { return std::find(words.begin(), words.end(), word) != words.end(); };
    const auto pair = [&words](std::string_view first, std::string_view second)
    {
        return std::adjacent_find(words.begin(),
                                  words.end(),
                                  [first, second](const std::string& a, const std::string& b)
                                  { return a == first && b == second; }) != words.end();
    };
    if (said("boombap") || pair("boom", "bap"))
        return base::Family::boomBap;
    if (said("drill"))
        return base::Family::drill;
    if (said("trap"))
        return base::Family::trap;
    if (anyWord(words, [](const std::string& word) { return word.starts_with("afro"); }))
        return base::Family::afro;
    if (said("pop"))
        return base::Family::pop;
    if (said("lofi") || pair("lo", "fi"))
        return base::Family::lofi;
    return std::nullopt;
}

// A family's usual tempo, inside the range of its starting drums (Drums.cpp).
double tempoOf(base::Family family)
{
    switch (family)
    {
    case base::Family::drill:
        return 142.0;
    case base::Family::boomBap:
        return 90.0;
    case base::Family::afro:
        return 104.0;
    case base::Family::pop:
        return 110.0;
    case base::Family::lofi:
        return 80.0;
    case base::Family::trap:
    case base::Family::drillFr: // never read from a phrase
    case base::Family::reggaeton:
        break;
    }
    return 140.0;
}

// A whole number of two or three digits, alone or « 140bpm »; never an 808, a year, a length.
std::optional<int> tempoIn(const Words& words)
{
    for (std::size_t index = 0; index < words.size(); ++index)
    {
        std::string_view number{words[index]};
        if (number.ends_with("bpm"))
            number.remove_suffix(3);
        if (number.size() < 2 || number.size() > 3 || number == "808" ||
            !std::all_of(number.begin(), number.end(), [](char c) { return c >= '0' && c <= '9'; }))
            continue;
        if (index > 0 &&
            isOne(words[index - 1], {"annee", "annees", "year", "years", "min", "minute", "minutes"}))
            continue;
        if (index + 1 < words.size() && isOne(words[index + 1],
                                              {"min",
                                               "minute",
                                               "minutes",
                                               "s",
                                               "sec",
                                               "seconde",
                                               "secondes",
                                               "second",
                                               "seconds",
                                               "mesure",
                                               "mesures",
                                               "bar",
                                               "bars"}))
            continue;
        int value = 0;
        for (const auto digit : number)
            value = value * 10 + (digit - '0');
        return value;
    }
    return std::nullopt;
}

std::optional<generation::Mode> modeSaid(std::string_view word)
{
    if (starts(word, {"mineur"}) || word == "minor")
        return generation::Mode::minor;
    if (starts(word, {"majeur"}) || word == "major")
        return generation::Mode::major;
    return std::nullopt;
}

struct KeySaid
{
    std::optional<int> tonic;
    std::optional<generation::Mode> mode;
};

// “F# minor”, “in Bb”, “in the key of D”, “in Fm”: a letter is a key only beside a mode, or after « in » and
// « of »; “in a dark mood” is not A.
KeySaid englishKeyIn(const Words& words)
{
    static constexpr std::string_view letters{"c d ef g a b"}; // its place is its pitch
    KeySaid out;
    for (std::size_t index = 0; index < words.size(); ++index)
    {
        std::string_view name{words[index]};
        const auto letter = letters.find(name.front());
        if (letter == std::string_view::npos || name.size() > 3)
            continue;
        auto pitch = static_cast<int>(letter);
        auto rest = name.substr(1);
        if (rest.starts_with('#') || rest.starts_with('b'))
        {
            pitch += rest.front() == '#' ? 1 : -1;
            rest.remove_prefix(1);
        }
        const auto minorGlued = rest == "m";
        if (!rest.empty() && !minorGlued)
            continue;
        auto after = index + 1;
        if (after < words.size() && isOne(words[after], {"sharp", "flat"}))
            pitch += words[after++] == "sharp" ? 1 : -1;
        const auto mode = minorGlued             ? std::optional{generation::Mode::minor}
                          : after < words.size() ? modeSaid(words[after])
                                                 : std::nullopt;
        const auto led = index > 0 && isOne(words[index - 1], {"in", "of"});
        const auto article = name == "a" && after == index + 1; // “in a dark mood”, “a major banger”
        const auto keyOf = index > 1 && words[index - 1] == "of" && words[index - 2] == "key";
        const auto last = after >= words.size();
        if (minorGlued ? !led
            : mode     ? article && !led && mode == generation::Mode::major && after + 1 < words.size()
                       : !led || (article && !keyOf && !last))
            continue;
        out.tonic = (pitch + 12) % 12;
        out.mode = mode;
        break;
    }
    return out;
}

// A note is a key only beside a mode, or after « en »: « la salle » is not A.
KeySaid keyIn(const Words& words)
{
    static constexpr std::array<std::pair<std::string_view, int>, 7> notes{
        {{"do", 0}, {"re", 2}, {"mi", 4}, {"fa", 5}, {"sol", 7}, {"la", 9}, {"si", 11}}};
    KeySaid out;
    for (std::size_t index = 0; index < words.size() && !out.tonic; ++index)
    {
        std::string_view name{words[index]};
        auto pitch = 0;
        if (name.ends_with('#'))
        {
            name.remove_suffix(1);
            pitch = 1;
        }
        const auto note =
            std::find_if(notes.begin(), notes.end(), [name](const auto& each) { return each.first == name; });
        if (note == notes.end())
            continue;
        auto after = index + 1;
        if (after < words.size() && isOne(words[after], {"diese", "bemol"}))
            pitch += words[after++] == "diese" ? 1 : -1;
        const auto mode = after < words.size() ? modeSaid(words[after]) : std::nullopt;
        if (!mode && (index == 0 || words[index - 1] != "en"))
            continue;
        out.tonic = (note->second + pitch + 12) % 12;
        out.mode = mode;
    }
    if (!out.tonic)
        out = englishKeyIn(words);
    for (const auto& word : words)
        if (!out.mode)
            out.mode = modeSaid(word);
    return out;
}

std::string listed(const std::vector<std::string>& parts)
{
    std::string out;
    for (const auto& part : parts)
        out += (out.empty() ? "" : ", ") + part;
    return out;
}

} // namespace

bool asksForBeat(std::string_view sentence)
{
    return askedBy(wordsOf(sentence)) > 0;
}

bool asksForDrums(std::string_view sentence)
{
    const auto words = wordsOf(sentence);
    const auto at = [&words](std::size_t index)
    { return index < words.size() ? std::string_view{words[index]} : std::string_view{}; };
    const std::size_t from = at(0) == "proof" ? 1 : 0;
    if (isOne(at(from), {"make", "give"}) && at(from + 1) == "me")
    {
        auto next = from + (isOne(at(from + 2), {"a", "some"}) ? 3U : 2U);
        if (at(next) == "drum" && isOne(at(next + 1), {"part", "beat", "pattern", "loop", "track"}))
            next += 2;
        else if (at(next++) != "drums")
            return false;
        return next >= words.size() || (next + 1 == words.size() && at(next) == "please");
    }
    if (!isOne(at(from), {"fais", "fait", "fai"}) || at(from + 1) != "moi")
        return false;
    const auto article = at(from + 2);
    const auto noun = at(from + 3);
    const auto asked = (isOne(article, {"une"}) && isOne(noun, {"batterie", "rythmique"})) ||
                       (article == "un" && noun == "rythme") || (article == "des" && noun == "drums");
    // Only the drums, a « s'il te plaît » at most: « … et une 808 », « … avec une basse », « … trap à 140 »
    // ask for more than the generator writes here, and the copilot reads them.
    return asked && std::all_of(words.begin() + static_cast<std::ptrdiff_t>(from + 4),
                                words.end(),
                                [](const std::string& word)
                                { return isOne(word, {"stp", "svp", "s", "il", "te", "plait", "plaît"}); });
}

Plan readSentence(std::string_view sentence)
{
    const auto words = wordsOf(sentence);
    Plan plan;
    plan.sentence = sentence;
    std::vector<std::string> read;
    std::vector<std::string> chosen;

    const auto family = familyIn(words);
    plan.family = family.value_or(base::Family::trap);
    (family ? read : chosen).emplace_back(base::nameOf(plan.family));

    const auto tempo = tempoIn(words);
    plan.bpm = std::clamp(tempo ? static_cast<double>(*tempo) : tempoOf(plan.family), leastBpm, mostBpm);
    const auto bpm = std::to_string(static_cast<int>(std::lround(plan.bpm))) + " BPM";
    if (!tempo)
        chosen.push_back(bpm);
    else if (*tempo == static_cast<int>(plan.bpm))
        read.push_back(bpm);
    else
        read.push_back(std::to_string(*tempo) + " BPM" + tr(", ramenés à {1}", bpm));

    // The mood: words for the sound, and the mode when no other word says it.
    const auto dark = anyWord(words,
                              [](const std::string& word)
                              {
                                  return starts(word, {"sombre", "triste", "melanc", "froid"}) ||
                                         isOne(word, {"peur", "dark", "sad", "moody", "cold", "scary"});
                              });
    const auto bright =
        anyWord(words,
                [](const std::string& word)
                {
                    return starts(word, {"joyeu", "lumineu"}) ||
                           isOne(word, {"ete", "bright", "happy", "joyful", "cheerful", "sunny", "summer"});
                });
    if (dark)
    {
        plan.words.emplace_back("dark");
        read.emplace_back(tr("sombre"));
    }
    if (bright)
    {
        plan.words.emplace_back("bright");
        read.emplace_back(tr("lumineux"));
    }

    const auto key = keyIn(words);
    plan.key.tonic = key.tonic.value_or(9);
    plan.key.mode = key.mode.value_or(bright && !dark ? generation::Mode::major : generation::Mode::minor);
    const auto name = generation::inSentence(plan.key); // « la mineur »
    const std::string mode = plan.key.mode == generation::Mode::major ? tr("majeur") : tr("mineur");
    if (key.tonic && !key.mode)
    {
        read.push_back(name.substr(0, name.rfind(' '))); // « fa# », “F sharp”
        chosen.emplace_back(mode);
    }
    else
        (key.tonic ? read : chosen).push_back(name);
    if (!key.tonic && key.mode)
        read.emplace_back(mode);

    if (anyWord(words,
                [](const std::string& word)
                { return isOne(word, {"court", "courte", "short", "freestyle"}); }))
    {
        plan.length = Length::shortForm;
        read.emplace_back(tr("court"));
    }

    // « Fais-moi un beat » alone says nothing of it: its card stays « Ton beat : … ».
    if (askedBy(words) == words.size())
        return plan;
    plan.reading =
        read.empty() ? std::string{tr("Rien reconnu dans ta phrase.")} : tr("Lu : {1}.", listed(read));
    if (!chosen.empty())
        plan.reading += tr(" Choisi par Proof : {1}.", listed(chosen));
    if (read.empty())
        plan.reading += tr(" Essaie un genre (trap, drill, boom bap, afro, pop, lo-fi), un tempo, sombre ou "
                           "joyeux.");
    return plan;
}

} // namespace daw::domain::beat
