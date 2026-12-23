// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/domain/kit/Generate.h"

#include "daw/domain/Tr.h"

#include <algorithm>
#include <array>

namespace daw::domain::kit::generated
{
namespace
{

// The phrases the model was measured on, the role first.
constexpr std::array<std::string_view, 7> rolePhrases{"kick drum one shot",
                                                      "snare drum one shot",
                                                      "hand clap one shot",
                                                      "closed hi-hat one shot",
                                                      "open hi-hat one shot",
                                                      "percussion hit one shot",
                                                      "808 bass one shot"};
constexpr std::array<std::string_view, 7> packNames{
    "kick", "snare", "clap", "closed hat", "open hat", "perc", "808"};
constexpr std::array<std::string_view, 12> englishNotes{
    "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};

// What the text says for a word, measured (3.4): « short » shortens, but not an 808, which fills its 4 s.
std::string_view textOf(Word word) noexcept
{
    switch (word)
    {
    case Word::shorter:
    case Word::drier:
        return "short";
    case Word::longer:
        return "long";
    case Word::darker:
        return "dark";
    case Word::brighter:
        return "bright";
    default:
        return {};
    }
}

} // namespace

int secondsOf(Role role) noexcept
{
    return role == Role::bass808 ? 4 : role == Role::openHat ? 2 : 1;
}

std::optional<std::string> notFollowed(Word word, Role role)
{
    const auto length = word == Word::shorter || word == Word::drier || word == Word::longer;
    if (role == Role::bass808 && length)
        return tr("sur une 808, la longueur se règle à la page du sample");
    if (role == Role::bass808 && (word == Word::lower || word == Word::higher))
        return std::nullopt; // « tuned to » a note, 16 out of 16 (3.7)
    if (textOf(word).empty())
        return tr("le modèle n'a appris aucun mot pour ça");
    return std::nullopt;
}

std::vector<Word> followed(Role role, const std::vector<Word>& words)
{
    std::vector<Word> kept;
    for (const auto word : words)
        if (!notFollowed(word, role) && std::find(kept.begin(), kept.end(), word) == kept.end())
            kept.push_back(word);
    return kept;
}

int noteOf(const Features& current, std::optional<int> tonic) noexcept
{
    if (current.pitched && current.pitchClass >= 0)
        return current.pitchClass % 12;
    return tonic.has_value() ? ((*tonic % 12) + 12) % 12 : 0;
}

int askedNote(int note, const std::vector<Word>& words) noexcept
{
    const auto has = [&words](Word word)
    { return std::find(words.begin(), words.end(), word) != words.end(); };
    const auto moved = has(Word::lower) ? -2 : has(Word::higher) ? 2 : 0;
    return ((note + moved) % 12 + 12) % 12;
}

std::vector<Word> varied(Role role, const std::vector<Word>& asked, std::size_t draw)
{
    if (draw == 0)
        return {};
    // A text asked rules itself and its opposite out (« short » asked: neither « short » nor « long » added).
    const auto opposite = [](std::string_view text) -> std::string_view {
        return text == "dark" ? "bright" : text == "bright" ? "dark" : text == "short" ? "long" : "short";
    };
    std::vector<std::string_view> taken;
    for (const auto word : followed(role, asked))
        if (!textOf(word).empty()) // an 808's note has no text
            taken.insert(taken.end(), {textOf(word), opposite(textOf(word))});
    const std::vector<std::vector<Word>> draws{{Word::darker},
                                               {Word::brighter},
                                               {Word::shorter},
                                               {Word::longer},
                                               {Word::shorter, Word::darker},
                                               {Word::shorter, Word::brighter},
                                               {Word::longer, Word::darker},
                                               {Word::longer, Word::brighter}};
    std::vector<const std::vector<Word>*> usable;
    for (const auto& words : draws)
        if (std::all_of(words.begin(),
                        words.end(),
                        [&](Word word) {
                            return !notFollowed(word, role) &&
                                   std::find(taken.begin(), taken.end(), textOf(word)) == taken.end();
                        }))
            usable.push_back(&words);
    if (usable.empty())
        return {};
    return *usable[(draw - 1) % usable.size()];
}

std::string phrase(Role role, const std::vector<Word>& words, int note)
{
    std::string text{rolePhrases[static_cast<std::size_t>(role)]};
    std::vector<std::string_view> said;
    for (const auto word : followed(role, words))
        if (const auto part = textOf(word);
            !part.empty() && std::find(said.begin(), said.end(), part) == said.end())
            said.push_back(part);
    for (const auto part : said)
        text += ", " + std::string{part};
    if (role == Role::bass808)
        text += ", tuned to " + std::string{englishNotes[static_cast<std::size_t>(((note % 12) + 12) % 12)]};
    return text;
}

std::string_view nameFor(Role role) noexcept
{
    return packNames[static_cast<std::size_t>(role)];
}

std::optional<std::string> judged(
    const Features& current, Role role, const Features& generated, const std::vector<Word>& words, int note)
{
    if (roleOf(nameFor(role), generated) != role)
        return std::nullopt;
    if (role == Role::bass808 && (!generated.pitched || generated.pitchClass != note))
        return std::nullopt;
    const std::vector<Sample> one{{std::string{nameFor(role)}, role, generated}};
    const auto replacement = replacements(current, role, one, followed(role, words), Bounds::open);
    if (replacement.proposals.empty())
        return std::nullopt;
    const auto& said = replacement.proposals.front().said;
    return role == Role::bass808 ? tr("en {1}{2}", noteName(note), (said.empty() ? "" : " · " + said)) : said;
}

} // namespace daw::domain::kit::generated
