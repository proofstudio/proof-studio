// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/ui/model/DoorSamples.h"

#include "daw/domain/Tr.h"
#include "daw/domain/commands/MixCommands.h"
#include "daw/domain/commands/SampleCommands.h"
#include "daw/domain/commands/TrackCommands.h"
#include "daw/domain/copilot/DoorTools.h"
#include "daw/domain/direction/Direction.h"
#include "daw/domain/kit/Choice.h"
#include "daw/ui/model/NewProject.h"
#include "daw/ui/model/SampleTuning.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <filesystem>
#include <optional>
#include <system_error>
#include <utility>

namespace daw::ui::door
{
namespace
{

namespace fs = std::filesystem;
using domain::Value;

juce::String utf8(const std::string& text)
{
    return juce::String::fromUTF8(text.c_str());
}

// The real path, links and junctions resolved; nothing for a file or folder that is not there.
std::optional<fs::path> realPath(const juce::File& file)
{
    std::error_code error;
    auto real = fs::canonical(fs::path{file.getFullPathName().toWideCharPointer()}, error);
    if (error)
        return std::nullopt;
    return real;
}

bool inside(const fs::path& file, const fs::path& root)
{
    const auto relative = file.lexically_relative(root);
    return !relative.empty() && *relative.begin() != fs::path{".."} && relative != fs::path{"."};
}

std::vector<juce::File> rootsOf(const SampleHost& samples)
{
    auto roots = samples.folders();
    if (samples.proofSounds() != juce::File{})
        roots.push_back(samples.proofSounds());
    return roots;
}

domain::Error refusal(std::string message)
{
    return domain::Error{domain::ErrorCode::invalidPayload, std::move(message)};
}

template <typename IdType>
domain::Result<IdType> idAt(const Value& payload, std::string_view key)
{
    auto text = payload.stringAt(key);
    if (!text)
        return refusal(tr("{1} : un identifiant", key));
    auto parsed = IdType::parse(text.value());
    if (!parsed)
        return domain::fail(parsed.error().code, std::string{key} + " : " + parsed.error().message);
    return parsed.value();
}

domain::Result<domain::SampleRef> importAt(const Value& payload, SampleHost* samples)
{
    if (samples == nullptr)
        return domain::fail(domain::ErrorCode::notFound, tr("pas de sons dans ce processus"));
    const auto path = payload.stringAt("sample");
    if (!path)
        return refusal(tr("sample : le chemin d'un son, tel que samples.search le rend"));
    auto file = allowedSample(*samples, path.value());
    if (!file)
        return file.error();
    auto imported = samples->import(file.value());
    if (!imported)
        return domain::fail(imported.error().code, "sample : " + imported.error().message);
    return imported;
}

// The role words of sampler.add, to the mix role a channel keeps.
std::optional<domain::MixRole> mixRoleOf(std::string_view role)
{
    if (role == "kick")
        return domain::MixRole::kick;
    if (role == "snare" || role == "clap")
        return domain::MixRole::snare;
    if (role == "hats" || role == "openhat")
        return domain::MixRole::hats;
    if (role == "perc")
        return domain::MixRole::percussion;
    if (role == "808")
        return domain::MixRole::bass;
    return std::nullopt;
}

// « do », « ré# », « Sib », « C# », « Db » : the pitch class, 0 is C.
std::optional<int> pitchClassOf(std::string text)
{
    std::string lower;
    for (const auto character : text)
        lower.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(character))));
    constexpr std::array<std::pair<std::string_view, int>, 15> names{{{"do", 0},
                                                                      {"ré", 2},
                                                                      {"re", 2},
                                                                      {"mi", 4},
                                                                      {"fa", 5},
                                                                      {"sol", 7},
                                                                      {"la", 9},
                                                                      {"si", 11},
                                                                      {"c", 0},
                                                                      {"d", 2},
                                                                      {"e", 4},
                                                                      {"f", 5},
                                                                      {"g", 7},
                                                                      {"a", 9},
                                                                      {"b", 11}}};
    for (const auto& [name, pitchClass] : names)
    {
        if (!lower.starts_with(name))
            continue;
        const auto rest = std::string_view{lower}.substr(name.size());
        if (rest.empty())
            return pitchClass;
        if (rest == "#" || rest == "\xE2\x99\xAF" || rest == " dièse")
            return (pitchClass + 1) % 12;
        if (rest == "b" || rest == "\xE2\x99\xAD" || rest == " bémol")
            return (pitchClass + 11) % 12;
    }
    return std::nullopt;
}

