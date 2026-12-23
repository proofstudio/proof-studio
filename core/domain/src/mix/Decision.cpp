// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/domain/mix/Decision.h"

#include "daw/domain/Numbers.h"
#include "daw/domain/Tr.h"
#include "daw/domain/commands/MixCommands.h"
#include "daw/domain/commands/PluginCommands.h"
#include "daw/domain/commands/SetTrackVolume.h"
#include "daw/domain/commands/TrackCommands.h"
#include "daw/domain/project/InternalEffects.h"

#include <algorithm>
#include <cmath>
#include <numeric>
#include <set>

namespace daw::domain::mix
{
namespace
{

using Kind = Change::Kind;

double clampTo(double value, double low, double high)
{
    return std::max(low, std::min(high, value));
}

std::string bandWord(std::size_t band)
{
    return bandName(band);
}

// Under this, on its hits, the kick does not stand over the bass and the bass
// is carved. On the known signals of --verify-mix the kick passes the
// bass by 1.3 dB before the mix.
constexpr double kickMarginDb = 6.0;
// A kick further than this under the margin it should have is out of reach: neither a duck of 6 dB nor a
// dip brings it out, and the bass would pump for nothing (the bench: 27.9 dB under).
constexpr double kickReachDb = 30.0;
// Under this share of its level in the side, a strip is dry and in the middle: a voice
// with its reverb printed, a stereo synth, stand above.
constexpr double drySideShare = 0.05;

// Without a reference, a fader moves only this far beyond where its role usually
// sits in this mix, and only to that edge: from one professional mix to
// another a stem already wanders 2.3 to 3.0 LU (the bench's witnesses), so a level
// table cannot say a song is off by less, and the rules moved 36 of 39 healthy tracks.
constexpr double levelToleranceDb = 6.0;

bool isDrum(MixRole role)
{
    return role == MixRole::kick || role == MixRole::snare || role == MixRole::hats ||
           role == MixRole::percussion;
}

bool staysCentred(MixRole role)
{
    return role == MixRole::kick || role == MixRole::bass || role == MixRole::vocal || role == MixRole::snare;
}

std::optional<MixRole> fromFamily(tidy::Family family)
{
    using tidy::Family;
    switch (family)
    {
    case Family::kick:
        return MixRole::kick;
    case Family::snare:
    case Family::clap:
        return MixRole::snare;
    case Family::hat:
        return MixRole::hats;
    case Family::percussion:
        return MixRole::percussion;
    case Family::bass:
        return MixRole::bass;
    case Family::chords:
    case Family::pad:
        return MixRole::chords;
    case Family::melody:
        return MixRole::melody;
    case Family::vocal:
        return MixRole::vocal;
    case Family::fx:
        return MixRole::fx;
    case Family::unknown:
        break;
    }
    return std::nullopt;
}

// Energy-weighted mean of the band indices: where a sound sits.
double centreOf(const StreamMeasure& measure)
{
    double weight = 0.0;
    double sum = 0.0;
    for (std::size_t band = 0; band < bandCount; ++band)
    {
        const auto power = std::pow(10.0, measure.bandsDb[band] / 10.0);
        weight += power;
        sum += power * static_cast<double>(band);
    }
    return weight > 0.0 ? sum / weight : 5.0;
}

// The fader a strip has once the proposal is kept: a sidechain hears its kick through that one.
double faderAfter(const Proposal& proposal, const Brief::Strip& strip)
{
    for (const auto& change : proposal.changes)
        if (change.kind == Kind::volume && change.track == strip.track)
            return change.value;
    return strip.volumeDb;
}

double peakTenMsDb(const StreamMeasure& measure)
{
    return measure.loudestTenMs > 0.0 ? 10.0 * std::log10(measure.loudestTenMs) : silenceDb;
}

std::size_t loudestBand(const StreamMeasure& measure)
{
    return static_cast<std::size_t>(std::distance(
        measure.bandsDb.begin(), std::max_element(measure.bandsDb.begin(), measure.bandsDb.end())));
}

// The level a role is placed at in the mix, post-fader, LUFS. A balance and
// not a loudness target: the master is not mastered.
double roleLevel(MixRole role)
{
    switch (role)
    {
    case MixRole::kick:
        return -16.0;
    case MixRole::snare:
        return -18.0;
    case MixRole::hats:
        return -26.0;
    case MixRole::percussion:
        return -24.0;
    case MixRole::bass:
        return -17.0;
    case MixRole::chords:
        return -22.0;
    case MixRole::melody:
        return -19.0;
    case MixRole::vocal:
        return -16.0;
    case MixRole::fx:
        return -26.0;
    }
    return -22.0;
}

// The crest a role wants, dB, over 10 ms windows; nothing: not compressed.
std::optional<double> roleCrest(MixRole role)
{
    switch (role)
    {
    case MixRole::kick:
    case MixRole::snare:
    case MixRole::percussion:
        return 12.0;
    case MixRole::bass:
        return 8.0;
    case MixRole::chords:
    case MixRole::melody:
        return 9.0;
    case MixRole::vocal:
        return 7.0;
    case MixRole::hats:
    case MixRole::fx:
        break;
    }
    return std::nullopt;
}

double roleAttack(MixRole role)
{
    if (isDrum(role))
        return 15.0;
    if (role == MixRole::bass)
        return 5.0;
    if (role == MixRole::vocal)
        return 3.0;
    return 10.0;
}

double roleHighPass(MixRole role)
{
    switch (role)
    {
    case MixRole::kick:
    case MixRole::bass:
        return 30.0;
    case MixRole::snare:
        return 120.0;
    case MixRole::hats:
        return 300.0;
    case MixRole::vocal:
        return 90.0;
    case MixRole::percussion:
    case MixRole::chords:
    case MixRole::melody:
    case MixRole::fx:
        return 150.0;
    }
    return 100.0;
}

// The number a measure holds under a name of the evidence vocabulary.
std::optional<double> measured(const Brief& brief, const Brief::Strip& strip, const std::string& name)
{
    const auto& m = strip.measure;
    if (name == "lufs")
        return m.integratedLufs;
    if (name == "crest")
        return m.crestDb;
    if (name == "truePeak")
        return m.truePeakDb;
    if (name == "correlation")
        return m.correlation;
    if (name == "active")
        return m.activeShare * 100.0;
    if (name == "side")
        return std::round(m.sideShare * 100.0) / 100.0;
    if (name == "peak10ms")
        return peakTenMsDb(m);
    if (name.starts_with("bands."))
    {
        const auto band = static_cast<std::size_t>(std::stoul(name.substr(6)));
        return band < bandCount ? std::optional<double>{m.bandsDb[band]} : std::nullopt;
    }
    // Where a stem of the mix stands, and where the reference has it, as the brief gives them.
    if (name.starts_with("target.balance."))
    {
        const auto found = brief.target.balanceDb.find(name.substr(15));
        return found != brief.target.balanceDb.end()
                   ? std::optional<double>{std::round(found->second * 10.0) / 10.0}
                   : std::nullopt;
    }
    if (name.starts_with("balance."))
    {
        const auto now = brief.balance();
        const auto found = now.find(name.substr(8));
        return found != now.end() ? std::optional<double>{std::round(found->second * 10.0) / 10.0}
                                  : std::nullopt;
    }
    if (name.starts_with("overlap."))
    {
        // overlap.<band>.<track>: the share, in percent, of the time both play.
        const auto dot = name.find('.', 8);
        if (dot == std::string::npos)
            return std::nullopt;
        const auto band = static_cast<std::size_t>(std::stoul(name.substr(8, dot - 8)));
        const auto other = TrackId::parse(name.substr(dot + 1));
        if (!other)
            return std::nullopt;
        std::size_t self = brief.strips.size();
        std::size_t with = brief.strips.size();
        for (std::size_t index = 0; index < brief.strips.size(); ++index)
        {
            if (brief.strips[index].track == strip.track)
                self = index;
            if (brief.strips[index].track == other.value())
                with = index;
        }
        for (const auto& overlap : brief.overlaps)
        {
            const bool pair = (overlap.first == self && overlap.second == with) ||
                              (overlap.first == with && overlap.second == self);
            // In whole percents, as the brief gives it and the rules cite it (compared to the
            // tenth, two thirds of what a model proposed at the first round was refused for citing it).
            if (pair && overlap.band == band)
                return std::round(overlap.share * 100.0);
        }
        return std::nullopt;
    }
    if (name.starts_with("margin."))
    {
        // margin.<band>.<track>: how far the kick stands over the bass on its
        // hits, dB, cited from either of the two.
        const auto dot = name.find('.', 7);
        if (dot == std::string::npos)
            return std::nullopt;
        const auto band = static_cast<std::size_t>(std::stoul(name.substr(7, dot - 7)));
        const auto other = TrackId::parse(name.substr(dot + 1));
        if (!other)
            return std::nullopt;
        for (const auto& margin : brief.margins)
        {
            const auto& hit = brief.strips[margin.hit].track;
            const auto& under = brief.strips[margin.under].track;
            const bool pair = (hit == strip.track && under == other.value()) ||
                              (under == strip.track && hit == other.value());
            if (pair && margin.band == band)
                return margin.marginDb;
        }
        return std::nullopt;
    }
    return std::nullopt;
}

// Whether the sentence writes the number, the way a person reads it: rounded
// to a unit or to a tenth, comma or point.
bool mentions(const std::string& sentence, double value)
{
    for (const auto& written : {written(value, 0),
                                written(value, 1),
                                written(value, 2),
                                written(std::abs(value), 0),
                                written(std::abs(value), 1),
                                written(std::abs(value), 2)})
    {
        if (sentence.find(written) != std::string::npos)
            return true;
        // With the other mark: the model may write either, on a French screen or an English one.
        auto other = written;
        std::replace_if(other.begin(), other.end(), [](char c) { return c == ',' || c == '.'; }, ',');
        if (sentence.find(other) != std::string::npos)
            return true;
        std::replace(other.begin(), other.end(), ',', '.');
        if (sentence.find(other) != std::string::npos)
            return true;
    }
    return false;
}

Value parametersValue(const std::map<std::string, double>& parameters)
{
    Value::Object members;
    for (const auto& [name, value] : parameters)
        members.emplace_back(name, Value{std::round(value * 100.0) / 100.0});
    return Value::object(std::move(members));
}

std::string kindName(Kind kind)
{
    switch (kind)
    {
    case Kind::volume:
        return "volume";
    case Kind::pan:
        return "pan";
    case Kind::equaliser:
        return "equaliser";
    case Kind::compressor:
        return "compressor";
    case Kind::sidechain:
        return "sidechain";
    case Kind::send:
        return "send";
    }
    return "volume";
}

std::optional<Kind> kindOf(const std::string& name)
{
    for (const auto kind :
         {Kind::volume, Kind::pan, Kind::equaliser, Kind::compressor, Kind::sidechain, Kind::send})
    {
        if (kindName(kind) == name)
            return kind;
    }
    return std::nullopt;
}

// A compressor that listens to another strip is not the strip's compressor: the two are told apart
// (schema 13), `listening` asks for the first.
const PluginInstance* lastInternal(const Track& track, std::string_view identifier, bool listening = false)
{
    const PluginInstance* found = nullptr;
    for (const auto& plugin : track.plugins)
    {
        if (plugin.ref.format == PluginRef::internalFormat && plugin.ref.identifier == identifier &&
            plugin.sidechain.has_value() == listening)
            found = &plugin;
    }
    return found;
}

// The insert a channel goes to alone, if it does:
// where its effects live.
const Track* soleInsert(const ProjectState& state, const Track& channel)
{
    if (!state.isBus(channel.output))
        return nullptr;
    for (const auto& other : state.tracks())
    {
        if (other.id != channel.id && other.output == channel.output)
            return nullptr;
    }
    return state.findStrip(channel.output);
}

std::map<std::string, double> internalParameters(const PluginInstance* plugin)
{
    std::map<std::string, double> values;
    if (plugin == nullptr)
        return values;
    if (const auto* effect = findInternalEffect(plugin->ref.identifier); effect != nullptr)
    {
        for (const auto& parameter : effect->parameters)
            values[std::string{parameter.id}] = internalValue(*plugin, parameter.id);
    }
    return values;
}

} // namespace

// --- roles ---------------------------------------------------------------------

std::string roleLabel(MixRole role)
{
    switch (role)
    {
    case MixRole::kick:
        return tr("kick");
    case MixRole::snare:
        return tr("caisse claire");
    case MixRole::hats:
        return tr("charleys");
    case MixRole::percussion:
        return tr("percussions");
    case MixRole::bass:
        return tr("basse");
    case MixRole::chords:
        return tr("accords");
    case MixRole::melody:
        return tr("mélodie");
    case MixRole::vocal:
        return tr("voix");
    case MixRole::fx:
        return tr("effets");
    }
    return tr("effets");
}

namespace
{

// French needs the article the label takes: « un kick », « une basse »,
// « des accords »; « le kick », « la basse », « les accords ».
bool plural(MixRole role)
{
    return role == MixRole::hats || role == MixRole::percussion || role == MixRole::chords ||
           role == MixRole::fx;
}

bool feminine(MixRole role)
{
    return role == MixRole::snare || role == MixRole::bass || role == MixRole::melody ||
           role == MixRole::vocal;
}

std::string aRole(MixRole role)
{
    return (plural(role) ? tr("des ") : feminine(role) ? tr("une ") : tr("un ")) + roleLabel(role);
}

std::string theRole(MixRole role)
{
    return (plural(role) ? tr("les ") : feminine(role) ? tr("la ") : tr("le ")) + roleLabel(role);
}

} // namespace

RoleGuess guessRole(const ProjectState& state,
                    TrackId track,
                    const StreamMeasure* measure,
                    const tidy::PresetNames& presets)
{
    RoleGuess guess;
    const auto* strip = state.findTrack(track);
    if (strip == nullptr)
        return guess;

    if (strip->role.has_value())
    {
        guess.role = *strip->role;
        guess.known = true;
        guess.chosen = true;
        guess.because = tr("choisi par toi");
        return guess;
    }

    const auto named = tidy::classifyTrack(state, track, presets);
    if (const auto role = fromFamily(named.family); role.has_value())
    {
        guess.role = *role;
        guess.known = true;
        guess.fromNotes = named.evidence == tidy::Evidence::notes;
        guess.because = tidy::because(named);
        return guess;
    }

    if (measure != nullptr && measure->integratedLufs > -70.0)
    {
        const auto centre = centreOf(*measure);
        const auto hz = bandCentres[static_cast<std::size_t>(std::lround(clampTo(centre, 0.0, 9.0)))];
        guess.known = true;
        guess.because = tr("d'après le son : énergie vers {1} Hz, facteur de crête {2} dB",
                           written(hz, 0),
                           written(measure->crestDb));
        if (centre < 1.8)
            guess.role = measure->crestDb > 12.0 ? MixRole::kick : MixRole::bass;
        else if (centre >= 7.0)
            guess.role = MixRole::hats;
        else if (measure->crestDb > 14.0)
            guess.role = MixRole::snare;
        else
        {
            guess.role = MixRole::melody;
            guess.known = false; // a mid-range sound: chords, lead or voice, the sound does not say
        }
        return guess;
    }

    guess.because = tr("rien ne le dit");
    return guess;
}

// --- axes and targets ----------------------------------------------------------

Value Axes::toValue() const
{
    return Value::object({{"punch", Value{std::round(punch * 100.0) / 100.0}},
                          {"focus", Value{std::round(focus * 100.0) / 100.0}},
                          {"width", Value{std::round(width * 100.0) / 100.0}}});
}

Value Target::toValue() const
{
    Value::Object members{{"source", Value{source}}};
    if (tilt.has_value())
    {
        Value::Array bands;
        for (const auto level : *tilt)
            bands.push_back(Value{std::round(level * 10.0) / 10.0});
        members.emplace_back("tilt", Value::array(std::move(bands)));
    }
    if (crestDb.has_value())
        members.emplace_back("crest", Value{std::round(*crestDb * 10.0) / 10.0});
    if (sideShare.has_value())
        members.emplace_back("side", Value{std::round(*sideShare * 100.0) / 100.0});
    if (!balanceDb.empty())
    {
        Value::Object stems;
        for (const auto& [stem, level] : balanceDb)
            stems.emplace_back(stem, Value{std::round(level * 10.0) / 10.0});
        members.emplace_back("balance", Value::object(std::move(stems)));
    }
    if (tilt.has_value() || !balanceDb.empty())
        members.emplace_back("amount", Value{std::round(amount * 100.0) / 100.0});
    return Value::object(std::move(members));
}

std::string stemOf(MixRole role)
{
    if (isDrum(role))
        return "drums";
    if (role == MixRole::bass)
        return "bass";
    if (role == MixRole::vocal)
        return "vocals";
    return "other";
}

std::array<double, bandCount> tiltOf(const StreamMeasure& measure)
{
    std::array<double, bandCount> tilt{};
    double sum = 0.0;
    std::size_t counted = 0;
    for (const auto level : measure.bandsDb)
    {
        if (level > silenceDb + 1.0)
        {
            sum += level;
            ++counted;
        }
    }
    const auto mean = counted > 0 ? sum / static_cast<double>(counted) : 0.0;
    for (std::size_t band = 0; band < bandCount; ++band)
        tilt[band] = measure.bandsDb[band] - mean;
    return tilt;
}

Target targetOf(const StreamMeasure& reference, std::string name)
{
    Target target;
    target.tilt = tiltOf(reference);
    target.crestDb = reference.crestDb;
    target.sideShare = reference.sideShare;
    target.source = std::move(name);
    return target;
}

Axes towards(const Target& target, const StreamMeasure& master, Axes given, double amount)
{
    amount = clampTo(amount, 0.0, 1.0);
    Axes wanted = given;
    if (target.crestDb.has_value())
        wanted.punch = clampTo((master.crestDb - *target.crestDb) / 4.0, -1.0, 1.0);
    if (target.sideShare.has_value())
        wanted.width = clampTo((*target.sideShare - master.sideShare) * 8.0, -1.0, 1.0);
    if (target.tilt.has_value())
    {
        // Presence, 2 to 4 kHz: more in the reference, the voice comes forward.
        const auto tilt = tiltOf(master);
        const auto presence = ((*target.tilt)[6] + (*target.tilt)[7]) / 2.0 - (tilt[6] + tilt[7]) / 2.0;
        wanted.focus = clampTo(-presence / 4.0, -1.0, 1.0);
    }
    return {given.punch + (wanted.punch - given.punch) * amount,
            given.focus + (wanted.focus - given.focus) * amount,
            given.width + (wanted.width - given.width) * amount};
}

// --- serialisation -------------------------------------------------------------

Value Evidence::toValue() const
{
    return Value::object({{"measure", Value{measure}}, {"value", Value{std::round(value * 100.0) / 100.0}}});
}

Result<Evidence> Evidence::fromValue(const Value& value)
{
    auto measure = value.stringAt("measure");
    if (!measure)
        return measure.error();
    auto number = value.doubleAt("value");
    if (!number)
        return number.error();
    return Evidence{measure.value(), number.value()};
}

Value Change::toValue() const
{
    Value::Array cited;
    for (const auto& item : evidence)
        cited.push_back(item.toValue());
    Value::Object members{{"trackId", Value{track.toString()}}, {"kind", Value{kindName(kind)}}};
    if (kind == Kind::volume || kind == Kind::pan)
        members.emplace_back("value", Value{std::round(value * 100.0) / 100.0});
    else
        members.emplace_back("parameters", parametersValue(parameters));
    if (kind == Kind::sidechain)
        members.emplace_back("sourceId", Value{source.toString()});
    members.emplace_back("sentence", Value{sentence});
    members.emplace_back("evidence", Value::array(std::move(cited)));
    return Value::object(std::move(members));
}

Result<Change> Change::fromValue(const Value& value)
{
    Change change;
    auto track = value.stringAt("trackId");
    if (!track)
        return track.error();
    auto parsed = TrackId::parse(track.value());
    if (!parsed)
        return parsed.error();
    change.track = parsed.value();

    auto kind = value.stringAt("kind");
    if (!kind)
        return kind.error();
    const auto known = kindOf(kind.value());
    if (!known.has_value())
        return fail(ErrorCode::invalidArgument, tr("réglage inconnu : {1}", kind.value()));
    change.kind = *known;

    if (change.kind == Kind::volume || change.kind == Kind::pan)
    {
        auto number = value.doubleAt("value");
        if (!number)
            return number.error();
        change.value = number.value();
    }
    else
    {
        const auto* parameters = value.find("parameters");
        const auto* object = parameters != nullptr ? parameters->asObject() : nullptr;
        if (object == nullptr)
            return fail(ErrorCode::invalidPayload, "parameters must be an object");
        for (const auto& [name, member] : *object)
        {
            const auto number = member.asDouble();
            if (!number)
                return fail(ErrorCode::invalidPayload, "parameter " + name + " must be a number");
            change.parameters[name] = number.value();
        }
    }

    if (change.kind == Kind::sidechain)
    {
        auto source = value.stringAt("sourceId");
        if (!source)
            return source.error();
        auto heard = TrackId::parse(source.value());
        if (!heard)
            return heard.error();
        change.source = heard.value();
    }

    auto sentence = value.stringAt("sentence");
    if (!sentence)
        return sentence.error();
    change.sentence = sentence.value();

    if (const auto* cited = value.find("evidence"); cited != nullptr && cited->asArray() != nullptr)
    {
        for (const auto& item : *cited->asArray())
        {
            auto evidence = Evidence::fromValue(item);
            if (!evidence)
                return evidence.error();
            change.evidence.push_back(evidence.value());
        }
    }
    return change;
}

Value Proposal::toValue() const
{
    Value::Array items;
    for (const auto& change : changes)
        items.push_back(change.toValue());
    return Value::object({{"decidedBy", Value{decidedBy}}, {"changes", Value::array(std::move(items))}});
}

Result<Proposal> Proposal::fromValue(const Value& value)
{
    Proposal proposal;
    if (const auto by = value.stringAt("decidedBy"); by)
        proposal.decidedBy = by.value();
    const auto* changes = value.find("changes");
    if (changes == nullptr || changes->asArray() == nullptr)
        return fail(ErrorCode::invalidPayload, "changes must be an array");
    for (const auto& item : *changes->asArray())
    {
        auto change = Change::fromValue(item);
        if (!change)
            return change.error();
        proposal.changes.push_back(std::move(change).value());
    }
    return proposal;
}

std::vector<const Change*> Proposal::of(TrackId track) const
{
    std::vector<const Change*> found;
    for (const auto& change : changes)
    {
        if (change.track == track)
            found.push_back(&change);
    }
    return found;
}

// --- the brief -----------------------------------------------------------------

const Brief::Strip* Brief::find(TrackId track) const
{
    for (const auto& strip : strips)
    {
        if (strip.track == track)
            return &strip;
    }
    return nullptr;
}

Value Brief::toValue() const
{
    Value::Array tracks;
    for (const auto& strip : strips)
    {
        Value::Array chain;
        for (const auto& name : strip.chain)
            chain.push_back(Value{name});
        Value::Object members{{"trackId", Value{strip.track.toString()}},
                              {"name", Value{strip.name}},
                              {"role", Value{std::string{mixRoleName(strip.role.role)}}},
                              {"roleKnown", Value{strip.role.known}},
                              {"volumeDb", Value{std::round(strip.volumeDb * 10.0) / 10.0}},
                              {"pan", Value{std::round(strip.pan * 100.0) / 100.0}},
                              {"chain", Value::array(std::move(chain))},
                              {"measure", strip.measure.toValue()}};
        if (strip.muted)
            members.emplace_back("muted", Value{true});
        if (!strip.equaliser.empty())
            members.emplace_back("equaliser", parametersValue(strip.equaliser));
        if (!strip.compressor.empty())
            members.emplace_back("compressor", parametersValue(strip.compressor));
        if (!strip.sidechain.isNil())
            members.emplace_back("sidechain", Value{strip.sidechain.toString()});
        if (strip.toReverb || strip.toEcho)
        {
            Value::Array sends;
            if (strip.toReverb)
                sends.push_back(Value{"reverb"});
            if (strip.toEcho)
                sends.push_back(Value{"echo"});
            members.emplace_back("sends", Value::array(std::move(sends)));
        }
        members.emplace_back("peak10ms", Value{std::round(peakTenMsDb(strip.measure) * 10.0) / 10.0});
        tracks.push_back(Value::object(std::move(members)));
    }

    Value::Array masking;
    for (const auto& overlap : overlaps)
    {
        if (masking.size() == 12)
            break;
        Value::Array spans;
        for (const auto& span : overlap.spans)
            spans.push_back(Value::array({Value{std::round(span.fromSeconds * 10.0) / 10.0},
                                          Value{std::round(span.toSeconds * 10.0) / 10.0}}));
        masking.push_back(Value::object({{"a", Value{strips[overlap.first].track.toString()}},
                                         {"b", Value{strips[overlap.second].track.toString()}},
                                         {"band", Value{static_cast<std::int64_t>(overlap.band)}},
                                         {"share", Value{std::round(overlap.share * 100.0)}},
                                         {"levelDb", Value{std::round(overlap.levelDb * 10.0) / 10.0}},
                                         {"seconds", Value::array(std::move(spans))}}));
    }

    Value::Array hits;
    for (const auto& margin : margins)
        hits.push_back(Value::object({{"kick", Value{strips[margin.hit].track.toString()}},
                                      {"bass", Value{strips[margin.under].track.toString()}},
                                      {"band", Value{static_cast<std::int64_t>(margin.band)}},
                                      {"marginDb", Value{std::round(margin.marginDb * 10.0) / 10.0}}}));

    Value::Array centres;
    for (const auto centre : bandCentres)
        centres.push_back(Value{centre});

    Value::Object members{{"bandsHz", Value::array(std::move(centres))},
                          {"tracks", Value::array(std::move(tracks))},
                          {"master", master.toValue()},
                          {"masking", Value::array(std::move(masking))},
                          {"kickMargins", Value::array(std::move(hits))},
                          {"axes", axes.toValue()},
                          {"target", target.toValue()},
                          {"bounds", Bounds::toValue()}};
    // Where the mix's stems stand, beside the reference's, when there is one to aim at.
    if (!target.balanceDb.empty())
    {
        Value::Object stems;
        for (const auto& [stem, level] : balance())
            stems.emplace_back(stem, Value{std::round(level * 10.0) / 10.0});
        members.emplace_back("balance", Value::object(std::move(stems)));
    }
    return Value::object(std::move(members));
}

std::map<std::string, double> Brief::balance() const
{
    std::map<std::string, double> power;
    double all = 0.0;
    for (const auto& strip : strips)
    {
        if (strip.muted || strip.measure.integratedLufs <= silenceDb)
            continue;
        // A strip whose role nobody knows is heard in the whole, and in « other », where the separator puts
        // whatever is not drums, bass or a voice.
        const auto heard = std::pow(10.0, (strip.measure.integratedLufs + strip.volumeDb) / 10.0);
        power[strip.role.known ? stemOf(strip.role.role) : std::string{"other"}] += heard;
        all += heard;
    }
    std::map<std::string, double> balance;
    for (const auto& [stem, sum] : power)
        balance[stem] = 10.0 * std::log10(sum / all);
    return balance;
}

namespace
{

// A channel that plays nothing but a reference of the direction, by the digest of its bytes:
// the song placed in the project to be compared, not a part of the mix. Mixed, it would be
// lowered for « masking the chords ».
bool playsOnlyReference(const ProjectState& state, const Track& track)
{
    const auto& references = state.direction().references;
    bool plays = false;
    for (const auto& clip : state.audioClips())
    {
        if (clip.trackId != track.id)
            continue;
        const auto isReference = [&clip](const direction::Reference& reference)
        { return !reference.reading.digest.empty() && reference.reading.digest == clip.sample.blob.digest; };
        if (!std::any_of(references.begin(), references.end(), isReference))
            return false;
        plays = true;
    }
    return plays && !track.sample.has_value() &&
           std::none_of(state.patterns().begin(),
                        state.patterns().end(),
                        [&track](const Pattern& pattern)
                        { return pattern.findClipForTrack(track.id) != nullptr; });
}

} // namespace

Brief briefOf(const ProjectState& state,
              const std::map<std::string, StreamMeasure>& tracks,
              const StreamMeasure& master,
              Axes axes,
              Target target,
              const tidy::PresetNames& presets)
{
    Brief brief;
    brief.master = master;
    brief.axes = axes;
    brief.target = std::move(target);
    std::vector<StreamMeasure> measures;
    std::vector<TrackId> shared; // the inserts already made a strip
    const auto chainOf = [](Brief::Strip& strip, const Track& effects)
    {
        for (const auto& plugin : effects.plugins)
            if (!isInternalInstrument(plugin)) // what plays the channel is not an effect of its chain
                strip.chain.push_back(plugin.ref.format == PluginRef::internalFormat ? plugin.ref.identifier
                                                                                     : plugin.ref.name);
        strip.equaliser = internalParameters(lastInternal(effects, internal::equaliser));
        strip.compressor = internalParameters(lastInternal(effects, internal::compressor));
        if (const auto* ducker = lastInternal(effects, internal::compressor, true); ducker != nullptr)
            strip.sidechain = *ducker->sidechain;
    };
    const auto sendsOf = [&state](Brief::Strip& strip, const Track& from)
    {
        for (const auto& sent : from.sends)
        {
            if (const auto* bus = state.findStrip(sent.bus); bus != nullptr)
            {
                strip.toReverb = strip.toReverb || lastInternal(*bus, internal::reverb) != nullptr;
                strip.toEcho = strip.toEcho || lastInternal(*bus, internal::delay) != nullptr;
            }
        }
    };
    for (const auto& track : state.tracks())
    {
        const auto found = tracks.find(track.id.toString());
        if (found == tracks.end() || playsOnlyReference(state, track))
            continue;

        // Channels sharing an insert are one strip, the insert's:
        // measured as they reach it, each through its fader,
        // with the role of the loudest.
        std::vector<const Track*> sharing;
        if (state.isBus(track.output))
        {
            for (const auto& other : state.tracks())
            {
                if (other.output == track.output && tracks.count(other.id.toString()) != 0 &&
                    !playsOnlyReference(state, other))
                    sharing.push_back(&other);
            }
        }
        if (sharing.size() >= 2)
        {
            if (std::find(shared.begin(), shared.end(), track.output) != shared.end())
                continue;
            shared.push_back(track.output);
            const auto* insert = state.findStrip(track.output);
            std::optional<StreamMeasure> sum;
            const Track* loudest = sharing.front();
            double loudestLufs = silenceDb;
            for (const auto* channel : sharing)
            {
                const auto heard =
                    gained(tracks.at(channel->id.toString()), channel->muted ? silenceDb : channel->volumeDb);
                sum = sum.has_value() ? combine(*sum, heard) : heard;
                if (!channel->muted && heard.integratedLufs > loudestLufs)
                {
                    loudestLufs = heard.integratedLufs;
                    loudest = channel;
                }
            }
            Brief::Strip strip;
            strip.track = insert->id;
            strip.name = insert->name;
            strip.role = guessRole(state, loudest->id, &tracks.at(loudest->id.toString()), presets);
            strip.volumeDb = insert->volumeDb;
            strip.pan = insert->pan;
            strip.muted = insert->muted;
            chainOf(strip, *insert);
            sendsOf(strip, *insert); // a send of the mix is on the insert: read there, never posed twice
            strip.measure = *sum;
            measures.push_back(gained(*sum, insert->muted ? silenceDb : insert->volumeDb));
            brief.strips.push_back(std::move(strip));
            continue;
        }

        Brief::Strip strip;
        strip.track = track.id;
        strip.name = track.name;
        strip.role = guessRole(state, track.id, &found->second, presets);
        strip.volumeDb = track.volumeDb;
        strip.pan = track.pan;
        strip.muted = track.muted;
        // Its chain, then its insert's, where its effects live.
        chainOf(strip, track);
        if (const auto* insert = soleInsert(state, track); insert != nullptr)
        {
            Brief::Strip effects;
            chainOf(effects, *insert);
            strip.chain.insert(strip.chain.end(), effects.chain.begin(), effects.chain.end());
            strip.equaliser = effects.equaliser;
            strip.compressor = effects.compressor;
            strip.sidechain = effects.sidechain;
        }
        strip.measure = found->second;
        sendsOf(strip, track);
        // Masking is between what is heard: each strip through its fader, a
        // muted one not at all.
        measures.push_back(gained(found->second, track.muted ? silenceDb : track.volumeDb));
        brief.strips.push_back(std::move(strip));
    }
    brief.overlaps = overlaps(measures);

    // A reference's stems against its whole, read over the stems this mix has: an excerpt without a
    // voice, against a song with one, would otherwise ask every other stem up (the bench's
    // raw multitracks).
    if (!brief.target.balanceDb.empty())
    {
        const auto present = brief.balance();
        std::erase_if(brief.target.balanceDb,
                      [&present](const auto& stem) { return present.count(stem.first) == 0; });
        double power = 0.0;
        for (const auto& [stem, level] : brief.target.balanceDb)
            power += std::pow(10.0, level / 10.0);
        if (power > 0.0)
            for (auto& [stem, level] : brief.target.balanceDb)
                level -= 10.0 * std::log10(power);
    }

    // A kick and a bass are judged by how far the kick stands over the bass
    // on its hits, never by their overlap: a kick decays through the
    // level of the bass at every hit, so the overlap stays whatever is done.
    const auto roleOf = [&brief](std::size_t index) { return brief.strips[index].role.role; };
    const auto kickAndBass = [&roleOf](std::size_t a, std::size_t b)
    {
        return (roleOf(a) == MixRole::kick && roleOf(b) == MixRole::bass) ||
               (roleOf(a) == MixRole::bass && roleOf(b) == MixRole::kick);
    };
    brief.overlaps.erase(std::remove_if(brief.overlaps.begin(),
                                        brief.overlaps.end(),
                                        [&kickAndBass](const Overlap& overlap)
                                        { return kickAndBass(overlap.first, overlap.second); }),
                         brief.overlaps.end());

    for (std::size_t hit = 0; hit < brief.strips.size(); ++hit)
    {
        if (roleOf(hit) != MixRole::kick || brief.strips[hit].muted)
            continue;
        const auto band = kickBand(measures[hit]);
        for (std::size_t under = 0; under < brief.strips.size(); ++under)
        {
            if (roleOf(under) != MixRole::bass || brief.strips[under].muted)
                continue;
            if (const auto margin = hitMarginDb(measures[hit], measures[under], band); margin.has_value())
                brief.margins.push_back(Brief::Margin{hit, under, band, *margin});
        }
    }
    return brief;
}

// --- the guards ----------------------------------------------------------------

double Bounds::highPassLimit(MixRole role)
{
    switch (role)
    {
    case MixRole::kick:
    case MixRole::bass:
        return 40.0;
    case MixRole::hats:
        return 600.0;
    case MixRole::fx:
        return 400.0;
    case MixRole::snare:
    case MixRole::percussion:
    case MixRole::chords:
        return 200.0;
    case MixRole::melody:
    case MixRole::vocal:
        return 150.0;
    }
    return 150.0;
}

Value Bounds::toValue()
{
    return Value::object(
        {{"equaliserCutDb", Value{cutDb}},
         {"equaliserBoostDb", Value{boostDb}},
         {"q", Value::array({Value{minQ}, Value{maxQ}})},
         {"maxRatio", Value{maxRatio}},
         {"minAttackMs", Value{minAttackMs}},
         {"maxMakeupDb", Value{maxMakeupDb}},
         {"maxGainReductionDb", Value{maxReductionDb}},
         {"sendDb", Value::array({Value{sendMinDb}, Value{sendMaxDb}})},
         {"sidechainReleaseMs", Value::array({Value{sidechainMinReleaseMs}, Value{sidechainMaxReleaseMs}})},
         {"volumeFromCurrentDb", Value::array({Value{volumeDownDb}, Value{volumeUpDb}})},
         {"volumeFloorDb", Value{floorDb}},
         {"maxPan", Value{maxPan}},
         {"maxPanKickBassVoiceSnare", Value{maxCentredPan}},
         {"masterTruePeakCeilingDb", Value{masterCeilingDb}},
         {"highPassLimitHz",
          Value::object({{"kick", Value{highPassLimit(MixRole::kick)}},
                         {"bass", Value{highPassLimit(MixRole::bass)}},
                         {"snare", Value{highPassLimit(MixRole::snare)}},
                         {"hats", Value{highPassLimit(MixRole::hats)}},
                         {"percussion", Value{highPassLimit(MixRole::percussion)}},
                         {"chords", Value{highPassLimit(MixRole::chords)}},
                         {"melody", Value{highPassLimit(MixRole::melody)}},
                         {"vocal", Value{highPassLimit(MixRole::vocal)}},
                         {"fx", Value{highPassLimit(MixRole::fx)}}})}});
}

Value Refusal::toValue() const
{
    return Value::object({{"trackId", Value{track.toString()}},
                          {"change", Value{static_cast<std::int64_t>(change)}},
                          {"why", Value{why}}});
}

namespace
{

// A high-pass cleans only when what it takes is not the sound itself and still weighs in the mix
// (at the bench, the high-passes of the rules left a strip 5 to 8 dB from its original
// shape, a kick taken out of a drum stem among them). The loudest octave entirely under `cutoff`,
// when it is heard (within 30 dB of the strip's loudest), stands 12 dB or more under that loudest
// and, through the fader, within 12 dB of the master's own level there; nothing otherwise.
constexpr double contentMarginDb = 12.0;

std::optional<std::size_t> uselessLow(const Brief::Strip& strip, const StreamMeasure& master, double cutoff)
{
    const auto& m = strip.measure;
    std::size_t below = 0;
    while (below + 1 < bandCount && bandHigh(below) <= cutoff)
        ++below;
    std::optional<std::size_t> worst;
    for (std::size_t band = 0; band < below; ++band)
    {
        if (!worst.has_value() || m.bandsDb[band] > m.bandsDb[*worst])
            worst = band;
    }
    if (!worst.has_value())
        return std::nullopt;
    const auto loudest = m.bandsDb[loudestBand(m)];
    const auto level = m.bandsDb[*worst];
    const bool heard = level > loudest - 30.0;
    const bool content = level > loudest - contentMarginDb;
    const bool weighs = level + strip.volumeDb >= master.bandsDb[*worst] - contentMarginDb;
    return heard && !content && weighs ? worst : std::nullopt;
}

} // namespace

std::vector<Refusal> check(const Brief& brief, const Proposal& proposal)
{
    std::vector<Refusal> refused;
    for (std::size_t index = 0; index < proposal.changes.size(); ++index)
    {
        const auto& change = proposal.changes[index];
        const auto refuse = [&refused, &change, index](std::string why)
        { refused.push_back(Refusal{change.track, index, std::move(why)}); };

        const auto* strip = brief.find(change.track);
        if (strip == nullptr)
        {
            refuse(tr("cette piste n'est pas mesurée : le mixage n'y touche pas"));
            continue;
        }
        if (strip->muted)
        {
            refuse(tr("{1} est coupée par toi : le mixage n'y touche pas", strip->name));
            continue;
        }
        const auto role = strip->role.role;

        if (change.sentence.empty())
            refuse(tr("un réglage sans phrase"));
        if (change.evidence.empty())
            refuse(tr("la phrase ne cite aucune mesure"));
        for (const auto& item : change.evidence)
        {
            const auto truth = measured(brief, *strip, item.measure);
            if (!truth.has_value())
                refuse(tr("la mesure « {1} » n'existe pas pour {2}", item.measure, strip->name));
            else if (std::abs(*truth - item.value) > 0.15)
                refuse(tr("la phrase cite {1} = {2}, la mesure dit {3}",
                          item.measure,
                          written(item.value),
                          written(*truth)));
            else if (!mentions(change.sentence, item.value))
                refuse(tr("la phrase ne dit pas le nombre qu'elle cite ({1})", written(item.value)));
        }

        switch (change.kind)
        {
        case Kind::volume:
        {
            const auto delta = change.value - strip->volumeDb;
            if (delta < Bounds::volumeDownDb || delta > Bounds::volumeUpDb)
                refuse(tr("le volume de {1} bougerait de {2} dB, au-delà de -12 à +6 dB",
                          strip->name,
                          written(delta)));
            if (change.value < Bounds::floorDb)
                refuse(tr("le volume de {1} descendrait sous -60 dB : ce serait la couper", strip->name));
            break;
        }
        case Kind::pan:
        {
            const auto limit = staysCentred(role) ? Bounds::maxCentredPan : Bounds::maxPan;
            if (std::abs(change.value) > limit + 1e-9)
                refuse(tr("le pan de {1} ({2}) irait à {3}, au-delà de {4}",
                          strip->name,
                          roleLabel(role),
                          written(change.value, 2),
                          written(limit, 1)));
            break;
        }
        case Kind::equaliser:
        case Kind::compressor:
        {
            const auto* effect = findInternalEffect(change.kind == Kind::equaliser ? internal::equaliser
                                                                                   : internal::compressor);
            for (const auto& [name, value] : change.parameters)
            {
                if (auto valid = validateInternalParameter(*effect, name, value); !valid)
                    refuse(valid.error().message);
            }
            const auto value = [&change](std::string_view name, double fallback)
            {
                const auto found = change.parameters.find(std::string{name});
                return found != change.parameters.end() ? found->second : fallback;
            };
            if (change.kind == Kind::equaliser)
            {
                for (const auto gain :
                     {internal::lowGain, internal::mid1Gain, internal::mid2Gain, internal::highGain})
                {
                    const auto level = value(gain, 0.0);
                    if (level < Bounds::cutDb || level > Bounds::boostDb)
                        refuse(tr("l'égaliseur de {1} irait à {2} dB ({3}), au-delà de -6 à +4 dB",
                                  strip->name,
                                  written(level),
                                  std::string{gain}));
                }
                for (const auto q : {internal::lowQ, internal::mid1Q, internal::mid2Q, internal::highQ})
                {
                    const auto width = value(q, 1.0);
                    if (width < Bounds::minQ || width > Bounds::maxQ)
                        refuse(tr("un Q de {1} sur {2}, hors de 0,3 à 4", written(width, 2), strip->name));
                }
                // The colour of a strip moves on a measured reason only: a band on an
                // overlap or a kick's margin the sentence cites, a high-pass on a useless low end.
                bool moved = false;
                for (const auto gain :
                     {internal::lowGain, internal::mid1Gain, internal::mid2Gain, internal::highGain})
                    moved = moved || std::abs(value(gain, 0.0)) > 1e-9;
                const bool masked = std::any_of(change.evidence.begin(),
                                                change.evidence.end(),
                                                [](const Evidence& item) {
                                                    return item.measure.starts_with("overlap.") ||
                                                           item.measure.starts_with("margin.");
                                                });
                if (moved && !masked)
                    refuse(tr(
                        "l'égaliseur de {1} changerait sa couleur sans recouvrement ni marge du kick mesurés",
                        strip->name));
                const auto cut = value(internal::highPassFrequency, internal::highPassOff);
                const auto had = strip->equaliser.find(std::string{internal::highPassFrequency});
                const auto before = had != strip->equaliser.end() ? had->second : internal::highPassOff;
                if (cut > before + 1e-9 && !uselessLow(*strip, brief.master, cut).has_value())
                    refuse(tr("un coupe-bas à {1} Hz sur {2} retirerait une part de son son, ou un grave qui "
                              "ne pèse pas dans le mix",
                              written(cut, 0),
                              strip->name));
                if (cut > Bounds::highPassLimit(role) + 1e-9)
                    refuse(tr("un coupe-bas à {1} Hz sur {2} ({3}), au-delà de {4} Hz",
                              written(cut, 0),
                              strip->name,
                              roleLabel(role),
                              written(Bounds::highPassLimit(role), 0)));
            }
            else
            {
                const auto ratio = value(internal::ratio, 2.0);
                const auto threshold = value(internal::threshold, -12.0);
                if (ratio > Bounds::maxRatio)
                    refuse(tr("un ratio de {1}:1 sur {2}, au-delà de 6:1", written(ratio), strip->name));
                if (value(internal::attack, 10.0) < Bounds::minAttackMs)
                    refuse(tr("une attaque sous 1 ms sur {1}", strip->name));
                if (value(internal::makeup, 0.0) > Bounds::maxMakeupDb)
                    refuse(tr("un gain de sortie au-delà de +6 dB sur {1}", strip->name));
                const auto reduction = std::max(0.0, peakTenMsDb(strip->measure) - threshold) *
                                       (1.0 - 1.0 / std::max(1.0, ratio));
                if (reduction > Bounds::maxReductionDb + 0.05)
                    refuse(tr("environ {1} dB de réduction de gain sur {2}, au-delà de 6 dB",
                              written(reduction),
                              strip->name));
            }
            break;
        }
        case Kind::send:
        {
            // Towards the reverb or the echo of the DAW: never what holds the low end,
            // never louder than -10 dB.
            if (role == MixRole::kick || role == MixRole::bass)
                refuse(tr("un envoi de {1} ({2}) vers une réverbération ou un écho brouillerait le grave",
                          strip->name,
                          roleLabel(role)));
            if (change.parameters.empty())
                refuse(tr("un envoi sans destination"));
            for (const auto& [name, level] : change.parameters)
            {
                if (name != "reverb" && name != "echo")
                    refuse(tr("un envoi vers « {1} » : seulement reverb ou echo", name));
                else if (level > Bounds::sendMaxDb + 1e-9 || level < Bounds::sendMinDb - 1e-9)
                    refuse(tr("un envoi de {1} à {2} dB, hors de -40 à -10 dB", strip->name, written(level)));
            }
            break;
        }
        case Kind::sidechain:
        {
            // The kick that makes the bass duck, and nothing else: a bass under a kick
            // the brief measured, on the kick's margin the sentence cites, 6 dB at most.
            const auto* effect = findInternalEffect(internal::compressor);
            for (const auto& [name, value] : change.parameters)
            {
                if (auto valid = validateInternalParameter(*effect, name, value); !valid)
                    refuse(valid.error().message);
            }
            const auto value = [&change](std::string_view name, double fallback)
            {
                const auto found = change.parameters.find(std::string{name});
                return found != change.parameters.end() ? found->second : fallback;
            };
            const auto* heard = brief.find(change.source);
            if (role != MixRole::bass)
                refuse(tr("un sidechain sur {1} ({2}) : seulement une basse ou une 808 sous un kick",
                          strip->name,
                          roleLabel(role)));
            if (heard == nullptr || heard->muted || heard->role.role != MixRole::kick)
                refuse(tr("le sidechain de {1} n'écoute pas un kick mesuré", strip->name));
            if (std::none_of(change.evidence.begin(),
                             change.evidence.end(),
                             [](const Evidence& item) { return item.measure.starts_with("margin."); }))
                refuse(tr("le sidechain de {1} ne cite pas la marge du kick", strip->name));
            const auto ratio = value(internal::ratio, 4.0);
            const auto release = value(internal::release, 120.0);
            if (ratio > Bounds::maxRatio)
                refuse(tr("un ratio de {1}:1 sur {2}, au-delà de 6:1", written(ratio), strip->name));
            if (value(internal::attack, 1.0) < Bounds::minAttackMs)
                refuse(tr("une attaque sous 1 ms sur {1}", strip->name));
            if (release < Bounds::sidechainMinReleaseMs || release > Bounds::sidechainMaxReleaseMs)
                refuse(tr("un relâchement de {1} ms sur le sidechain de {2}, hors de 50 à 250 ms",
                          written(release, 0),
                          strip->name));
            if (value(internal::makeup, 0.0) > 1e-9)
                refuse(tr("un gain de sortie sur le sidechain de {1}", strip->name));
            if (heard != nullptr)
            {
                // What the compressor hears is the kick through its fader.
                const auto reduction = std::max(0.0,
                                                peakTenMsDb(heard->measure) + faderAfter(proposal, *heard) -
                                                    value(internal::threshold, -12.0)) *
                                       (1.0 - 1.0 / std::max(1.0, ratio));
                if (reduction > Bounds::maxReductionDb + 0.05)
                    refuse(tr("environ {1} dB de baisse à chaque coup sur {2}, au-delà de 6 dB",
                              written(reduction),
                              strip->name));
            }
            break;
        }
        }
    }
    return refused;
}

Proposal without(const Proposal& proposal, const std::vector<Refusal>& refused)
{
    std::set<std::size_t> out;
    for (const auto& refusal : refused)
        out.insert(refusal.change);
    Proposal kept;
    kept.decidedBy = proposal.decidedBy;
    for (std::size_t index = 0; index < proposal.changes.size(); ++index)
    {
        if (!out.contains(index))
            kept.changes.push_back(proposal.changes[index]);
    }
    return kept;
}

// --- the rules -----------------------------------------------------------------

namespace
{
constexpr const char* rulesDecided = "règles";
} // namespace

Actor authorOf(const Proposal& proposal) noexcept
{
    return proposal.decidedBy == rulesDecided ? Actor::generator : Actor::copilot;
}

Proposal baseMix(const Brief& brief)
{
    Proposal proposal;
    proposal.decidedBy = rulesDecided;
    const auto& axes = brief.axes;

    // From a reference: the low end and the top of its tilt, against ours,
    // as far as the direction's amount goes: at zero, nothing moves.
    double lowOffset = 0.0;
    double highOffset = 0.0;
    if (brief.target.tilt.has_value())
    {
        const auto ours = tiltOf(brief.master);
        const auto& theirs = *brief.target.tilt;
        const auto amount = clampTo(brief.target.amount, 0.0, 1.0);
        lowOffset = amount * clampTo(((theirs[1] + theirs[2]) - (ours[1] + ours[2])) / 2.0, -3.0, 3.0);
        highOffset = amount * clampTo(((theirs[8] + theirs[9]) - (ours[8] + ours[9])) / 2.0, -3.0, 3.0);
    }

    // From a reference read in its stems: each stem of the mix
    // moved towards where the reference has it, as far as the amount goes.
    const auto mixBalance =
        brief.target.balanceDb.empty() ? std::map<std::string, double>{} : brief.balance();
    const auto stemWord = [](const std::string& stem)
    {
        return stem == "drums"    ? tr("la batterie")
               : stem == "bass"   ? tr("la basse")
               : stem == "vocals" ? tr("la voix")
                                  : tr("le reste");
    };

    // Where this mix sits against the role table: the median of its strips' gaps,
    // so that a song mixed quieter or louder is not a song out of balance.
    std::vector<double> gaps;
    for (const auto& strip : brief.strips)
        if (!strip.muted && strip.role.known && strip.measure.integratedLufs > -70.0 &&
            strip.measure.activeShare >= 0.02)
            gaps.push_back(strip.measure.integratedLufs + strip.volumeDb - roleLevel(strip.role.role));
    std::sort(gaps.begin(), gaps.end());
    const auto mixOffset =
        gaps.empty() ? 0.0
                     : (gaps.size() % 2 == 1 ? gaps[gaps.size() / 2]
                                             : (gaps[gaps.size() / 2 - 1] + gaps[gaps.size() / 2]) / 2.0);

    std::map<MixRole, int> seen;
    for (const auto& strip : brief.strips)
    {
        const auto& m = strip.measure;
        if (strip.muted || m.integratedLufs < -70.0 || m.activeShare < 0.02)
            continue;
        const auto role = strip.role.role;
        const auto label = roleLabel(role);
        const auto name = strip.name.empty() ? label : strip.name;
        const auto rank = seen[role]++;

        // 1. Level: towards the reference's stems when there is one, by role otherwise; post-fader.
        // What the person asked for by the axes, and a reference's tilt, move the fader whatever else does:
        // the tilt is the shape of the reference's spectrum, which the balance of its stems does not carry.
        double asked = 0.0;
        if (isDrum(role))
            asked += 1.5 * axes.punch;
        if (role == MixRole::vocal || role == MixRole::melody)
            asked -= 2.0 * axes.focus;
        if (role == MixRole::chords || role == MixRole::fx)
            asked += 1.0 * axes.focus;
        const auto axesAsked = asked;
        if (role == MixRole::kick || role == MixRole::bass)
            asked += lowOffset;
        if (role == MixRole::hats)
            asked += highOffset;
        const auto stem = stemOf(role);
        const auto aimed = brief.target.balanceDb.find(stem);
        if (strip.role.known && aimed != brief.target.balanceDb.end() && mixBalance.count(stem) != 0)
        {
            const auto now = std::round(mixBalance.at(stem) * 10.0) / 10.0;
            const auto wanted = std::round(aimed->second * 10.0) / 10.0;
            const auto move = clampTo(brief.target.amount, 0.0, 1.0) * (wanted - now) + asked;
            auto volume = clampTo(strip.volumeDb + move,
                                  strip.volumeDb + Bounds::volumeDownDb,
                                  strip.volumeDb + Bounds::volumeUpDb);
            volume = std::round(std::max(volume, Bounds::floorDb) * 10.0) / 10.0;
            if (std::abs(volume - strip.volumeDb) >= 1.0)
            {
                Change change{strip.track, Kind::volume, volume, {}, {}, {}};
                const auto lufs = std::round(m.integratedLufs * 10.0) / 10.0;
                // What the axes and the tilt add to the aim is said too: without it, a fader raised by the
                // tilt reads as the balance asking up when it asks down.
                const auto tilt = asked - axesAsked;
                const auto byAxes = std::abs(axesAsked) >= 0.05;
                const auto byTilt = std::abs(tilt) >= 0.05;
                const auto added =
                    std::abs(asked) < 0.1
                        ? std::string{}
                        : tr(asked > 0.0 ? ", et {1}{2} dB de plus" : ", et {1}{2} dB de moins",
                             (byAxes && byTilt ? tr("tes axes et la pente de la référence en demandent ")
                              : byAxes         ? tr("tes axes en demandent ")
                                               : tr("la pente de la référence en demande ")),
                             written(std::round(std::abs(asked) * 10.0) / 10.0));
                change.sentence = tr(volume < strip.volumeDb
                                         ? "{1} joue à {2} LUFS ; dans le mix, {3} est à {4} dB du tout, la "
                                           "référence l'a à {5} dB{6} : fader baissé de {7} dB."
                                         : "{1} joue à {2} LUFS ; dans le mix, {3} est à {4} dB du tout, la "
                                           "référence l'a à {5} dB{6} : fader monté de {7} dB.",
                                     name,
                                     written(lufs),
                                     stemWord(stem),
                                     written(now),
                                     written(wanted),
                                     added,
                                     written(std::abs(volume - strip.volumeDb)));
                change.evidence = {{"lufs", lufs}};
                proposal.changes.push_back(std::move(change));
            }
        }
        else if (strip.role.known)
        {
            // The role's place in this mix moves the fader only beyond the tolerance.
            const auto post = m.integratedLufs + strip.volumeDb;
            const auto gap = post - (roleLevel(role) + mixOffset);
            auto volume = strip.volumeDb + asked;
            if (std::abs(gap) > levelToleranceDb)
                volume -= gap - std::copysign(levelToleranceDb, gap);
            volume =
                clampTo(volume, strip.volumeDb + Bounds::volumeDownDb, strip.volumeDb + Bounds::volumeUpDb);
            volume = std::max(volume, Bounds::floorDb);
            volume = std::round(volume * 10.0) / 10.0;
            if (std::abs(volume - strip.volumeDb) >= 1.0)
            {
                Change change{strip.track, Kind::volume, volume, {}, {}, {}};
                const auto lufs = std::round(m.integratedLufs * 10.0) / 10.0;
                const auto why =
                    std::abs(gap) > levelToleranceDb
                        ? tr(gap > 0.0 ? "pour {1}, c'est {2} dB au-dessus de l'équilibre de ce mix"
                                       : "pour {1}, c'est {2} dB en dessous de l'équilibre de ce mix",
                             aRole(role),
                             written(std::round(std::abs(gap) * 10.0) / 10.0))
                    : asked != axesAsked ? tr("c'est ce que demande la pente de la référence")
                                         : tr("c'est ce que tes axes demandent");
                change.sentence =
                    tr(volume < strip.volumeDb
                           ? "{1} joue à {2} LUFS avant son fader ; {3} : fader baissé de {4} dB."
                           : "{1} joue à {2} LUFS avant son fader ; {3} : fader monté de {4} dB.",
                       name,
                       written(lufs),
                       why,
                       written(std::abs(volume - strip.volumeDb)));
                change.evidence = {{"lufs", lufs}};
                proposal.changes.push_back(std::move(change));
            }
        }

        std::map<std::string, double> eq;
        bool ducked = false;

        // 2. A high-pass where low energy serves nothing.
        const auto cutoff = std::min(roleHighPass(role), Bounds::highPassLimit(role));
        if (strip.role.known && role != MixRole::kick && role != MixRole::bass && cutoff > 40.0)
        {
            if (const auto worst = uselessLow(strip, brief.master, cutoff); worst.has_value())
            {
                const auto level = std::round(m.bandsDb[*worst] * 10.0) / 10.0;
                eq[std::string{internal::highPassFrequency}] = cutoff;
                Change change{strip.track, Kind::equaliser, 0.0, {}, {}, {}};
                change.sentence =
                    tr("{1} avait de l'énergie à {2} ({3} dBFS) qui ne sert pas {4} : coupe-bas à {5} Hz.",
                       name,
                       bandWord(*worst),
                       written(level),
                       theRole(role),
                       written(cutoff, 0));
                change.evidence = {{"bands." + std::to_string(*worst), level}};
                change.parameters = eq;
                proposal.changes.push_back(std::move(change));
            }
        }

        // 3. Carving: the bass makes room for the kick where the kick does
        // not stand over it on its hits, in the octave that carries the
        // kick; the chords make room for the voice or the lead where they
        // overlap, the loudest overlap first.
        for (const auto& margin : brief.margins)
        {
            const auto& hit = brief.strips[margin.hit];
            if (brief.strips[margin.under].track != strip.track || !hit.role.known || !strip.role.known ||
                margin.marginDb >= kickMarginDb || margin.marginDb < kickMarginDb - kickReachDb ||
                eq.find(std::string{internal::mid1Gain}) != eq.end())
                continue;
            const auto stands = std::round(margin.marginDb * 10.0) / 10.0;
            const auto under = stands >= 0.0
                                   ? tr("ne passe {1} que de {2} dB", theRole(MixRole::bass), written(stands))
                                   : tr("reste {1} dB sous {2}", written(-stands), theRole(MixRole::bass));

            // The kick makes the bass duck, as far as brings its margin back to 6 dB, 6 dB
            // at most: the bass keeps its low end between the hits, which a dip takes all the time.
            const auto duck =
                std::round(clampTo(kickMarginDb - margin.marginDb, 1.0, Bounds::maxReductionDb) * 2.0) / 2.0;
            const auto ratio = 4.0;
            const auto threshold =
                std::round((peakTenMsDb(hit.measure) + hit.volumeDb - duck / (1.0 - 1.0 / ratio)) * 10.0) /
                10.0;
            if (!ducked && role == MixRole::bass && hit.role.role == MixRole::kick && !hit.muted &&
                threshold >= -40.0 && threshold <= 0.0)
            {
                ducked = true;
                Change change{strip.track, Kind::sidechain, 0.0, {}, {}, {}};
                change.source = hit.track;
                change.parameters = {{std::string{internal::threshold}, threshold},
                                     {std::string{internal::ratio}, ratio},
                                     {std::string{internal::attack}, 1.0},
                                     {std::string{internal::release},
                                      std::round(clampTo(120.0 - 40.0 * axes.punch,
                                                         Bounds::sidechainMinReleaseMs,
                                                         Bounds::sidechainMaxReleaseMs))},
                                     {std::string{internal::makeup}, 0.0}};
                change.sentence = tr("Sur ses coups, le kick {1} à {2} : {3} baisse d'environ {4} dB à "
                                     "chaque coup du kick, puis revient (sidechain).",
                                     under,
                                     bandWord(margin.band),
                                     name,
                                     written(duck));
                change.evidence = {
                    {"margin." + std::to_string(margin.band) + "." + hit.track.toString(), stands}};
                proposal.changes.push_back(std::move(change));
                continue;
            }
            if (ducked)
                continue;
            const auto depth =
                std::round(clampTo(-3.0 - 1.0 * axes.punch, Bounds::cutDb, -2.0) * 10.0) / 10.0;
            eq[std::string{internal::mid1Frequency}] = bandCentres[margin.band];
            eq[std::string{internal::mid1Gain}] = depth;
            eq[std::string{internal::mid1Q}] = 1.4;
            Change change{strip.track, Kind::equaliser, 0.0, {}, {}, {}};
            change.sentence = tr("Sur ses coups, le kick {1} à {2} : j'ai creusé {3} de {4} dB à {2} pour "
                                 "laisser passer le kick.",
                                 under,
                                 bandWord(margin.band),
                                 name,
                                 written(std::abs(depth)));
            change.evidence = {
                {"margin." + std::to_string(margin.band) + "." + hit.track.toString(), stands}};
            change.parameters = eq;
            proposal.changes.push_back(std::move(change));
        }

        auto byLevel = brief.overlaps;
        std::stable_sort(byLevel.begin(),
                         byLevel.end(),
                         [](const Overlap& lhs, const Overlap& rhs) { return lhs.levelDb > rhs.levelDb; });
        for (const auto& overlap : byLevel)
        {
            const auto& a = brief.strips[overlap.first];
            const auto& b = brief.strips[overlap.second];
            const Brief::Strip* other = nullptr;
            if (a.track == strip.track)
                other = &b;
            else if (b.track == strip.track)
                other = &a;
            if (other == nullptr || !other->role.known || !strip.role.known)
                continue;
            const auto share = std::round(overlap.share * 100.0);

            const bool lead = other->role.role == MixRole::vocal || other->role.role == MixRole::melody;
            if ((role == MixRole::chords || role == MixRole::fx) && lead && overlap.band >= 5 &&
                overlap.band <= 7 && overlap.share >= 0.25 &&
                eq.find(std::string{internal::mid2Gain}) == eq.end())
            {
                const auto depth =
                    std::round(clampTo(-2.5 + 1.5 * axes.focus, Bounds::cutDb, -1.0) * 10.0) / 10.0;
                const auto frequency = bandCentres[overlap.band];
                eq[std::string{internal::mid2Frequency}] = frequency;
                eq[std::string{internal::mid2Gain}] = depth;
                eq[std::string{internal::mid2Q}] = 1.0;
                Change change{strip.track, Kind::equaliser, 0.0, {}, {}, {}};
                change.sentence =
                    tr(plural(other->role.role) ? "{1} et {2} se recouvrent à {3} {4} % du temps : j'ai "
                                                  "creusé {1} de {5} dB à {3} pour que {6} passent devant."
                                                : "{1} et {2} se recouvrent à {3} {4} % du temps : j'ai "
                                                  "creusé {1} de {5} dB à {3} pour que {6} passe devant.",
                       name,
                       (other->name.empty() ? roleLabel(other->role.role) : other->name),
                       bandWord(overlap.band),
                       written(share, 0),
                       written(std::abs(depth)),
                       theRole(other->role.role));
                change.evidence = {
                    {"overlap." + std::to_string(overlap.band) + "." + other->track.toString(), share}};
                change.parameters = eq;
                proposal.changes.push_back(std::move(change));
            }
        }

        // 4. Compression where the crest is far above what the role wants.
        if (const auto wanted = roleCrest(role); wanted.has_value() && strip.role.known)
        {
            const auto aim = *wanted - 2.0 * axes.punch;
            if (m.crestDb > aim + 2.0)
            {
                const auto reduction = clampTo(m.crestDb - aim, 2.0, 5.5);
                const auto ratio = std::round(clampTo(2.5 + 1.0 * axes.punch, 1.5, 4.0) * 10.0) / 10.0;
                const auto peak = peakTenMsDb(m);
                const auto threshold =
                    std::round(clampTo(peak - reduction / (1.0 - 1.0 / ratio), -40.0, 0.0) * 10.0) / 10.0;
                const auto estimated = std::max(0.0, peak - threshold) * (1.0 - 1.0 / ratio);
                const auto crest = std::round(m.crestDb * 10.0) / 10.0;
                Change change{strip.track, Kind::compressor, 0.0, {}, {}, {}};
                change.parameters = {
                    {std::string{internal::threshold}, threshold},
                    {std::string{internal::ratio}, ratio},
                    {std::string{internal::attack}, roleAttack(role)},
                    {std::string{internal::release}, 100.0},
                    {std::string{internal::makeup}, std::round(estimated * 0.5 * 10.0) / 10.0}};
                change.sentence =
                    tr(plural(role) ? "{1} avait un facteur de crête de {2} dB, {3} en veulent environ {4} : "
                                      "compresseur {5}:1, seuil {6} dB, attaque {7} ms, environ {8} dB de "
                                      "réduction sur les passages forts."
                                    : "{1} avait un facteur de crête de {2} dB, {3} en veut environ {4} : "
                                      "compresseur {5}:1, seuil {6} dB, attaque {7} ms, environ {8} dB de "
                                      "réduction sur les passages forts.",
                       name,
                       written(crest),
                       theRole(role),
                       written(aim, 0),
                       written(ratio),
                       written(threshold),
                       written(roleAttack(role), 0),
                       written(estimated));
                change.evidence = {{"crest", crest}};
                proposal.changes.push_back(std::move(change));
            }
        }

        // 6. Space: a voice or a lead that is dry and narrow is sent, low, to a short
        // reverb, a voice to an echo too; the dry sound stays in front. One that already has width
        // (a reverb printed in it, a stereo synth) is left alone, and so is one already sent.
        if (strip.role.known && (role == MixRole::vocal || role == MixRole::melody) &&
            m.sideShare < drySideShare && m.integratedLufs > silenceDb + 1.0)
        {
            std::map<std::string, double> sends;
            if (!strip.toReverb)
                sends["reverb"] = role == MixRole::vocal ? -18.0 : -20.0;
            if (!strip.toEcho && role == MixRole::vocal)
                sends["echo"] = -22.0;
            if (!sends.empty())
            {
                const auto side = std::round(m.sideShare * 100.0) / 100.0;
                Change change{strip.track, Kind::send, 0.0, {}, {}, {}};
                change.parameters = sends;
                change.sentence =
                    tr(sends.contains("echo")
                           ? "{1} est sèche et au centre (la part du côté est de {2}) : envoyée vers une "
                             "réverbération courte à {3} dB et vers un écho, le son sec reste devant."
                           : "{1} est sèche et au centre (la part du côté est de {2}) : envoyée vers une "
                             "réverbération courte à {3} dB, le son sec reste devant.",
                       name,
                       written(side, 2),
                       written(sends.begin()->second));
                if (!sends.contains("reverb"))
                    change.sentence = tr("{1} est sèche et au centre (la part du côté est de {2}) : envoyée "
                                         "vers un écho à {3} dB, le son sec reste devant.",
                                         name,
                                         written(side, 2),
                                         written(sends["echo"]));
                change.evidence = {{"side", side}};
                proposal.changes.push_back(std::move(change));
            }
        }

        // 5. Pans by role, for what sits in the middle and need not.
        if (strip.role.known && std::abs(strip.pan) < 0.05 && !staysCentred(role))
        {
            const auto spread = clampTo(1.0 + 0.6 * axes.width, 0.4, 1.6);
            double pan = 0.0;
            if (role == MixRole::hats)
                pan = 0.25 * spread;
            else if (role == MixRole::percussion)
                pan = (rank % 2 == 0 ? 0.35 : -0.35) * spread;
            else if (role == MixRole::fx)
                pan = (rank % 2 == 0 ? -0.5 : 0.5) * spread;
            else if ((role == MixRole::chords || role == MixRole::melody) && rank > 0)
                pan = (rank % 2 == 1 ? -0.3 : 0.3) * spread;
            pan = std::round(clampTo(pan, -Bounds::maxPan, Bounds::maxPan) * 100.0) / 100.0;
            if (std::abs(pan) >= 0.05)
            {
                const auto correlation = std::round(m.correlation * 100.0) / 100.0;
                Change change{strip.track, Kind::pan, pan, {}, {}, {}};
                change.sentence =
                    tr(pan > 0.0 ? "{1} était au centre, avec une corrélation de {2} entre gauche et droite "
                                   ": placée à {3} % à droite pour ouvrir l'image."
                                 : "{1} était au centre, avec une corrélation de {2} entre gauche et droite "
                                   ": placée à {3} % à gauche pour ouvrir l'image.",
                       name,
                       written(correlation, 2),
                       written(std::abs(pan) * 100.0, 0));
                change.evidence = {{"correlation", correlation}};
                proposal.changes.push_back(std::move(change));
            }
        }
    }

    // A sidechain was set on its kick's fader of before: the threshold follows the fader the rules gave it.
    for (auto& change : proposal.changes)
        if (const auto* kick = brief.find(change.source); change.kind == Kind::sidechain && kick != nullptr)
        {
            auto& threshold = change.parameters[std::string{internal::threshold}];
            threshold = std::round((threshold + faderAfter(proposal, *kick) - kick->volumeDb) * 10.0) / 10.0;
        }
    return proposal;
}

// --- compile -------------------------------------------------------------------

std::vector<std::unique_ptr<Command>> compile(const ProjectState& state,
                                              const Proposal& proposal,
                                              const std::function<PluginId()>& newPluginId,
                                              const std::function<TrackId()>& newInsertId)
{
    std::vector<std::unique_ptr<Command>> commands;

    // Per strip and per effect, the parameters every change asks for, in
    // order: two changes on one equaliser (a high-pass, then a dip) are one
    // equaliser with both.
    struct Wanted
    {
        std::optional<double> volume;
        std::optional<double> pan;
        std::map<std::string, double> equaliser;
        std::map<std::string, double> compressor;
        std::map<std::string, double> ducker; // a compressor of its own, that listens to `source`
        TrackId source;
        std::map<std::string, double> sends; // « reverb », « echo »: a send level
    };
    std::vector<std::pair<TrackId, Wanted>> strips;
    const auto wantedFor = [&strips](TrackId strip) -> Wanted&
    {
        for (auto& [id, wanted] : strips)
        {
            if (id == strip)
                return wanted;
        }
        strips.emplace_back(strip, Wanted{});
        return strips.back().second;
    };
    for (const auto& change : proposal.changes)
    {
        const auto* strip = state.findStrip(change.track);
        if (strip == nullptr || strip->muted)
            continue;
        auto& wanted = wantedFor(change.track);
        switch (change.kind)
        {
        case Kind::volume:
            wanted.volume = change.value;
            break;
        case Kind::pan:
            wanted.pan = change.value;
            break;
        case Kind::equaliser:
            for (const auto& [name, value] : change.parameters)
                wanted.equaliser[name] = value;
            break;
        case Kind::compressor:
            for (const auto& [name, value] : change.parameters)
                wanted.compressor[name] = value;
            break;
        case Kind::send:
            for (const auto& [name, value] : change.parameters)
                wanted.sends[name] = value;
            break;
        case Kind::sidechain:
            if (state.findStrip(change.source) != nullptr)
            {
                for (const auto& [name, value] : change.parameters)
                    wanted.ducker[name] = value;
                wanted.source = change.source;
            }
            break;
        }
    }

    // The bus of the reverb and of the echo: the one that already holds ours, else one
    // made here, once, named after it; the echo on three quarters of a beat.
    std::map<std::string, TrackId> spaces;
    const auto spaceBus = [&](const std::string& which) -> std::optional<TrackId>
    {
        if (const auto made = spaces.find(which); made != spaces.end())
            return made->second;
        const auto identifier = which == "reverb" ? internal::reverb : internal::delay;
        // A bus of its own only: an insert that carries channels and holds one could be asked to send to
        // itself.
        for (const auto& bus : state.buses())
        {
            const bool carries = std::any_of(state.tracks().begin(),
                                             state.tracks().end(),
                                             [&bus](const Track& track) { return track.output == bus.id; });
            if (!carries && lastInternal(bus, identifier) != nullptr)
                return spaces[which] = bus.id;
        }
        if (state.buses().size() + spaces.size() >= ProjectState::maxBuses)
            return std::nullopt;
        const auto id = newInsertId();
        const auto* effect = findInternalEffect(identifier);
        commands.push_back(std::make_unique<AddBus>(id, tr(effect->name)));
        PluginInstance instance{};
        instance.id = newPluginId();
        instance.ref = PluginRef{
            std::string{PluginRef::internalFormat}, std::string{identifier}, std::string{effect->name}};
        if (which == "echo")
            instance.params.push_back(PluginParam{
                std::string{internal::delayTime},
                std::round(clampTo(60000.0 / std::max(1.0, state.tempoAt(0.0)) * 0.75, 20.0, 2000.0))});
        commands.push_back(std::make_unique<InsertPlugin>(id, instance, 0));
        return spaces[which] = id;
    };

    for (const auto& [id, wanted] : strips)
    {
        const auto& strip = *state.findStrip(id);
        if (wanted.volume.has_value() && std::abs(*wanted.volume - strip.volumeDb) > 1e-9)
            commands.push_back(std::make_unique<SetTrackVolume>(id, *wanted.volume));
        for (const auto& [which, level] : wanted.sends)
        {
            if (const auto bus = spaceBus(which); bus.has_value())
                commands.push_back(std::make_unique<SetTrackSend>(id, *bus, level));
        }
        if (wanted.pan.has_value() && std::abs(*wanted.pan - strip.pan) > 1e-9)
            commands.push_back(std::make_unique<SetTrackPan>(id, *wanted.pan));
        if (wanted.equaliser.empty() && wanted.compressor.empty() && wanted.ducker.empty())
            continue;

        // Where its effects go: an insert is its own place; a
        // channel's, its insert when it is alone on it; a channel straight to
        // the master is given one, named after it. No insert left: none.
        const Track* effects = nullptr;
        TrackId target = id;
        if (state.isBus(id))
            effects = &strip;
        else if (const auto* insert = soleInsert(state, strip); insert != nullptr)
        {
            effects = insert;
            target = insert->id;
        }
        else if (state.buses().size() < ProjectState::maxBuses)
        {
            target = newInsertId();
            commands.push_back(std::make_unique<AddBus>(target, strip.name));
            commands.push_back(std::make_unique<SetTrackOutput>(id, target));
        }
        else
            continue;

        // After the plugins already there, never before: the effects of the
        // DAW never bypass what the person chose. An existing one is set.
        const auto count = effects != nullptr ? effects->plugins.size() : std::size_t{0};
        auto end = count;
        std::size_t added = 0;
        const auto existing = [effects](std::string_view identifier)
        { return effects != nullptr ? lastInternal(*effects, identifier) : nullptr; };
        // The compressor that listens to the kick: its own, last in the chain; one already there is
        // set, and turned to the kick asked for.
        const auto duck = [&]
        {
            if (wanted.ducker.empty())
                return;
            if (const auto* found =
                    effects != nullptr ? lastInternal(*effects, internal::compressor, true) : nullptr;
                found != nullptr)
            {
                if (*found->sidechain != wanted.source)
                    commands.push_back(std::make_unique<SetPluginSidechain>(found->id, wanted.source));
                for (const auto& [name, value] : wanted.ducker)
                {
                    if (std::abs(internalValue(*found, name) - value) > 1e-9)
                        commands.push_back(std::make_unique<SetPluginParameter>(found->id, name, value));
                }
                return;
            }
            PluginInstance instance{};
            instance.id = newPluginId();
            instance.ref = PluginRef{std::string{PluginRef::internalFormat},
                                     std::string{internal::compressor},
                                     std::string{findInternalEffect(internal::compressor)->name}};
            instance.sidechain = wanted.source;
            for (const auto& [name, value] : wanted.ducker)
                instance.params.push_back(PluginParam{name, value});
            commands.push_back(std::make_unique<InsertPlugin>(target, instance, count + added));
        };
        const auto place = [&](std::string_view identifier, const std::map<std::string, double>& parameters)
        {
            if (parameters.empty())
                return;
            if (const auto* found = existing(identifier); found != nullptr)
            {
                for (const auto& [name, value] : parameters)
                {
                    if (std::abs(internalValue(*found, name) - value) > 1e-9)
                        commands.push_back(std::make_unique<SetPluginParameter>(found->id, name, value));
                }
                return;
            }
            PluginInstance instance{};
            instance.id = newPluginId();
            const auto* effect = findInternalEffect(identifier);
            instance.ref = PluginRef{
                std::string{PluginRef::internalFormat}, std::string{identifier}, std::string{effect->name}};
            for (const auto& [name, value] : parameters)
                instance.params.push_back(PluginParam{name, value});
            std::sort(instance.params.begin(),
                      instance.params.end(),
                      [](const PluginParam& lhs, const PluginParam& rhs)
                      { return lhs.paramId < rhs.paramId; });
            commands.push_back(std::make_unique<InsertPlugin>(target, instance, end));
            ++end;
            ++added;
        };
        // An equaliser before a compressor already there: it is the order
        // a mixing engineer chains them in.
        if (existing(internal::equaliser) == nullptr && !wanted.equaliser.empty())
        {
            if (const auto* compressor = existing(internal::compressor); compressor != nullptr)
            {
                for (std::size_t index = 0; index < count; ++index)
                {
                    if (effects->plugins[index].id == compressor->id)
                        end = index;
                }
                place(internal::equaliser, wanted.equaliser);
                end = count + 1;
                place(internal::compressor, wanted.compressor);
                duck();
                continue;
            }
        }
        place(internal::equaliser, wanted.equaliser);
        place(internal::compressor, wanted.compressor);
        duck();
    }
    return commands;
}

std::optional<Mastering>
masteringOf(const ProjectState& state, const StreamMeasure& master, std::optional<double> referenceLufs)
{
    // The limiter sits before the master's fader and is tried on the file rendered after it: with the
    // fader off 0 dB the two would differ, so nothing then.
    if (!state.master().plugins.empty() || std::abs(state.master().volumeDb) > 0.05 ||
        master.integratedLufs <= silenceDb + 1.0)
        return std::nullopt;
    Mastering mastering;
    // A reference outside what a released track is (a quiet demo, a crushed master) is not followed there.
    mastering.targetLufs =
        referenceLufs.has_value() ? clampTo(*referenceLufs, -16.0, -8.0) : genreLoudnessLufs;
    const auto wanted = mastering.targetLufs - master.integratedLufs;
    const auto byPeaks = Bounds::masterCeilingDb + Bounds::masterMaxReductionDb - master.truePeakDb;
    mastering.gainDb = std::floor(std::min({wanted, byPeaks, Bounds::masterMaxGainDb}) * 10.0) / 10.0;
    if (mastering.gainDb < 0.5)
        return std::nullopt;
    mastering.held = mastering.gainDb < wanted - 0.05;
    return mastering;
}

std::string
masteringSentence(const Mastering& mastering, double beforeLufs, double reachedLufs, bool reference)
{
    std::string sentence =
        tr(reference ? "Ton mix sortait à {1} LUFS ; ta référence amène vers {2} : limiteur poussé de {3} dB "
                       "sous un plafond de {4} dB, il sort à {5} LUFS."
                     : "Ton mix sortait à {1} LUFS ; un morceau sorti est vers {2} : limiteur poussé de {3} "
                       "dB sous un plafond de {4} dB, il sort à {5} LUFS.",
           written(beforeLufs),
           written(mastering.targetLufs),
           written(mastering.gainDb),
           written(Bounds::masterCeilingDb),
           written(reachedLufs));
    if (mastering.held)
        sentence += tr(" Aller plus loin écraserait plus de {1} dB de crêtes : je m'arrête là.",
                       written(Bounds::masterMaxReductionDb, 0));
    return sentence;
}

std::optional<double> masterTrim(const ProjectState& state, double renderedTruePeakDb)
{
    if (renderedTruePeakDb <= Bounds::masterCeilingDb)
        return std::nullopt;
    const auto current = state.master().volumeDb;
    return std::round((current - (renderedTruePeakDb - Bounds::masterCeilingDb) - 0.2) * 10.0) / 10.0;
}

} // namespace daw::domain::mix
