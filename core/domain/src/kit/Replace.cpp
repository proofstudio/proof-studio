// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/domain/kit/Replace.h"

#include "daw/domain/Numbers.h"
#include "daw/domain/Tr.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <iterator>
#include <optional>
#include <utility>

namespace daw::domain::kit
{
namespace
{

std::string hertz(double hz)
{
    return hz >= 1000.0 ? written(hz / 1000.0, 1) + " kHz" : written(std::round(hz / 10.0) * 10.0, 0) + " Hz";
}

std::string duration(double seconds)
{
    return seconds >= 1.0 ? written(seconds, 1) + " s" : written(std::round(seconds * 1000.0), 0) + " ms";
}

// The steps: heard, and near.
constexpr double brightMin = 1.15;
constexpr double brightMax = 2.0;
constexpr double lengthShare = 0.15;
constexpr double tailShare = 0.20;
constexpr double timeAtLeast = 0.020;
constexpr double crestMin = 2.0;
constexpr double crestMax = 8.0;
constexpr long pitchMin = 1;
constexpr long pitchMax = 7;
constexpr double highsMore = 0.02; // « no more highs », for a softer sound

// The measures a step is about, left out of the distance that ranks.
namespace measure
{
constexpr unsigned centroid = 1U;
constexpr unsigned length = 2U;
constexpr unsigned tail = 4U;
constexpr unsigned crest = 8U;
constexpr unsigned highs = 16U;
} // namespace measure

struct Step
{
    double size{0.0}; // 1 at the smallest step heard
    std::string said;
    unsigned measured{0};
};

std::optional<Step>
brightness(double from, double to, bool brighter, bool bounded, const std::string& before = {})
{
    if (from <= 0.0 || to <= 0.0)
        return std::nullopt;
    const auto ratio = brighter ? to / from : from / to;
    if (ratio < brightMin || (bounded && ratio > brightMax))
        return std::nullopt;
    return Step{std::log(ratio) / std::log(brightMin),
                tr(brighter ? "{1}{2} plus clair" : "{1}{2} plus sombre", before, hertz(std::abs(to - from))),
                measure::centroid | measure::highs};
}

std::optional<Step> lengthStep(double from, double to, bool shorter, bool bounded)
{
    const auto change = shorter ? from - to : to - from;
    const auto least = std::max(lengthShare * from, timeAtLeast);
    if (change < least || (bounded && (shorter ? to < 0.5 * from : to > 2.0 * from)))
        return std::nullopt;
    return Step{
        change / least, tr(shorter ? "{1} plus court" : "{1} plus long", duration(change)), measure::length};
}

std::optional<Step>
semitoneStep(double fromHz, double toHz, bool lower, bool bounded, const std::string& after)
{
    if (fromHz <= 0.0 || toHz <= 0.0)
        return std::nullopt;
    const auto moved = (lower ? -12.0 : 12.0) * std::log2(toHz / fromHz);
    // A quarter tone around the bounds, no more: half a semitone is not one (and would say « do → do »).
    if (moved < static_cast<double>(pitchMin) - 0.25 ||
        (bounded && moved > static_cast<double>(pitchMax) + 0.25))
        return std::nullopt;
    const auto steps = std::lround(moved);
    return Step{
        moved,
        tr(lower ? "{1}{3| demi-ton| demi-tons} plus grave{2}" : "{1}{3| demi-ton| demi-tons} plus aigu{2}",
           written(static_cast<double>(steps), 0),
           after,
           steps),
        0U};
}

std::optional<Step>
pitchStep(const Features& from, const Features& to, std::optional<Role> role, bool lower, bool bounded)
{
    if (from.pitched)
    {
        if (!to.pitched)
            return std::nullopt;
        return semitoneStep(from.pitchHz,
                            to.pitchHz,
                            lower,
                            bounded,
                            " (" + noteName(from.pitchClass) + " → " + noteName(to.pitchClass) + ")");
    }
    if (role == Role::kick && from.lowPeakHz > 0.0)
        return semitoneStep(from.lowPeakHz,
                            to.lowPeakHz,
                            lower,
                            bounded,
                            tr(" (le grave de {1} à {2})", hertz(from.lowPeakHz), hertz(to.lowPeakHz)));
    return brightness(from.centroidHz, to.centroidHz, !lower, bounded, tr("sans hauteur : "));
}

std::optional<Step>
stepOf(Word word, const Features& from, const Features& to, std::optional<Role> role, bool bounded)
{
    switch (word)
    {
    case Word::brighter:
    case Word::darker:
        return brightness(from.centroidHz, to.centroidHz, word == Word::brighter, bounded);
    case Word::shorter:
    case Word::longer:
        return lengthStep(from.lengthSeconds, to.lengthSeconds, word == Word::shorter, bounded);
    case Word::lower:
    case Word::higher:
        return pitchStep(from, to, role, word == Word::lower, bounded);
    case Word::softer:
    {
        const auto less = from.crestDb - to.crestDb;
        if (less < crestMin || (bounded && less > crestMax) || to.highShare > from.highShare + highsMore)
            return std::nullopt;
        return Step{
            less / crestMin, tr("plus doux : {1} dB de crête en moins", written(less, 1)), measure::crest};
    }
    case Word::drier:
    {
        const auto less = from.tailSeconds - to.tailSeconds;
        if (less < std::max(tailShare * from.tailSeconds, timeAtLeast) ||
            (bounded && to.tailSeconds < 0.5 * from.tailSeconds))
            return std::nullopt;
        return Step{less / std::max(tailShare * from.tailSeconds, timeAtLeast),
                    tr("plus sec : {1} de queue en moins", duration(less)),
                    measure::tail};
    }
    case Word::alike:
        return Step{};
    }
    return std::nullopt;
}

// The other difference a proposal is heard by, the largest past its own
// smallest step; nothing when none is heard.
std::optional<std::string> heardBesides(const Features& from, const Features& to, unsigned measured)
{
    std::optional<std::pair<double, std::string>> loudest;
    const auto keep = [&loudest](double size, std::string said)
    {
        if (size >= 1.0 && (!loudest || size > loudest->first))
            loudest = std::pair{size, std::move(said)};
    };
    if ((measured & measure::centroid) == 0U && from.centroidHz > 0.0 && to.centroidHz > 0.0)
    {
        const auto brighter = to.centroidHz >= from.centroidHz;
        const auto ratio = brighter ? to.centroidHz / from.centroidHz : from.centroidHz / to.centroidHz;
        keep(std::log(ratio) / std::log(brightMin),
             tr(brighter ? "{1} plus clair" : "{1} plus sombre",
                hertz(std::abs(to.centroidHz - from.centroidHz))));
    }
    if ((measured & measure::length) == 0U)
    {
        const auto change = to.lengthSeconds - from.lengthSeconds;
        keep(std::abs(change) / std::max(lengthShare * from.lengthSeconds, timeAtLeast),
             tr(change < 0.0 ? "{1} plus court" : "{1} plus long", duration(std::abs(change))));
    }
    if ((measured & measure::tail) == 0U)
    {
        const auto change = to.tailSeconds - from.tailSeconds;
        keep(std::abs(change) / std::max(tailShare * from.tailSeconds, timeAtLeast),
             tr(change < 0.0 ? "{1} de queue en moins" : "{1} de queue en plus", duration(std::abs(change))));
    }
    if ((measured & measure::crest) == 0U)
    {
        const auto change = to.crestDb - from.crestDb;
        keep(std::abs(change) / crestMin,
             tr(change < 0.0 ? "{1} dB de crête en moins" : "{1} dB de crête en plus",
                written(std::abs(change), 1)));
    }
    if (!loudest)
        return std::nullopt;
    return loudest->second;
}

// What ranks: the measures, the durations and the frequencies in logarithm.
constexpr std::size_t dimensions = 7;
using Profile = std::array<double, dimensions>;
constexpr std::array<unsigned, dimensions> measureOf{
    measure::centroid, measure::length, measure::tail, measure::crest, 0U, 0U, measure::highs};

Profile profileOf(const Features& f)
{
    return {std::log(std::max(f.centroidHz, 1.0)),
            std::log(f.lengthSeconds + 0.001),
            std::log(f.tailSeconds + 0.001),
            f.crestDb,
            std::log(f.attackMs + 0.1),
            f.width,
            f.highShare};
}

bool sameSound(const Features& a, const Features& b)
{
    const auto equal = [](double x, double y)
    { return std::abs(x - y) <= 1e-9 * std::max(1.0, std::abs(x)); };
    return equal(a.seconds, b.seconds) && equal(a.lengthSeconds, b.lengthSeconds) &&
           equal(a.attackMs, b.attackMs) && equal(a.tailSeconds, b.tailSeconds) &&
           equal(a.peakDb, b.peakDb) && equal(a.rmsDb, b.rmsDb) && equal(a.crestDb, b.crestDb) &&
           equal(a.width, b.width) && equal(a.centroidHz, b.centroidHz) && equal(a.highShare, b.highShare) &&
           equal(a.pitchHz, b.pitchHz) && equal(a.lowPeakHz, b.lowPeakHz);
}

std::string together(const std::vector<std::string>& parts, const std::string& between)
{
    std::string said;
    for (const auto& part : parts)
        said += (said.empty() ? "" : between) + part;
    return said;
}

// The safe words, read in this order: a « moins » before the « plus » it
// would hide, a word before the refused one it contains (« moins agressif »).
struct Phrase
{
    std::string_view text;
    Word word;
};
constexpr std::array phrases{
    Phrase{"moins sombre", Word::brighter},
    Phrase{"moins mat", Word::brighter},
    Phrase{"moins clair", Word::darker},
    Phrase{"moins claire", Word::darker},
    Phrase{"moins brillant", Word::darker},
    Phrase{"moins brillante", Word::darker},
    Phrase{"moins long", Word::shorter},
    Phrase{"moins longue", Word::shorter},
    Phrase{"moins court", Word::longer},
    Phrase{"moins courte", Word::longer},
    Phrase{"moins aigu", Word::lower},
    Phrase{"moins aiguë", Word::lower},
    Phrase{"moins grave", Word::higher},
    Phrase{"moins agressif", Word::softer},
    Phrase{"moins agressive", Word::softer},
    Phrase{"moins dur", Word::softer},
    Phrase{"moins dure", Word::softer},
    Phrase{"moins de réverb", Word::drier},
    Phrase{"moins de reverb", Word::drier},
    Phrase{"moins de réverbération", Word::drier},
    Phrase{"sans réverb", Word::drier},
    Phrase{"sans reverb", Word::drier},
    Phrase{"moins de pièce", Word::drier},
    Phrase{"plus clair", Word::brighter},
    Phrase{"plus claire", Word::brighter},
    Phrase{"plus brillant", Word::brighter},
    Phrase{"plus brillante", Word::brighter},
    Phrase{"plus sombre", Word::darker},
    Phrase{"plus mat", Word::darker},
    Phrase{"plus mate", Word::darker},
    Phrase{"plus étouffé", Word::darker},
    Phrase{"plus étouffée", Word::darker},
    Phrase{"plus feutré", Word::darker},
    Phrase{"plus feutrée", Word::darker},
    Phrase{"plus court", Word::shorter},
    Phrase{"plus courte", Word::shorter},
    Phrase{"plus bref", Word::shorter},
    Phrase{"plus brève", Word::shorter},
    Phrase{"plus long", Word::longer},
    Phrase{"plus longue", Word::longer},
    Phrase{"plus grave", Word::lower},
    Phrase{"plus bas", Word::lower},
    Phrase{"plus basse", Word::lower},
    Phrase{"plus aigu", Word::higher},
    Phrase{"plus aiguë", Word::higher},
    Phrase{"plus haut", Word::higher},
    Phrase{"plus haute", Word::higher},
    Phrase{"plus doux", Word::softer},
    Phrase{"plus douce", Word::softer},
    Phrase{"plus sec", Word::drier},
    Phrase{"plus sèche", Word::drier},
    Phrase{"comme celui-ci", Word::alike},
    Phrase{"comme celui ci", Word::alike},
    Phrase{"comme lui", Word::alike},
    Phrase{"du même genre", Word::alike},
    Phrase{"dans le même genre", Word::alike},
    Phrase{"pareil", Word::alike},
    Phrase{"pareille", Word::alike},
    Phrase{"similaire", Word::alike},
    Phrase{"proche", Word::alike},
    // The same in English.
    Phrase{"less dark", Word::brighter},
    Phrase{"less dull", Word::brighter},
    Phrase{"brighter", Word::brighter},
    Phrase{"clearer", Word::brighter},
    Phrase{"more brilliant", Word::brighter},
    Phrase{"less bright", Word::darker},
    Phrase{"darker", Word::darker},
    Phrase{"duller", Word::darker},
    Phrase{"more muffled", Word::darker},
    Phrase{"less long", Word::shorter},
    Phrase{"shorter", Word::shorter},
    Phrase{"tighter", Word::shorter},
    Phrase{"less short", Word::longer},
    Phrase{"longer", Word::longer},
    Phrase{"less high", Word::lower},
    Phrase{"lower", Word::lower},
    Phrase{"deeper", Word::lower},
    Phrase{"less low", Word::higher},
    Phrase{"less deep", Word::higher},
    Phrase{"higher", Word::higher},
    Phrase{"less harsh", Word::softer},
    Phrase{"less aggressive", Word::softer},
    Phrase{"less hard", Word::softer},
    Phrase{"softer", Word::softer},
    Phrase{"gentler", Word::softer},
    Phrase{"less reverb", Word::drier},
    Phrase{"no reverb", Word::drier},
    Phrase{"without reverb", Word::drier},
    Phrase{"less room", Word::drier},
    Phrase{"drier", Word::drier},
    Phrase{"dryer", Word::drier},
    Phrase{"like this one", Word::alike},
    Phrase{"like that one", Word::alike},
    Phrase{"like this", Word::alike},
    Phrase{"same kind", Word::alike},
    Phrase{"similar", Word::alike},
    Phrase{"close", Word::alike},
    Phrase{"alike", Word::alike},
};

// Said, but not measured: refused, never guessed.
constexpr std::string_view refusedWords[]{
    "sale",      "vintage", "chaud",      "chaude",  "gras",       "grasse",   "lo-fi",
    "lofi",      "lo fi",   "analogique", "punchy",  "qui glisse", "agressif", "agressive",
    "organique", "moderne", "old school", "lourd",   "lourde",     "gros",     "grosse",
    "fat",       "crunchy", "propre",     "naturel", "naturelle",  "vivant",   "vivante",
    "froid",     "froide",  "épais",      "épaisse", "rond",       "ronde",    "dirty",
    "warm",      "analog",  "aggressive", "organic", "modern",     "heavy",    "big",
    "clean",     "natural", "live",       "cold",    "thick",      "round",    "sliding"};

// Not a request: the little words, and the names of what plays.
constexpr std::string_view plainWords[]{
    "un",      "une",      "le",      "la",        "les",     "l",      "des",      "du",       "de",
    "d",       "et",       "ou",      "en",        "plus",    "moins",  "très",     "tres",     "peu",
    "encore",  "avec",     "mais",    "je",        "j",       "veux",   "voudrais", "aimerais", "bien",
    "quelque", "chose",    "truc",    "que",       "qui",     "qu",     "c",        "est",      "ce",
    "cet",     "cette",    "ça",      "ca",        "me",      "moi",    "trouve",   "donne",    "mets",
    "autre",   "beaucoup", "trop",    "assez",     "version", "plutôt", "plutot",   "pas",      "son",
    "sons",    "sample",   "samples", "clap",      "claps",   "kick",   "kicks",    "snare",    "caisse",
    "claire",  "charley",  "hat",     "hats",      "808",     "basse",  "perc",     "percu",    "tom",
    "a",       "an",       "the",     "some",      "of",      "and",    "or",       "in",       "it",
    "its",     "s",        "m",       "but",       "with",    "more",   "less",     "much",     "very",
    "too",     "not",      "no",      "bit",       "little",  "i",      "want",     "would",    "like",
    "make",    "give",     "find",    "please",    "just",    "that",   "this",     "is",       "to",
    "be",      "my",       "another", "something", "one",     "sound",  "sounds",   "drum",     "bass",
    "hihat",   "hi-hat",   "open",    "closed",
};

// Lower case for ASCII and the accented capitals of Latin-1, punctuation to
// spaces (« », the typographic apostrophe), a space at each end.
std::string lowered(std::string_view text)
{
    std::string out{" "};
    for (std::size_t index = 0; index < text.size(); ++index)
    {
        const auto byte = static_cast<unsigned char>(text[index]);
        const auto next = index + 1 < text.size() ? static_cast<unsigned char>(text[index + 1]) : 0U;
        if (byte == 0xC2U && (next == 0xABU || next == 0xBBU || next == 0xA0U))
        {
            out += ' ';
            ++index;
        }
        else if (byte == 0xE2U && next == 0x80U && index + 2 < text.size())
        {
            out += ' ';
            index += 2;
        }
        else if (byte == 0xC3U && next >= 0x80U && next <= 0x9EU && next != 0x97U)
        {
            out += static_cast<char>(byte);
            out += static_cast<char>(next + 0x20U);
            ++index;
        }
        else if (byte >= 0x80U)
            out += static_cast<char>(byte);
        else if (std::isalnum(byte) != 0 || byte == '-')
            out += static_cast<char>(std::tolower(byte));
        else
            out += ' ';
    }
    out += ' ';
    std::string collapsed;
    for (const auto c : out)
        if (c != ' ' || collapsed.empty() || collapsed.back() != ' ')
            collapsed += c;
    return collapsed;
}

// Finds every « text » between spaces and blanks it out; where it was first,
// npos when it was not there.
std::size_t take(std::string& phrase, std::string_view text)
{
    const auto wanted = " " + std::string{text} + " ";
    auto first = std::string::npos;
    for (auto at = phrase.find(wanted); at != std::string::npos; at = phrase.find(wanted))
    {
        std::fill_n(phrase.begin() + static_cast<std::ptrdiff_t>(at) + 1, text.size(), ' ');
        first = std::min(first, at);
    }
    return first;
}

} // namespace

std::string_view nameOf(Word word) noexcept
{
    switch (word)
    {
    case Word::brighter:
        return tr("plus clair");
    case Word::darker:
        return tr("plus sombre");
    case Word::shorter:
        return tr("plus court");
    case Word::longer:
        return tr("plus long");
    case Word::lower:
        return tr("plus grave");
    case Word::higher:
        return tr("plus aigu");
    case Word::softer:
        return tr("plus doux");
    case Word::drier:
        return tr("plus sec");
    case Word::alike:
        return tr("comme celui-ci");
    }
    return "";
}

std::string_view tokenOf(Word word) noexcept
{
    switch (word)
    {
    case Word::brighter:
        return "brighter";
    case Word::darker:
        return "darker";
    case Word::shorter:
        return "shorter";
    case Word::longer:
        return "longer";
    case Word::lower:
        return "lower";
    case Word::higher:
        return "higher";
    case Word::softer:
        return "softer";
    case Word::drier:
        return "drier";
    case Word::alike:
        return "alike";
    }
    return "";
}

std::optional<Word> wordFromToken(std::string_view token) noexcept
{
    for (const auto word : {Word::brighter,
                            Word::darker,
                            Word::shorter,
                            Word::longer,
                            Word::lower,
                            Word::higher,
                            Word::softer,
                            Word::drier,
                            Word::alike})
        if (tokenOf(word) == token)
            return word;
    return std::nullopt;
}

Reading read(std::string_view text)
{
    Reading reading;
    auto phrase = lowered(text);
    // Said in the order of the phrase, each once.
    std::vector<std::pair<std::size_t, Word>> found;
    for (const auto& [said, word] : phrases)
        if (const auto at = take(phrase, said); at != std::string::npos)
            found.emplace_back(at, word);
    std::sort(found.begin(), found.end());
    for (const auto& entry : found)
        if (std::find(reading.words.begin(), reading.words.end(), entry.second) == reading.words.end())
            reading.words.push_back(entry.second);
    std::vector<std::pair<std::size_t, std::string_view>> refused;
    for (const auto word : refusedWords)
        if (const auto at = take(phrase, word); at != std::string::npos)
            refused.emplace_back(at, word);
    std::sort(refused.begin(), refused.end());
    for (const auto& entry : refused)
        reading.refused.emplace_back(entry.second);

    std::size_t start = 0;
    while ((start = phrase.find_first_not_of(' ', start)) != std::string::npos)
    {
        const auto end = phrase.find(' ', start);
        const auto token = phrase.substr(start, end - start);
        start = end;
        if (std::find(std::begin(plainWords), std::end(plainWords), token) == std::end(plainWords) &&
            std::find(reading.unknown.begin(), reading.unknown.end(), token) == reading.unknown.end())
            reading.unknown.push_back(token);
    }
    return reading;
}

Replacement replacements(const Features& current,
                         std::optional<Role> role,
                         const std::vector<Sample>& library,
                         const std::vector<Word>& words,
                         Bounds bounds)
{
    const bool bounded = bounds == Bounds::near;
    std::vector<Word> asked;
    for (const auto word : words)
        if (word != Word::alike && std::find(asked.begin(), asked.end(), word) == asked.end())
            asked.push_back(word);
    const bool alike = std::find(words.begin(), words.end(), Word::alike) != words.end();
    // A generated sound asked for no word is the role, nothing more: kept, said by what it is heard by.
    const bool any = !bounded && asked.empty() && !alike;
    if (asked.empty() && !alike && bounded)
        return {{}, tr("Aucun mot que je sache mesurer.")};

    constexpr std::array<std::pair<Word, Word>, 3> opposites{
        {{Word::brighter, Word::darker}, {Word::shorter, Word::longer}, {Word::lower, Word::higher}}};
    for (const auto& [one, other] : opposites)
        if (std::find(asked.begin(), asked.end(), one) != asked.end() &&
            std::find(asked.begin(), asked.end(), other) != asked.end())
            return {{},
                    tr("« {1} » et « {2} » se contredisent.",
                       std::string{nameOf(one)},
                       std::string{nameOf(other)})};

    std::vector<const Sample*> pool;
    for (const auto& sample : library)
        if ((!role || sample.role == *role) && !sameSound(sample.features, current))
            pool.push_back(&sample);
    const auto roleSaid = role ? quoted(nameOf(*role)) : std::string{};
    if (pool.empty())
        return {{},
                tr("Aucun autre {1} parmi tes samples mesurés.", (role ? roleSaid : std::string{tr("son")}))};

    // The spread of each measure among the samples of the role.
    Profile mean{};
    Profile spread{};
    for (const auto* sample : pool)
    {
        const auto profile = profileOf(sample->features);
        for (std::size_t d = 0; d < dimensions; ++d)
            mean[d] += profile[d] / static_cast<double>(pool.size());
    }
    for (const auto* sample : pool)
    {
        const auto profile = profileOf(sample->features);
        for (std::size_t d = 0; d < dimensions; ++d)
            spread[d] += (profile[d] - mean[d]) * (profile[d] - mean[d]) / static_cast<double>(pool.size());
    }
    for (auto& value : spread)
        value = std::sqrt(value);

    struct Ranked
    {
        double distance;
        double size;
        const Sample* sample;
        std::vector<std::string> said;
        unsigned measured;
    };
    std::vector<Ranked> ranked;
    const auto here = profileOf(current);
    for (const auto* sample : pool)
    {
        std::vector<std::string> said;
        unsigned measured = 0U;
        double size = 0.0;
        bool kept = true;
        for (const auto word : asked)
        {
            const auto step = stepOf(word, current, sample->features, role, bounded);
            if (!step)
            {
                kept = false;
                break;
            }
            said.push_back(step->said);
            measured |= step->measured;
            size += step->size;
        }
        if (!kept)
            continue;
        const auto there = profileOf(sample->features);
        double distance = 0.0;
        for (std::size_t d = 0; d < dimensions; ++d)
            if ((measureOf[d] & measured) == 0U && spread[d] > 1e-9)
                distance += (there[d] - here[d]) * (there[d] - here[d]) / (spread[d] * spread[d]);
        ranked.push_back({distance, size, sample, std::move(said), measured});
    }
    if (ranked.empty())
    {
        std::vector<std::string> names;
        for (const auto word : asked)
            names.emplace_back(nameOf(word));
        return {{},
                tr("Aucun {1}de tes samples n'est {2} d'un pas qui s'entend sans trop s'éloigner.",
                   (role ? roleSaid + " " : std::string{}),
                   together(names, tr(" et ")))};
    }
    std::sort(ranked.begin(),
              ranked.end(),
              [](const Ranked& a, const Ranked& b)
              {
                  if (a.distance != b.distance)
                      return a.distance < b.distance;
                  if (a.size != b.size)
                      return a.size < b.size;
                  return a.sample->path < b.sample->path;
              });
    // The nearest first, each next one only if it is heard apart from those before it.
    std::vector<Ranked*> chosen;
    for (auto& one : ranked)
    {
        if (chosen.size() == mostProposals)
            break;
        if (std::all_of(chosen.begin(),
                        chosen.end(),
                        [&one](const Ranked* before)
                        { return heardApart(before->sample->features, one.sample->features); }))
            chosen.push_back(&one);
    }
    // Written for the few kept: with no role, the ranking goes through a whole library.
    Replacement replacement;
    for (auto* kept : chosen)
    {
        auto& one = *kept;
        if (auto besides = heardBesides(current, one.sample->features, one.measured))
            one.said.push_back(std::move(*besides));
        else if (asked.empty())
            one.said.emplace_back(tr("presque le même"));
        if (asked.empty() && !any)
            one.said.insert(one.said.begin(), tr("le plus proche"));
        replacement.proposals.push_back({one.sample->path, together(one.said, " · ")});
    }
    return replacement;
}

bool heardApart(const Features& one, const Features& other)
{
    // A semitone, as semitoneStep hears one: two 808s on two notes are two sounds, and two kicks whose low
    // ends are a semitone apart (« plus grave » ranks kicks by it).
    const auto semitone = [](double a, double b) {
        return a > 0.0 && b > 0.0 &&
               std::abs(12.0 * std::log2(b / a)) >= static_cast<double>(pitchMin) - 0.25;
    };
    if ((one.pitched && other.pitched && semitone(one.pitchHz, other.pitchHz)) ||
        semitone(one.lowPeakHz, other.lowPeakHz))
        return true;
    return heardBesides(one, other, 0U).has_value() || heardBesides(other, one, 0U).has_value();
}

} // namespace daw::domain::kit