domain::Result<Step> samplerAdd(const domain::ProjectState& state, const Value& payload, SampleHost* samples)
{
    auto trackId = idAt<domain::TrackId>(payload, "trackId");
    if (!trackId)
        return trackId.error();
    auto sample = importAt(payload, samples);
    if (!sample)
        return sample.error();

    std::optional<domain::MixRole> role;
    std::string roleWord;
    if (const auto asked = payload.stringAt("role"); asked)
    {
        roleWord = asked.value();
        role = mixRoleOf(roleWord);
        if (!role.has_value())
            return refusal(tr("role : kick, snare, clap, hats, openhat, perc ou 808"));
    }

    // The channel's name: the one given, else the sound's, as under the rack; an open hat says so, since its
    // mix role is the hats'.
    auto name = samples->titleOf(juce::File{utf8(payload.stringAt("sample").value())}).toStdString();
    if (const auto given = payload.stringAt("name"); given && !given.value().empty())
        name = given.value();
    else if (roleWord == "openhat" && !juce::String{utf8(name)}.toLowerCase().contains("open") &&
             !juce::String{utf8(name)}.toLowerCase().contains("oh"))
        name = tr("Charley ouvert");

    Step out{};
    if (const auto* asked = payload.find("insertId"); asked != nullptr && !asked->isNull())
    {
        auto insertId = idAt<domain::TrackId>(payload, "insertId");
        if (!insertId)
            return insertId.error();
        if (state.isBus(insertId.value()))
        {
            // An insert already there: the channel joins it, as several channels of FL share one.
            out.commands.push_back(std::make_unique<domain::AddTrack>(trackId.value(), name, 0.0));
            out.commands.push_back(
                std::make_unique<domain::SetTrackOutput>(trackId.value(), insertId.value()));
        }
        else if (state.findTrack(insertId.value()) != nullptr)
            return refusal(tr("insertId : ce canal n'est pas un insert"));
        else
            out.commands.push_back(
                std::make_unique<domain::AddTrack>(trackId.value(), name, 0.0, insertId.value()));
    }
    else
    {
        // Its own insert, as a sound glided under the rack gets one (ChannelRackPanel::dropSample).
        out.commands.push_back(
            std::make_unique<domain::AddTrack>(trackId.value(), name, 0.0, domain::TrackId::generate()));
    }
    out.commands.push_back(std::make_unique<domain::SetTrackSample>(trackId.value(), sample.value()));
    if (role.has_value())
        out.commands.push_back(std::make_unique<domain::SetTrackRole>(trackId.value(), role));
    return out;
}

domain::Result<Step>
samplerReplace(const domain::ProjectState& state, const Value& payload, SampleHost* samples)
{
    auto trackId = idAt<domain::TrackId>(payload, "trackId");
    if (!trackId)
        return trackId.error();
    const auto* track = state.findTrack(trackId.value());
    if (track == nullptr || state.isBus(track->id))
        return domain::fail(domain::ErrorCode::notFound, tr("trackId : aucun canal de ce nom"));
    auto sample = importAt(payload, samples);
    if (!sample)
        return sample.error();

    Step out{};
    // « Remplacer ce son »: a sound tuned by its page, the new one tuned to the same note.
    const auto bpm = state.tempoAt(0.0);
    if (track->sample.has_value())
        if (const auto tuned = tunedClassOf(
                *track->sample,
                [samples, &track]() -> std::optional<domain::kit::Features>
                {
                    const auto kept = samples->measureKept(*track->sample);
                    return kept ? std::optional{kept->features} : std::nullopt;
                },
                bpm);
            tuned.has_value())
            if (const auto measured = samples->measureKept(sample.value()); measured.has_value())
                out.told =
                    tr("« {1} » {2}", track->name, tuneOnto(sample.value(), measured->features, bpm, *tuned));
    out.commands = newProject::sampleOn(*track, std::move(sample).value());
    return out;
}

