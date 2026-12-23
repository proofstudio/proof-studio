// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/ui/model/MixSummary.h"

#include "daw/domain/Numbers.h"
#include "daw/domain/Tr.h"
#include "daw/domain/project/ProjectState.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <regex>
#include <set>
#include <string_view>

namespace daw::ui::mixsummary
{

namespace
{

using domain::written;
using domain::mix::Change;
using Kind = domain::mix::Change::Kind;

// The stems in the order they are said, with their French name and whether it is feminine.
struct Stem
{
    const char* key;
    const char* name;
    bool feminine;
};
constexpr std::array<Stem, 4> stems{{{"drums", trKey("la batterie"), true},
                                     {"bass", trKey("la basse"), true},
                                     {"vocals", trKey("la voix"), true},
                                     {"other", trKey("le reste"), false}}};

[[nodiscard]] std::string capitalised(std::string text)
{
    if (!text.empty() && text.front() >= 'a' && text.front() <= 'z')
        text.front() = static_cast<char>(text.front() - 'a' + 'A');
    return text;
}

[[nodiscard]] std::string tracksWord(std::size_t count)
{
    return tr("{1}{1<2| piste| pistes}", count);
}

[[nodiscard]] const domain::mix::Brief::Strip* stripOf(const domain::mix::Brief* brief, domain::TrackId track)
{
    if (brief == nullptr)
        return nullptr;
    for (const auto& strip : brief->strips)
    {
        if (strip.track == track)
            return &strip;
    }
    return nullptr;
}

[[nodiscard]] std::size_t stemOf(const domain::mix::Brief::Strip* strip)
{
    // As the balance counts it: a role nobody knows is heard with the rest.
    const auto key =
        strip != nullptr && strip->role.known ? domain::mix::stemOf(strip->role.role) : std::string{"other"};
    for (std::size_t index = 0; index < stems.size(); ++index)
    {
        if (key == stems[index].key)
            return index;
    }
    return stems.size() - 1;
}

// « baissée de 2 à 4 dB », « montée de 1,4 dB », « réglée de -2 à +1 dB »: the fader moves of one stem.
[[nodiscard]] std::string moved(const Stem& stem, const std::vector<double>& deltas)
{
    const auto [low, high] = std::minmax_element(deltas.begin(), deltas.end());
    const std::string name = tr(stem.name);
    const auto range = [](double from, double to)
    {
        const auto near = written(from);
        const auto far = written(to);
        return near == far ? near + " dB" : tr("{1} à {2} dB", near, far);
    };
    if (*high < 0.0)
        return tr(stem.feminine ? "{1} baissée de {2}" : "{1} baissé de {2}", name, range(-*high, -*low));
    if (*low > 0.0)
        return tr(stem.feminine ? "{1} montée de {2}" : "{1} monté de {2}", name, range(*low, *high));
    return tr(stem.feminine ? "{1} réglée de {2} à +{3} dB" : "{1} réglé de {2} à +{3} dB",
              name,
              written(*low),
              written(*high));
}

[[nodiscard]] std::string joined(const std::vector<std::string>& parts, const std::string& between)
{
    std::string all;
    for (const auto& part : parts)
        all += (all.empty() ? "" : between) + part;
    return all;
}

// How far towards the reference, in words: the brief's « amount », 0 to 1.
[[nodiscard]] std::string amountWord(double amount)
{
    if (amount < 0.42)
        return tr("au tiers du chemin");
    if (amount < 0.6)
        return tr("à mi-chemin");
    if (amount < 0.9)
        return tr("aux deux tiers du chemin");
    return tr("jusqu'à elle");
}

// What makes a group of the detail: a stem and the kinds of settings its strips receive.
struct Key
{
    std::size_t stem{0};
    std::set<Kind> kinds;
    friend bool operator==(const Key&, const Key&) = default;
};

} // namespace

std::size_t Summary::sentences() const
{
    std::size_t count = 0;
    for (const auto& group : groups)
        count += group.said.size();
    return count;
}

std::string plain(std::string sentence)
{
    // A model asked in English writes in English: each language has its own forms.
    const auto french = language() == Language::french;
    // « avec un amount de 0,5 » first: its number is not a level.
    static const std::regex amount{
        french ? R"((?:avec )?(?:un |une |l'|d')?amount (?:de |à |= ?)?(\d(?:[.,]\d+)?))"
               : R"((?:with )?(?:an |the )?amount (?:of |at |to |= ?)?(\d(?:[.,]\d+)?))"};
    for (std::smatch found; std::regex_search(sentence, found, amount);)
    {
        auto number = found[1].str();
        std::replace(number.begin(), number.end(), ',', '.');
        sentence.replace(static_cast<std::size_t>(found.position(0)),
                         static_cast<std::size_t>(found.length(0)),
                         amountWord(std::stod(number)));
    }
    static const std::regex amountAlone{R"(\bamount\b)"};
    sentence = std::regex_replace(sentence, amountAlone, std::string{tr("part du chemin")});

    // Built once: a sentence is read on the message thread, and a regex is slow to build.
    struct Words
    {
        std::regex named; // « Le groupe other », « le stem « drums » »: the stem itself, said once
        std::regex bare;
    };
    static const auto words = [french]
    {
        std::array<Words, stems.size()> made;
        for (std::size_t index = 0; index < stems.size(); ++index)
        {
            const std::string key{stems[index].key};
            made[index] = {std::regex{french
                                          ? "\\b([Ll])(?:e groupe|e stem|es) (?:« ?)?" + key + "\\b(?: ?»)?"
                                          : "\\b([Tt])he (?:“|\")?" + key + "(?:”|\")? (?:group|stem)\\b"},
                           std::regex{"\\b" + key + "\\b"}};
        }
        return made;
    }();
    for (std::size_t index = 0; index < stems.size(); ++index)
    {
        const std::string name = tr(stems[index].name);
        // « $1 » keeps the capital: « Le groupe other » is « Le reste », « le groupe other » « le reste ».
        sentence = std::regex_replace(sentence, words[index].named, "$1" + name.substr(1));
    }
    if (!french) // “drums”, “bass”, “vocals” are the words themselves, and “other” is any word
        return capitalised(std::move(sentence));

    // The bare words only outside « … »: between quotes stands a name of the person's (« sub bass »).
    constexpr std::string_view opening{"«"};
    constexpr std::string_view closing{"»"};
    std::string out;
    for (std::size_t at = 0;;)
    {
        const auto open = sentence.find(opening, at);
        auto piece = sentence.substr(at, open == std::string::npos ? std::string::npos : open - at);
        for (std::size_t index = 0; index < stems.size(); ++index)
            piece = std::regex_replace(piece, words[index].bare, std::string{tr(stems[index].name)});
        out += piece;
        if (open == std::string::npos)
            break;
        const auto close = sentence.find(closing, open);
        if (close == std::string::npos)
        {
            out += sentence.substr(open);
            break;
        }
        at = close + closing.size();
        out += sentence.substr(open, at - open);
    }
    return capitalised(std::move(out));
}

Summary
of(const domain::mix::Proposal& proposal, const domain::mix::Brief* brief, const std::string& masterSentence)
{
    Summary summary;
    summary.master = masterSentence;
    summary.settings = masterSentence.empty() ? 0 : 1;

    const auto master = domain::ProjectState::masterTrackId();
    std::array<std::vector<double>, stems.size()> deltas;
    std::size_t panned = 0;
    std::set<domain::TrackId> equalised;
    std::set<domain::TrackId> compressed;
    std::set<domain::TrackId> reverbed;
    std::set<domain::TrackId> echoed;
    std::vector<std::string> ducked;

    // The groups: a stem and the kinds its strips receive, in the order the proposal first names them.
    std::vector<domain::TrackId> order;
    std::map<domain::TrackId, Key> keys;

    for (const auto& change : proposal.changes)
    {
        if (change.track == master)
            continue;
        ++summary.settings;
        const auto* strip = stripOf(brief, change.track);
        const auto stem = stemOf(strip);
        if (keys.find(change.track) == keys.end())
        {
            order.push_back(change.track);
            keys[change.track].stem = stem;
        }
        keys[change.track].kinds.insert(change.kind);

        const auto name = [&](domain::TrackId track)
        {
            const auto* named = stripOf(brief, track);
            return named != nullptr ? domain::quoted(named->name) : tr("une piste");
        };
        switch (change.kind)
        {
        case Kind::volume:
            if (strip != nullptr && std::abs(change.value - strip->volumeDb) >= 0.05)
                deltas[stem].push_back(change.value - strip->volumeDb);
            break;
        case Kind::pan:
            ++panned;
            break;
        case Kind::equaliser:
            equalised.insert(change.track);
            break;
        case Kind::compressor:
            compressed.insert(change.track);
            break;
        case Kind::sidechain:
            ducked.push_back(tr("{1} s'efface sous {2}", name(change.track), name(change.source)));
            break;
        case Kind::send:
            if (change.parameters.count("reverb") != 0)
                reverbed.insert(change.track);
            if (change.parameters.count("echo") != 0)
                echoed.insert(change.track);
            break;
        }
    }

    std::vector<std::string> levels;
    for (std::size_t stem = 0; stem < stems.size(); ++stem)
    {
        if (!deltas[stem].empty())
            levels.push_back(moved(stems[stem], deltas[stem]));
    }
    if (panned > 0)
        levels.push_back(tr("{1}{2<2| placée| placées} dans la largeur", tracksWord(panned), panned));
    if (!levels.empty())
        summary.levels = capitalised(joined(levels, ", ")) + ".";

    std::vector<std::string> colour;
    const auto on = [&](const std::set<domain::TrackId>& tracks, Said what)
    {
        if (!tracks.empty())
            colour.push_back(tr("{1} sur {2}", what, tracksWord(tracks.size())));
    };
    on(equalised, tr("un égaliseur"));
    on(compressed, tr("un compresseur"));
    for (const auto& duck : ducked)
        colour.push_back(duck);
    on(reverbed, tr("une réverbération"));
    on(echoed, tr("un écho"));
    if (!colour.empty())
        summary.colour = capitalised(joined(colour, domain::semicolon())) + ".";

    for (std::size_t stem = 0; stem < stems.size(); ++stem)
    {
        std::vector<Key> seen;
        for (const auto track : order)
        {
            const auto& key = keys[track];
            if (key.stem != stem || std::find(seen.begin(), seen.end(), key) != seen.end())
                continue;
            seen.push_back(key);
            Group group;
            for (const auto other : order)
            {
                if (keys[other] == key)
                    group.tracks.push_back(other);
            }
            for (const auto& change : proposal.changes)
            {
                if (std::find(group.tracks.begin(), group.tracks.end(), change.track) == group.tracks.end())
                    continue;
                auto said = plain(change.sentence);
                if (!said.empty() &&
                    std::find(group.said.begin(), group.said.end(), said) == group.said.end())
                    group.said.push_back(std::move(said));
            }
            const auto* strip = stripOf(brief, group.tracks.front());
            group.title = group.tracks.size() > 1
                              ? capitalised(tr(stems[stem].name)) + " · " + tracksWord(group.tracks.size())
                          : strip != nullptr ? strip->name
                                             : tr("Piste");
            summary.groups.push_back(std::move(group));
        }
    }
    if (!masterSentence.empty())
        summary.groups.push_back({"Master", {master}, {masterSentence}});
    return summary;
}

} // namespace daw::ui::mixsummary
