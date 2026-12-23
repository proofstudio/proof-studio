// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/domain/kit/Loop.h"

#include "daw/domain/direction/Reading.h"
#include "daw/domain/sample/SampleEdit.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <string>
#include <vector>

namespace daw::domain::kit
{
namespace
{

using generation::Key;
using generation::Mode;

// The name without its folders or its extension.
std::string_view fileNameOf(std::string_view path)
{
    if (const auto slash = path.find_last_of("/\\"); slash != std::string_view::npos)
        path.remove_prefix(slash + 1);
    if (const auto dot = path.find_last_of('.'); dot != std::string_view::npos)
        path.remove_suffix(path.size() - dot);
    return path;
}

// Split on what is neither a letter, a digit, « # » nor a byte of a French
// letter, and between digits and letters: « 140bpm_Am » is 140, bpm, Am.
std::vector<std::string> tokensOf(std::string_view name)
{
    std::vector<std::string> tokens;
    std::string current;
    bool digits = false;
    for (const auto c : name)
    {
        const auto byte = static_cast<unsigned char>(c);
        const auto digit = std::isdigit(byte) != 0;
        const auto keeps = std::isalpha(byte) != 0 || digit || c == '#' || byte >= 0x80;
        if (!keeps || (!current.empty() && digit != digits))
        {
            if (!current.empty())
                tokens.push_back(std::move(current));
            current.clear();
        }
        if (keeps)
        {
            current.push_back(c);
            digits = digit;
        }
    }
    if (!current.empty())
        tokens.push_back(std::move(current));
    return tokens;
}

std::string lower(std::string text)
{
    std::transform(text.begin(),
                   text.end(),
                   text.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return text;
}

std::optional<Mode> modeWord(const std::string& word)
{
    const auto said = lower(word);
    if (said == "m" || said == "min" || said == "minor" || said == "mineur")
        return Mode::minor;
    if (said == "maj" || said == "major" || said == "majeur")
        return Mode::major;
    return std::nullopt;
}

// « A », « F# », « Bb », and what may follow in the same token: « Am », « F#min ».
struct Letter
{
    int tonic{0};
    bool altered{false};
    std::optional<Mode> mode;
};

std::optional<Letter> letterOf(const std::string& token)
{
    static constexpr std::array<int, 7> semitones{9, 11, 0, 2, 4, 5, 7}; // A to G
    if (token.empty() || token[0] < 'A' || token[0] > 'G')
        return std::nullopt;

    Letter letter;
    letter.tonic = semitones[static_cast<std::size_t>(token[0] - 'A')];
    std::size_t at = 1;
    if (at < token.size() && (token[at] == '#' || token[at] == 'b'))
    {
        letter.tonic = (letter.tonic + (token[at] == '#' ? 1 : 11)) % 12;
        letter.altered = true;
        ++at;
    }
    if (at == token.size())
        return letter;

    // The rest must be a mode, lowercase but for an upper « M » alone: « AM » is
    // not a key a sample pack writes, it is more often a word.
    letter.mode = modeWord(token.substr(at));
    if (!letter.mode.has_value() || std::isupper(static_cast<unsigned char>(token[at])) != 0)
        return std::nullopt;
    return letter;
}

std::optional<int> solfegeOf(const std::string& token)
{
    static const std::array<std::pair<std::string_view, int>, 8> names{
        {{"do", 0}, {"ré", 2}, {"re", 2}, {"mi", 4}, {"fa", 5}, {"sol", 7}, {"la", 9}, {"si", 11}}};
    const auto said = lower(token);
    for (const auto& [name, tonic] : names)
        if (said == name)
            return tonic;
    return std::nullopt;
}

// « 140 A » is a key; « Loop 03 A » is the third loop, take A.
bool isTempo(const std::string& token)
{
    if (token.size() < 2 || token.size() > 3 || std::isdigit(static_cast<unsigned char>(token[0])) == 0)
        return false;
    const auto number = std::atoi(token.c_str());
    return number >= 60 && number <= 200;
}

bool sayLoop(std::string_view path)
{
    for (const auto& token : tokensOf(path))
    {
        const auto said = lower(token);
        if (said == "loop" || said == "loops" || said == "boucle" || said == "boucles")
            return true;
    }
    return false;
}

// « One Shot », « OneShot », « one_shot » : what the file calls itself.
bool saysOneShot(std::string_view name)
{
    const auto tokens = tokensOf(name);
    for (std::size_t at = 0; at < tokens.size(); ++at)
    {
        const auto word = lower(tokens[at]);
        if (word == "oneshot" || word == "oneshots")
            return true;
        if (word == "one" && at + 1 < tokens.size())
        {
            const auto next = lower(tokens[at + 1]);
            if (next == "shot" || next == "shots")
                return true;
        }
    }
    return false;
}

bool wholeBars(double seconds, double bpm)
{
    const auto bars = seconds * bpm / 240.0;
    const auto nearest = std::round(bars);
    return nearest >= 1.0 && std::abs(bars - nearest) <= wholeBarsTolerance * nearest;
}

} // namespace

std::optional<Key> keyInName(std::string_view name)
{
    const auto tokens = tokensOf(name);
    for (std::size_t at = 0; at < tokens.size(); ++at)
    {
        const auto next = at + 1 < tokens.size() ? modeWord(tokens[at + 1]) : std::nullopt;

        // Solfège only with its mode: « la » alone is the French article.
        if (const auto tonic = solfegeOf(tokens[at]); tonic.has_value() && next.has_value())
            return Key{*tonic, *next};

        const auto letter = letterOf(tokens[at]);
        if (!letter.has_value())
            continue;
        const auto mode = letter->mode.has_value() ? letter->mode : next;
        if (mode.has_value() || letter->altered || (at > 0 && isTempo(tokens[at - 1])))
            return Key{letter->tonic, mode.value_or(Mode::major)};
    }
    return std::nullopt;
}

LoopReading readLoop(std::string_view path,
                     const Features& features,
                     const float* left,
                     const float* right,
                     std::size_t count,
                     double rate,
                     double seconds)
{
    LoopReading reading;
    if (seconds < shortestLoopSeconds)
        return reading;

    const auto name = fileNameOf(path);
    // A pack writes the tempo a one-shot was played at beside its name
    // (« Ghosthack_One Shot_Eb_120 ») : it is still played once.
    if (saysOneShot(name) && !sayLoop(name))
        return reading;

    const auto named = sample::bpmInName(name);
    const auto said = sayLoop(path);

    // An 808 of two seconds named « 808 Long 140 » is not a loop: a role read
    // and no word for it leave it a one-shot.
    const auto oneShot = !said && roleOf(path, features).has_value();

    if (oneShot)
        return reading;

    std::vector<float> mono(count);
    for (std::size_t index = 0; index < count; ++index)
        mono[index] = 0.5F * (left[index] + right[index]);

    std::optional<double> measured;
    if (const auto tempo = direction::estimateTempo(mono, rate); tempo.confidence >= direction::tempoTrusted)
        measured = tempo.bpm;

    // The tempo said and the tempo that fits: the word or the number in its
    // name, or a measure that falls on whole bars.
    reading.loop = said || named.has_value() || (measured.has_value() && wholeBars(seconds, *measured));
    if (!reading.loop)
        return reading;

    reading.bpm = named.has_value() ? named : measured;
    reading.key = keyInName(name);
    if (!reading.key.has_value())
    {
        if (const auto key = direction::estimateKey(mono, rate); key.confidence >= direction::keyTrusted)
            reading.key = key.key;
    }
    return reading;
}

} // namespace daw::domain::kit