domain::Result<Step> sampleTune(const domain::ProjectState& state, const Value& payload, SampleHost* samples)
{
    auto trackId = idAt<domain::TrackId>(payload, "trackId");
    if (!trackId)
        return trackId.error();
    const auto* track = state.findTrack(trackId.value());
    if (track == nullptr || !track->sample.has_value())
        return domain::fail(domain::ErrorCode::notFound, tr("trackId : aucun canal sampler de ce nom"));
    if (samples == nullptr)
        return domain::fail(domain::ErrorCode::notFound, tr("pas de sons dans ce processus"));

    const auto target = payload.stringAt("target");
    if (!target)
        return refusal(tr("target : « tonique » ou un nom de note"));
    std::optional<int> targetClass;
    if (target.value() == "tonique" || target.value() == "tonic")
    {
        const auto combined = domain::direction::combine(state.direction());
        if (!combined.key.has_value())
            return refusal(tr("target : la Direction n'a pas de tonalité ; donne une note (do, ré#…)"));
        targetClass = combined.key->tonic;
    }
    else
        targetClass = pitchClassOf(target.value());
    if (!targetClass.has_value())
        return refusal(tr("target : « {1} » n'est pas une note (do, ré#, sib, C#, Db…)", target.value()));

    const auto measured = samples->measureKept(*track->sample);
    if (!measured.has_value())
        return domain::fail(domain::ErrorCode::notFound,
                            tr("le son de « {1} » n'a pas pu être lu", track->name));
    const auto bpm = state.tempoAt(0.0);
    const auto tuning = tuningOf(measured->features, track->sample->editOrNeutral(), bpm, *targetClass);
    if (!tuning.pitched)
        return domain::fail(
            domain::ErrorCode::invalidArgument,
            tr("« {1} » : {2} (un son sans note ne s'accorde pas)", track->name, tuning.measured));

    Step out{};
    out.told = tr("« {1} » mesuré : {2} ; accordé : {3}", track->name, tuning.measured, tuning.said);
    if (tuning.proposed.has_value())
        out.commands.push_back(std::make_unique<domain::EditSample>(track->id, tuning.proposed));
    return out;
}

} // namespace

domain::Result<juce::File> allowedSample(const SampleHost& samples, std::string_view path)
{
    const auto text = utf8(std::string{path});
    if (!juce::File::isAbsolutePath(text))
        return refusal(tr("sample : un chemin complet, tel que samples.search le rend"));
    const auto real = realPath(juce::File{text});
    if (!real.has_value())
        return domain::fail(domain::ErrorCode::notFound, tr("sample : aucun fichier à ce chemin"));
    // Inside a folder once both are resolved; or, as the browser lists it, under the folder as given, « .. »
    // taken away first: a junction the person put in a folder of hers is hers (the index goes through it).
    const auto given = fs::path{juce::File{text}.getFullPathName().toWideCharPointer()}.lexically_normal();
    for (const auto& root : rootsOf(samples))
    {
        const auto folder = realPath(root);
        const auto named = fs::path{root.getFullPathName().toWideCharPointer()}.lexically_normal();
        if ((folder.has_value() && inside(*real, *folder)) || inside(given, named))
            return juce::File{juce::String{real->wstring().c_str()}};
    }
    return refusal(tr("sample : ce son n'est dans aucun dossier du navigateur de Proof ; ajoute son dossier "
                      "(samples.add_folder) ou prends un son que samples.search rend"));
}

