// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/ui/model/EffectChoices.h"

#include "daw/domain/Tr.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <utility>

namespace daw::ui::effectChoices
{
namespace
{

// Lower case, the accents of French taken off: « Égaliseur » is found by
// « egal », « réverb » by « reverb ».
std::string folded(std::string_view text)
{
    static const std::array<std::pair<std::string_view, char>, 24> accents{{
        {"\xc3\xa0", 'a'}, {"\xc3\xa2", 'a'}, {"\xc3\xa4", 'a'}, {"\xc3\xa7", 'c'}, {"\xc3\xa8", 'e'},
        {"\xc3\xa9", 'e'}, {"\xc3\xaa", 'e'}, {"\xc3\xab", 'e'}, {"\xc3\xae", 'i'}, {"\xc3\xaf", 'i'},
        {"\xc3\xb4", 'o'}, {"\xc3\xb6", 'o'}, {"\xc3\xb9", 'u'}, {"\xc3\xbb", 'u'}, {"\xc3\xbc", 'u'},
        {"\xc3\x80", 'a'}, {"\xc3\x82", 'a'}, {"\xc3\x87", 'c'}, {"\xc3\x88", 'e'}, {"\xc3\x89", 'e'},
        {"\xc3\x8a", 'e'}, {"\xc3\x8e", 'i'}, {"\xc3\x94", 'o'}, {"\xc3\x9b", 'u'},
    }};
    std::string out;
    out.reserve(text.size());
    for (std::size_t index = 0; index < text.size();)
    {
        auto replaced = false;
        for (const auto& [accent, plain] : accents)
        {
            if (text.substr(index, accent.size()) == accent)
            {
                out.push_back(plain);
                index += accent.size();
                replaced = true;
                break;
            }
        }
        if (replaced)
            continue;
        out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(text[index]))));
        ++index;
    }
    return out;
}

// The words of a name or a category: split on what is not a letter or a
// digit, and before a capital that follows a small letter (« ValhallaPlate »).
std::vector<std::string> wordsOf(std::string_view text)
{
    std::vector<std::string> words;
    std::string current;
    char previous = ' ';
    for (const auto raw : text)
    {
        const auto c = static_cast<unsigned char>(raw);
        const auto alnum = std::isalnum(c) != 0;
        if (!alnum || (std::isupper(c) != 0 && std::islower(static_cast<unsigned char>(previous)) != 0))
        {
            if (!current.empty())
                words.push_back(folded(current));
            current.clear();
        }
        if (alnum)
            current.push_back(raw);
        previous = raw;
    }
    if (!current.empty())
        words.push_back(folded(current));
    return words;
}

std::optional<Family> familyOfWords(const std::vector<std::string>& words)
{
    struct Known
    {
        std::string_view word;
        Family family;
    };
    static const std::array<Known, 22> known{{
        {"eq", Family::equaliser},
        {"equalizer", Family::equaliser},
        {"equaliser", Family::equaliser},
        {"filter", Family::equaliser},
        {"dynamics", Family::dynamics},
        {"compressor", Family::dynamics},
        {"comp", Family::dynamics},
        {"limiter", Family::dynamics},
        {"gate", Family::dynamics},
        {"reverb", Family::reverb},
        {"verb", Family::reverb},
        {"delay", Family::delay},
        {"echo", Family::delay},
        {"distortion", Family::distortion},
        {"saturation", Family::distortion},
        {"saturator", Family::distortion},
        {"drive", Family::distortion},
        {"modulation", Family::modulation},
        {"chorus", Family::modulation},
        {"flanger", Family::modulation},
        {"phaser", Family::modulation},
        {"tremolo", Family::modulation},
    }};
    for (const auto& word : words)
        for (const auto& candidate : known)
            if (word == candidate.word)
                return candidate.family;
    return std::nullopt;
}

bool matches(const std::string& haystack, const std::vector<std::string>& query)
{
    return std::all_of(query.begin(),
                       query.end(),
                       [&haystack](const std::string& word)
                       { return haystack.find(word) != std::string::npos; });
}

} // namespace

std::string_view nameOf(Family family) noexcept
{
    switch (family)
    {
    case Family::equaliser:
        return tr("Égaliseurs");
    case Family::dynamics:
        return tr("Dynamique");
    case Family::reverb:
        return tr("Réverbérations");
    case Family::delay:
        return tr("Échos");
    case Family::distortion:
        return tr("Distorsion");
    case Family::modulation:
        return "Modulation";
    case Family::other:
        break;
    }
    return tr("Autres");
}

Family familyOf(std::string_view category, std::string_view name, std::optional<Family> answered)
{
    if (answered.has_value())
        return *answered;
    if (const auto said = familyOfWords(wordsOf(category)); said.has_value())
        return *said;
    if (const auto named = familyOfWords(wordsOf(name)); named.has_value())
        return *named;
    return Family::other;
}

std::vector<Row> rows(const std::vector<domain::PluginRef>& internal,
                      const std::vector<domain::PluginRef>& recent,
                      const std::vector<Installed>& installed,
                      std::string_view query)
{
    std::vector<std::string> words;
    for (auto& word : wordsOf(query))
        words.push_back(std::move(word));

    std::vector<Row> out;
    const auto section = [&out, &words](std::string_view heading,
                                        const std::vector<domain::PluginRef>& refs,
                                        std::string_view family)
    {
        std::vector<Row> chosen;
        for (const auto& ref : refs)
            if (matches(folded(ref.name) + " " + folded(family), words))
                chosen.push_back(Row{false, ref.name, ref});
        if (chosen.empty())
            return;
        out.push_back(Row{true, std::string{heading}, {}});
        out.insert(out.end(), chosen.begin(), chosen.end());
    };

    section(tr("Effets de Proof Studio"), internal, "proof studio");
    std::vector<domain::PluginRef> last{
        recent.begin(), recent.begin() + static_cast<std::ptrdiff_t>(std::min(recent.size(), recentCount))};
    section(tr("Derniers utilisés"), last, "");

    for (const auto family : {Family::equaliser,
                              Family::dynamics,
                              Family::reverb,
                              Family::delay,
                              Family::distortion,
                              Family::modulation,
                              Family::other})
    {
        std::vector<domain::PluginRef> ofFamily;
        for (const auto& plugin : installed)
            if (plugin.family == family)
                ofFamily.push_back(plugin.ref);
        std::sort(ofFamily.begin(),
                  ofFamily.end(),
                  [](const domain::PluginRef& a, const domain::PluginRef& b)
                  { return folded(a.name) < folded(b.name); });
        section(nameOf(family), ofFamily, nameOf(family));
    }
    return out;
}

std::optional<std::size_t> firstChoice(const std::vector<Row>& shown)
{
    for (std::size_t index = 0; index < shown.size(); ++index)
        if (!shown[index].heading)
            return index;
    return std::nullopt;
}

std::vector<domain::PluginRef> afterUse(std::vector<domain::PluginRef> recent, const domain::PluginRef& used)
{
    recent.erase(std::remove(recent.begin(), recent.end(), used), recent.end());
    recent.insert(recent.begin(), used);
    if (recent.size() > recentCount)
        recent.resize(recentCount);
    return recent;
}

} // namespace daw::ui::effectChoices
