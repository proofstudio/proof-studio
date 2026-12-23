// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/domain/copilot/DoorTools.h"

#include "daw/domain/Numbers.h"
#include "daw/domain/Tr.h"
#include "daw/domain/base/Base.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <initializer_list>
#include <string>
#include <utility>

namespace daw::domain::copilot
{
namespace
{

template <typename IdType>
Result<std::optional<IdType>> optionalId(const Value& payload, std::string_view key)
{
    const auto* found = payload.find(key);
    if (found == nullptr || found->isNull())
        return std::optional<IdType>{};
    auto text = found->asString();
    if (!text)
        return fail(ErrorCode::invalidPayload, tr("{1} : un identifiant", key));
    auto parsed = IdType::parse(text.value());
    if (!parsed)
        return fail(parsed.error().code, std::string{key} + " : " + parsed.error().message);
    return std::optional<IdType>{parsed.value()};
}

Result<std::optional<double>> optionalNumber(const Value& payload, std::string_view key)
{
    const auto* found = payload.find(key);
    if (found == nullptr || found->isNull())
        return std::optional<double>{};
    auto number = found->asDouble();
    if (!number || !std::isfinite(number.value()))
        return fail(ErrorCode::invalidPayload, tr("{1} : un nombre", key));
    return std::optional<double>{number.value()};
}

// The words of a name, lowercase: « Open Hat 03.wav » is open, hat, 03, wav.
std::vector<std::string> wordsOf(std::string_view text)
{
    std::vector<std::string> words;
    std::string word;
    for (const auto character : text)
    {
        const auto byte = static_cast<unsigned char>(character);
        if (std::isalnum(byte) != 0)
            word.push_back(static_cast<char>(std::tolower(byte)));
        else if (!word.empty())
            words.push_back(std::exchange(word, {}));
    }
    if (!word.empty())
        words.push_back(word);
    return words;
}

// The part of a drum a row's channel plays: the role the person or sampler.add gave it, else a word of its
// name or of its sound's (« Kick », « OH 2.wav »). Nothing for a channel that plays no drum.
enum class Part
{
    kick,
    snare,
    hat,
    openHat,
    percussion
};

std::optional<Part> partOf(const Track& track)
{
    auto words = wordsOf(track.name);
    if (track.sample.has_value())
        for (auto& word : wordsOf(track.sample->name))
            words.push_back(std::move(word));
    const auto said = [&words](std::initializer_list<std::string_view> asked)
    {
        return std::any_of(words.begin(),
                           words.end(),
                           [&asked](const std::string& word)
                           { return std::find(asked.begin(), asked.end(), word) != asked.end(); });
    };
    const auto open = said({"open", "ouvert", "oh", "openhat"});

    if (track.role.has_value())
    {
        switch (*track.role)
        {
        case MixRole::kick:
            return Part::kick;
        case MixRole::snare:
            return Part::snare;
        case MixRole::hats:
            return open ? Part::openHat : Part::hat;
        case MixRole::percussion:
            return Part::percussion;
        case MixRole::bass:
        case MixRole::chords:
        case MixRole::melody:
        case MixRole::vocal:
        case MixRole::fx:
            return std::nullopt;
        }
    }
    if (said({"808", "bass", "basse", "sub"}))
        return std::nullopt;
    if (said({"kick", "kik", "bd"}))
        return Part::kick;
    if (said({"snare", "clap", "sd", "rim", "caisse"}))
        return Part::snare;
    if (open)
        return Part::openHat;
    if (said({"hat", "hats", "hh", "hihat", "hi", "charley", "ch"}))
        return Part::hat;
    if (said({"perc", "percs", "percussion", "shaker", "tom", "conga", "bongo", "cowbell"}))
        return Part::percussion;
    return std::nullopt;
}

std::string_view partName(Part part)
{
    switch (part)
    {
    case Part::kick:
        return "kick";
    case Part::snare:
        return "snare";
    case Part::hat:
        return "hats";
    case Part::openHat:
        return tr("charley ouvert");
    case Part::percussion:
        break;
    }
    return "perc";
}

std::string_view rowOf(const base::DrumPattern& drums, Part part)
{
    switch (part)
    {
    case Part::kick:
        return drums.kick;
    case Part::snare:
        return drums.snare;
    case Part::hat:
        return drums.hat;
    case Part::openHat:
        return drums.openHat;
    case Part::percussion:
        break;
    }
    return drums.percussion;
}

// The style as the model writes it, to the table's family.
struct Style
{
    const char* name;
    base::Family family;
};
constexpr std::array<Style, 8> styles{{{"trap", base::Family::trap},
                                       {"drill uk", base::Family::drill},
                                       {"drill fr", base::Family::drillFr},
                                       {"boom bap", base::Family::boomBap},
                                       {"afro", base::Family::afro},
                                       {"pop", base::Family::pop},
                                       {"lofi", base::Family::lofi},
                                       {"reggaeton", base::Family::reggaeton}}};

// [[start, length, pitch, velocity]] for readWrittenHits, from hits read by the starting drums' grammar.
Value notesOfHits(const std::vector<base::Hit>& hits, int pitch)
{
    Value::Array notes;
    notes.reserve(hits.size());
    for (const auto& hit : hits)
        notes.push_back(Value::array({Value{hit.beat},
                                      Value{std::max(hit.length, writtenShortestBeats)},
                                      Value{static_cast<std::int64_t>(pitch)},
                                      Value{static_cast<std::int64_t>(hit.velocity)}}));
    return Value::array(std::move(notes));
}

// A row of steps is the starting drums' own grammar, every bar of the same count.
Result<void> checkSteps(std::string_view steps, std::size_t perBar)
{
    std::size_t inBar = 0;
    int bar = 1;
    for (const auto step : steps)
    {
        if (step == '|')
        {
            if (inBar != perBar)
                return fail(ErrorCode::invalidPayload,
                            tr("steps : la mesure {1} a {2} cases, il en faut {3}", bar, inBar, perBar));
            inBar = 0;
            ++bar;
            continue;
        }
        if (std::string_view{"xo-rt."}.find(step) == std::string_view::npos)
            return fail(ErrorCode::invalidPayload,
                        tr("steps : la case « {1} » n'existe pas (x o - r t .)", std::string(1, step)));
        ++inBar;
    }
    if (inBar != perBar)
        return fail(ErrorCode::invalidPayload,
                    tr("steps : la mesure {1} a {2} cases, il en faut {3}", bar, inBar, perBar));
    return {};
}

Result<int> pitchOf(const ProjectState& state, const Value& payload, const Clip& clip)
{
    if (const auto* found = payload.find("pitch"); found != nullptr && !found->isNull())
    {
        auto pitch = found->asInt();
        if (!pitch || pitch.value() < Note::lowestPitch || pitch.value() > Note::highestPitch)
            return fail(ErrorCode::invalidPayload, tr("pitch : un entier de 0 à 127"));
        return static_cast<int>(pitch.value());
    }
    const auto* track = state.findTrack(clip.trackId);
    return track != nullptr ? track->channelPitch : 60;
}

Result<bool> replaceOf(const Value& payload)
{
    const auto* found = payload.find("replace");
    if (found == nullptr || found->isNull())
        return true;
    auto replace = found->asBool();
    if (!replace)
        return fail(ErrorCode::invalidPayload, tr("replace : vrai ou faux"));
    return replace.value();
}

Result<std::optional<int>> intOf(const Value& payload, std::string_view key, int lowest, int highest)
{
    const auto* found = payload.find(key);
    if (found == nullptr || found->isNull())
        return std::optional<int>{};
    auto value = found->asInt();
    if (!value || value.value() < lowest || value.value() > highest)
        return fail(ErrorCode::invalidPayload, tr("{1} : un entier de {2} à {3}", key, lowest, highest));
    return std::optional<int>{static_cast<int>(value.value())};
}

Result<std::optional<double>> swingOf(const Value& payload)
{
    auto swing = optionalNumber(payload, "swing");
    if (!swing)
        return swing.error();
    if (swing.value().has_value() && (*swing.value() < 0.0 || *swing.value() > 0.5))
        return fail(ErrorCode::invalidPayload, tr("swing : de 0 à 0,5"));
    return swing;
}

} // namespace

Result<SampleSet> readSampleSet(const ProjectState& state, const Value& payload)
{
    SampleSet out{};
    auto trackId = optionalId<TrackId>(payload, "trackId");
    if (!trackId)
        return trackId.error();
    auto clipId = optionalId<AudioClipId>(payload, "clipId");
    if (!clipId)
        return clipId.error();
    if (trackId.value().has_value() == clipId.value().has_value())
        return fail(ErrorCode::invalidPayload, tr("trackId d'un canal sampler, ou clipId d'un clip audio"));

    const SampleRef* sample = nullptr;
    if (trackId.value().has_value())
    {
        const auto* track = state.findTrack(*trackId.value());
        if (track == nullptr)
            return fail(ErrorCode::notFound, tr("trackId : aucun canal de ce nom"));
        if (!track->sample.has_value())
            return fail(ErrorCode::notFound, tr("trackId : ce canal ne joue pas de son (sampler.add)"));
        sample = &*track->sample;
        out.trackId = trackId.value();
    }
    else
    {
        const auto* clip = state.findAudioClip(*clipId.value());
        if (clip == nullptr)
            return fail(ErrorCode::notFound, tr("clipId : aucun clip audio de ce nom"));
        sample = &clip->sample;
        out.clipId = clipId.value();
    }

    // The fields given, over the edit as it is: the page changes one field at a time, the others stay.
    auto merged = sample->editOrNeutral().toValue();
    for (const auto* key : {"startSeconds",
                            "endSeconds",
                            "fadeInSeconds",
                            "fadeOutSeconds",
                            "reverse",
                            "normalize",
                            "stretch",
                            "ratio",
                            "sampleBpm"})
        if (const auto* found = payload.find(key); found != nullptr && !found->isNull())
            static_cast<void>(merged.set(key, *found));

    // The page's pitch: semitones and cents, one number of cents in the edit.
    auto semitones = optionalNumber(payload, "semitones");
    auto cents = optionalNumber(payload, "cents");
    if (!semitones || !cents)
        return fail(ErrorCode::invalidPayload, tr("semitones et cents : des nombres"));
    if (semitones.value().has_value() || cents.value().has_value())
    {
        const auto now = sample->editOrNeutral().pitchCents;
        const auto wholeNow = std::round(now / 100.0);
        const auto whole = semitones.value().value_or(wholeNow);
        if (std::abs(whole - std::round(whole)) > 1e-9)
            return fail(ErrorCode::invalidPayload, tr("semitones : un nombre entier de demi-tons"));
        const auto fine = cents.value().value_or(now - wholeNow * 100.0);
        static_cast<void>(merged.set("pitchCents", Value{std::round(whole) * 100.0 + fine}));
    }

    auto edit = sample::SampleEdit::fromValue(merged);
    if (!edit)
        return edit.error();
    if (auto valid = edit.value().validate(sample->seconds); !valid)
        return valid.error();
    out.edit = edit.value();
    return out;
}

Result<WrittenNotes> readDrumsWrite(const ProjectState& state, const Value& payload)
{
    auto clipText = payload.stringAt("clipId");
    if (!clipText)
        return clipText.error();
    auto clipId = ClipId::parse(clipText.value());
    if (!clipId)
        return fail(clipId.error().code, "clipId : " + clipId.error().message);
    const auto* clip = state.findClip(clipId.value());
    if (clip == nullptr)
        return fail(ErrorCode::notFound, tr("clipId : aucune ligne de ce nom dans le projet"));

    auto pitch = pitchOf(state, payload, *clip);
    if (!pitch)
        return pitch.error();
    auto replace = replaceOf(payload);
    if (!replace)
        return replace.error();

    const auto* steps = payload.find("steps");
    const auto* hits = payload.find("hits");
    const bool hasSteps = steps != nullptr && !steps->isNull();
    const bool hasHits = hits != nullptr && !hits->isNull();
    if (hasSteps == hasHits)
        return fail(ErrorCode::invalidPayload, tr("steps ou hits, l'un des deux"));

    Value notes;
    if (hasSteps)
    {
        auto row = steps->asString();
        if (!row || row.value().empty())
            return fail(ErrorCode::invalidPayload, tr("steps : une chaîne de cases, x o - r t . et |"));
        // shortcut: steps read bars of four beats (the starting drums'); another time signature writes hits.
        if (std::abs(state.beatsPerBar() - 4.0) > 1e-9)
            return fail(ErrorCode::invalidPayload,
                        tr("steps : seulement en 4/4 ; dans cette mesure, écris les coups avec hits"));
        auto grid = payload.stringAt("grid");
        const auto triplets = grid && grid.value() == "1/16T";
        if (grid && grid.value() != "1/16" && !triplets)
            return fail(ErrorCode::invalidPayload, tr("grid : 1/16 ou 1/16T"));
        if (auto checked = checkSteps(row.value(), triplets ? 24u : 16u); !checked)
            return checked.error();
        auto swing = swingOf(payload);
        if (!swing)
            return swing.error();
        auto bars = intOf(payload, "bars", 1, writtenBarsLimit);
        if (!bars)
            return bars.error();
        const auto read = base::hitsOf(row.value(),
                                       triplets ? 0.0 : swing.value().value_or(0.0),
                                       bars.value().value_or(base::barsOf(row.value())),
                                       triplets ? 1.0 / 6.0 : 0.25);
        if (read.empty())
            return fail(ErrorCode::invalidPayload, tr("steps : aucun coup (des x, o, -, r ou t)"));
        notes = notesOfHits(read, pitch.value());
    }
    else
    {
        const auto* items = hits->asArray();
        if (items == nullptr)
            return fail(ErrorCode::invalidPayload, tr("hits : une liste de [début, vélocité]"));
        Value::Array written;
        for (std::size_t index = 0; index < items->size(); ++index)
        {
            const auto* fields = (*items)[index].asArray();
            if (fields == nullptr || fields->size() != 2)
                return fail(ErrorCode::invalidPayload,
                            tr("hits[{1}] : deux nombres, [début, vélocité]", index));
            written.push_back(Value::array(
                {(*fields)[0], Value{0.25}, Value{static_cast<std::int64_t>(pitch.value())}, (*fields)[1]}));
        }
        notes = Value::array(std::move(written));
    }

    auto line = Value::object({{"clipId", Value{clipText.value()}},
                               {"notes", std::move(notes)},
                               {"replace", Value{replace.value()}}});
    return readWrittenHits(state, line);
}

std::vector<std::string> drumStyles()
{
    std::vector<std::string> names;
    for (const auto& style : styles)
        names.emplace_back(style.name);
    return names;
}

Result<StyledDrums> readDrumsStyle(const ProjectState& state, const Value& payload)
{
    auto patternId = optionalId<PatternId>(payload, "patternId");
    if (!patternId)
        return patternId.error();
    if (!patternId.value().has_value())
        return fail(ErrorCode::invalidPayload, tr("patternId : le pattern où écrire"));
    const auto* pattern = state.findPattern(*patternId.value());
    if (pattern == nullptr)
        return fail(ErrorCode::notFound, tr("patternId : aucun pattern de ce nom"));

    auto asked = payload.stringAt("style");
    if (!asked)
        return fail(ErrorCode::invalidPayload, tr("style : un des styles de la table"));
    const auto style = std::find_if(
        styles.begin(), styles.end(), [&asked](const Style& one) { return asked.value() == one.name; });
    if (style == styles.end())
        return fail(ErrorCode::invalidPayload, tr("style : « {1} » n'est pas dans la table", asked.value()));

    auto variant = intOf(payload, "variant", 1, 2);
    if (!variant)
        return variant.error();
    std::vector<const base::DrumPattern*> ofStyle;
    for (const auto* table : {&base::startingDrums(), &base::doorDrums()})
        for (const auto& drums : *table)
            if (drums.family == style->family)
                ofStyle.push_back(&drums);
    const auto chosen = static_cast<std::size_t>(variant.value().value_or(1) - 1);
    if (chosen >= ofStyle.size())
        return fail(ErrorCode::notFound, tr("variant : ce style n'a pas cette batterie"));
    const auto& drums = *ofStyle[chosen];

    auto swing = swingOf(payload);
    if (!swing)
        return swing.error();
    auto bars = intOf(payload, "bars", 1, writtenBarsLimit);
    if (!bars)
        return bars.error();
    if (std::abs(state.beatsPerBar() - 4.0) > 1e-9)
        return fail(ErrorCode::invalidPayload, tr("les batteries de la table sont en 4/4"));

    StyledDrums out{};
    out.name = std::string{drums.name};
    for (const auto& clip : pattern->clips)
    {
        const auto* track = state.findTrack(clip.trackId);
        const auto part = track != nullptr ? partOf(*track) : std::nullopt;
        if (!part.has_value())
            continue;
        const auto row = rowOf(drums, *part);
        if (row.empty())
            continue;
        const auto hits = base::hitsOf(
            row, swing.value().value_or(drums.swing), bars.value().value_or(base::barsOf(drums.kick)));
        if (hits.empty())
            continue;
        auto line = Value::object({{"clipId", Value{clip.id.toString()}},
                                   {"notes", notesOfHits(hits, track->channelPitch)},
                                   {"replace", Value{true}}});
        auto written = readWrittenHits(state, line);
        if (!written)
            return fail(written.error().code, track->name + colon() + written.error().message);
        out.rows.push_back(std::move(written).value());
        out.parts.push_back(tr("{1} sur « {2} »", partName(*part), track->name));
    }
    if (out.rows.empty())
        return fail(ErrorCode::notFound,
                    tr("aucune ligne de ce pattern ne joue une partie de batterie : donne un rôle aux canaux "
                       "(sampler.add role, ou track.set_role) ou un nom qui la dit (Kick, Snare, Hats…)"));
    return out;
}

Result<std::vector<std::unique_ptr<Command>>>
readHumanize(const ProjectState& state, const Value& payload, std::uint64_t seed)
{
    auto clipId = optionalId<ClipId>(payload, "clipId");
    if (!clipId)
        return clipId.error();
    auto patternId = optionalId<PatternId>(payload, "patternId");
    if (!patternId)
        return patternId.error();
    if (clipId.value().has_value() == patternId.value().has_value())
        return fail(ErrorCode::invalidPayload, tr("clipId d'une ligne, ou patternId d'un pattern"));

    auto amount = optionalNumber(payload, "amount");
    if (!amount)
        return amount.error();
    if (amount.value().has_value() && (*amount.value() < 0.0 || *amount.value() > 1.0))
        return fail(ErrorCode::invalidPayload, tr("amount : de 0 à 1"));

    std::optional<humanize::Feel> feel;
    if (const auto word = payload.stringAt("feel"); word)
    {
        constexpr std::array<std::pair<std::string_view, humanize::Feel>, 7> feels{
            {{"kick", humanize::Feel::kick},
             {"snare", humanize::Feel::snare},
             {"hats", humanize::Feel::hats},
             {"percussion", humanize::Feel::percussion},
             {"bass", humanize::Feel::bass},
             {"chords", humanize::Feel::chords},
             {"melody", humanize::Feel::melody}}};
        const auto found = std::find_if(
            feels.begin(), feels.end(), [&word](const auto& one) { return one.first == word.value(); });
        if (found == feels.end())
            return fail(ErrorCode::invalidPayload, tr("feel : « {1} » n'est pas un jeu connu", word.value()));
        feel = found->second;
    }

    std::vector<ClipId> rows;
    if (clipId.value().has_value())
    {
        if (state.findClip(*clipId.value()) == nullptr || !state.patternOfClip(*clipId.value()))
            return fail(ErrorCode::notFound, tr("clipId : aucune ligne de pattern de ce nom"));
        rows.push_back(*clipId.value());
    }
    else
    {
        const auto* pattern = state.findPattern(*patternId.value());
        if (pattern == nullptr)
            return fail(ErrorCode::notFound, tr("patternId : aucun pattern de ce nom"));
        for (const auto& clip : pattern->clips)
            rows.push_back(clip.id);
    }

    std::vector<std::unique_ptr<Command>> commands;
    for (const auto row : rows)
        for (auto& command : humanize::rowCommands(
                 state, row, {}, feel, amount.value().value_or(humanize::defaultAmount), seed))
            commands.push_back(std::move(command));
    if (commands.empty())
        return fail(ErrorCode::invalidArgument, tr("rien à humaniser : ces lignes n'ont pas de notes"));
    return commands;
}

} // namespace daw::domain::copilot