Value searchAnswer(const SampleHost& samples, const Value& arguments)
{
    const auto index = samples.searchIndex();
    if (index == nullptr)
        return Value::object({{"sons", Value::array({})},
                              {"mesure",
                               Value{std::string{tr("La liste des sons se fait encore : redemande dans un "
                                                    "instant.")}}}});
    const auto asked = arguments.stringAt("query");
    const auto query = readQuery(asked ? asked.value() : std::string{});
    auto found = searchSounds(*index, query, [](const SearchEntry&) { return true; });
    std::size_t limit = 20;
    if (const auto most = arguments.intAt("limit"); most && most.value() > 0)
        limit = static_cast<std::size_t>(std::min<std::int64_t>(most.value(), 100));

    const auto proof = realPath(samples.proofSounds());
    Value::Array sounds;
    for (const auto entry : found)
    {
        if (sounds.size() >= limit)
            break;
        const auto& one = (*index)[entry];
        const juce::File file{utf8(one.path)};
        Value::Object sound{{"sample", Value{one.path}}, {"nom", Value{file.getFileName().toStdString()}}};
        if (const auto real = realPath(file); proof.has_value() && real.has_value() && inside(*real, *proof))
            sound.emplace_back("sonDeProof", Value{true});
        if (one.facts.has_value())
        {
            const auto& facts = *one.facts;
            if (facts.role.has_value())
                sound.emplace_back("role", Value{std::string{domain::kit::nameOf(*facts.role)}});
            if (facts.features.pitched)
                sound.emplace_back("note",
                                   Value{describePitch(facts.features.pitchClass, facts.features.cents)});
            sound.emplace_back("secondes", Value{std::round(facts.seconds * 100.0) / 100.0});
            if (facts.loop.loop)
                sound.emplace_back("boucle", Value{true});
            if (facts.loop.bpm.has_value())
                sound.emplace_back("bpm", Value{std::round(*facts.loop.bpm * 10.0) / 10.0});
            if (facts.bright != 0)
                sound.emplace_back("brillance",
                                   Value{std::string{tr(facts.bright < 0 ? "sombre" : "clair##recherche")}});
            if (facts.length != 0)
                sound.emplace_back("longueur", Value{std::string{tr(facts.length < 0 ? "court" : "long")}});
        }
        else
            sound.emplace_back("mesure", Value{std::string{tr("pas encore mesuré")}});
        sounds.push_back(Value::object(std::move(sound)));
    }
    return Value::object({{"sons", Value::array(std::move(sounds))},
                          {"trouves", Value{static_cast<std::int64_t>(found.size())}}});
}

Value foldersAnswer(const SampleHost& samples, const std::string& measuring)
{
    const auto counts = samples.searchFolders();
    Value::Array folders;
    for (const auto& folder : samples.folders())
    {
        const auto path = folder.getFullPathName().toStdString();
        Value::Object one{{"dossier", Value{path}}};
        if (counts != nullptr)
            if (const auto found = counts->find(path); found != counts->end())
                one.emplace_back("sons", Value{static_cast<std::int64_t>(found->second)});
        folders.push_back(Value::object(std::move(one)));
    }
    Value::Object out{{"dossiers", Value::array(std::move(folders))}, {"mesure", Value{measuring}}};
    if (samples.proofSounds() != juce::File{})
        out.emplace_back("sonsDeProof", Value{samples.proofSounds().getFullPathName().toStdString()});
    return Value::object(std::move(out));
}

domain::Result<Step> soundCommandsOf(const domain::ProjectState& state,
                                     const domain::CommandQueue::Step& step,
                                     SampleHost& samples)
{
    namespace tools = domain::copilot;
    if (step.type == tools::samplerAddName)
        return samplerAdd(state, step.payload, &samples);
    if (step.type == tools::samplerReplaceName)
        return samplerReplace(state, step.payload, &samples);
    if (step.type == tools::sampleTuneName)
        return sampleTune(state, step.payload, &samples);
    return domain::fail(domain::ErrorCode::notFound, tr("pas un outil des sons : {1}", step.type));
}

} // namespace daw::ui::door
