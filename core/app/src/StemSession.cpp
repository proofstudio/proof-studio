// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "StemSession.h"

#include "daw/domain/Tr.h"
#include "daw/domain/rights/Rights.h"
#include "daw/domain/stems/Laying.h"
#include "daw/domain/stems/Research.h"
#include "daw/domain/transcription/Laying.h"

#include <juce_events/juce_events.h>

#include <cmath>
#include <thread>
#include <utility>

namespace daw::app
{

namespace
{

// How often the panel is told the separation moved: a progress bar, not an
// animation.
constexpr int pollHz = 10;

juce::String toJuce(const std::string& text)
{
    return juce::String::fromUTF8(text.c_str());
}

} // namespace

// The panel reads progress on its own repaints; this timer only says
// "something moved" while a separation runs, ten times a second.
struct StemSession::Poll final : juce::Timer
{
    explicit Poll(StemSession& owner)
        : session{owner}
    {
    }

    void timerCallback() override
    {
        session.sendChangeMessage();
        if ((session.separation_ == nullptr || !session.separation_->running()) &&
            !session.singingNow_.load())
            stopTimer();
    }

    StemSession& session;
};

StemSession::StemSession(Wiring wiring)
    : wiring_{std::move(wiring)}
    , alive_{std::make_shared<std::atomic<bool>>(true)}
    , poll_{std::make_unique<Poll>(*this)}
{
    separation_ = wiring_.fake.empty()
                      ? std::make_unique<StemSeparation>(wiring_.services, wiring_.cache)
                      : std::make_unique<StemSeparation>(wiring_.services, wiring_.cache, wiring_.fake);
    token_ = wiring_.bus.addObserver(*this);
    readDescribed(); // the singer's chant.json, ready before the first phrase
}

StemSession::~StemSession()
{
    wiring_.bus.removeObserver(token_);
    alive_->store(false);
    poll_->stopTimer();
    chant_.reset(); // the service here and its model, let go of
    if (stopSinging_ != nullptr)
        stopSinging_->store(true); // the remote job cancelled at its next look, half a second
    if (singer_.joinable())
        singer_.join();
    if (waker_.joinable())
        waker_.join(); // five seconds at most
    // At most the file being copied: the import checks alive_ between files.
    if (importer_.joinable())
        importer_.join();
}

juce::File StemSession::defaultCache()
{
    const auto local = juce::SystemStats::getEnvironmentVariable("LOCALAPPDATA", {});
    const auto base = local.isNotEmpty()
                          ? juce::File{local}
                          : juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory);
    return base.getChildFile("DAW IA").getChildFile("stems");
}

StemSession::Stage StemSession::stage() const
{
    if (importing_ || singingNow_.load())
        return Stage::separating;
    switch (separation_->stage())
    {
    case StemSeparation::Stage::installing:
        return Stage::installing;
    case StemSeparation::Stage::separating:
        return Stage::separating;
    case StemSeparation::Stage::failed:
        return Stage::failed;
    case StemSeparation::Stage::idle:
    case StemSeparation::Stage::done:
    case StemSeparation::Stage::cancelled:
        break;
    }
    return failure_.empty() ? Stage::idle : Stage::failed;
}

double StemSession::progress() const
{
    if (singingNow_.load()) // the singer says nothing of its steps: the time measured for it
    {
        const auto elapsed = (juce::Time::getMillisecondCounterHiRes() - singStarted_.load()) / 1000.0;
        return std::min(0.95, elapsed / std::max(1.0, singExpected_.load()));
    }
    return separation_->progress();
}

std::string StemSession::status() const
{
    if (!failure_.empty())
        return failure_;
    if (singingNow_.load())
        return singingPhase_.load() == 1   ? tr("La machine distante se réveille…")
               : singingPhase_.load() == 2 ? tr("Le modèle distant chante la phrase…")
                                           : tr("Proof chante la phrase en brouillon, sur ta machine…");
    if (laidNotes() || laidSong())
        return laidSaid_;
    if (importing_)
        return tr("Les stems entrent dans le projet…");
    return separation_->status();
}

void StemSession::startPolling()
{
    poll_->startTimerHz(pollHz);
}

void StemSession::setFailure(std::string message)
{
    failure_ = std::move(message);
    juce::Logger::writeToLog(toJuce("stems: " + failure_));
    sendChangeMessage();
}

void StemSession::killForTest()
{
    if (separation_ != nullptr)
        separation_->killForTest();
}

std::optional<bool> StemSession::research() const
{
    const auto said = wiring_.research ? wiring_.research() : std::optional<bool>{false};
    // Nobody to ask: no.
    return said.has_value() || wiring_.askResearch ? said : std::optional<bool>{false};
}

void StemSession::separate(domain::AudioClipId clip, Quality quality)
{
    if (!domain::rights::allows(domain::rights::Feature::stems))
    {
        setFailure(domain::rights::refusal(domain::rights::Feature::stems));
        return;
    }
    if (importing_ || singingNow_.load())
    {
        setFailure(tr("Une séparation est déjà en cours : attends qu'elle finisse."));
        return;
    }
    failure_.clear();
    const auto heard = heardOf(clip);
    if (!heard)
        return;

    // HTDemucs takes a song's length and a half on the reference laptop: a modest machine keeps Spleeter.
    // Its weights are Meta's, for research only: asked once, Spleeter on a no.
    domain::stems::Asked asked{};
    asked.best = quality == Quality::best;
    asked.light = wiring_.light && wiring_.light();
    asked.research = research();
    if (domain::stems::wayOf(asked) == domain::stems::Way::ask)
    {
        wiring_.askResearch([this, clip] { separate(clip, Quality::best); });
        return;
    }
    const auto model = domain::stems::wayOf(asked) == domain::stems::Way::best ? StemSeparation::Model::best
                                                                               : StemSeparation::Model::fast;
    auto started = separation_->start(heard->first,
                                      heard->second,
                                      model,
                                      [this, clip](domain::Result<StemSeparation::Separated> result)
                                      { finished(clip, std::move(result)); });
    if (!started)
    {
        setFailure(started.error().code == domain::ErrorCode::conflict
                       ? tr("Une séparation est déjà en cours : attends qu'elle finisse.")
                       : started.error().message);
        return;
    }
    juce::Logger::writeToLog("stems: separating " + toJuce(wiring_.state.findAudioClip(clip)->sample.name));
    poll_->startTimerHz(pollHz);
    sendChangeMessage();
}

void StemSession::transcribe(domain::AudioClipId clip, domain::transcription::Role role)
{
    if (!domain::rights::allows(domain::rights::Feature::stems))
    {
        setFailure(domain::rights::refusal(domain::rights::Feature::stems));
        return;
    }
    if (importing_ || singingNow_.load())
    {
        setFailure(tr("Une séparation est déjà en cours : attends qu'elle finisse."));
        return;
    }
    failure_.clear();
    const auto heard = heardOf(clip);
    if (!heard)
        return;

    // A stem Proof laid is transcribed as it is; any other clip is separated first, its stems kept in the
    // cache for « Séparer en stems ».
    const auto* found = wiring_.state.findAudioClip(clip);
    const auto stem = domain::transcription::roleOfStem(found->sample.name).has_value();
#if !DAW_DRUM_NOTES
    if (role == domain::transcription::Role::drums)
    {
        // The words of NO_DRUMS (services, transcription), before anything is separated.
        setFailure(tr("La batterie en notes n'est pas dans cette version de Proof. La mélodie et la basse, "
                      "oui."));
        return;
    }
#endif
    // ADTOF, the drums in notes, is for non-commercial use; HTDemucs for research: both on the
    // person's yes, asked once.
    domain::stems::Asked asked{};
    asked.transcription = true;
    asked.light = wiring_.light && wiring_.light();
    asked.stem = stem;
    asked.drums = role == domain::transcription::Role::drums;
    asked.research = research();
    const auto way = domain::stems::wayOf(asked);
    if (way == domain::stems::Way::ask)
    {
        wiring_.askResearch([this, clip, role] { transcribe(clip, role); });
        return;
    }
    if (way == domain::stems::Way::refuse)
    {
        setFailure(tr("La batterie en notes passe par ADTOF, pour un usage non commercial : tu ne l'as pas "
                      "autorisé. Fichier > Génération > Modèles de recherche le permet."));
        return;
    }
    auto started = separation_->start(
        heard->first,
        heard->second,
        way == domain::stems::Way::best ? StemSeparation::Model::best : StemSeparation::Model::fast,
        [this, clip, role](domain::Result<StemSeparation::Separated> result)
        {
            if (result && result.value().notes)
                layNotes(clip, role, std::move(*result.value().notes));
            else
                finished(clip, std::move(result));
        },
        role,
        stem);
    if (!started)
    {
        setFailure(started.error().code == domain::ErrorCode::conflict
                       ? tr("Une séparation est déjà en cours : attends qu'elle finisse.")
                       : started.error().message);
        return;
    }
    juce::Logger::writeToLog("notes: " + toJuce(found->sample.name));
    poll_->startTimerHz(pollHz);
    sendChangeMessage();
}

std::optional<std::pair<juce::File, std::string>> StemSession::heardOf(domain::AudioClipId clip)
{
    const auto* found = wiring_.state.findAudioClip(clip);
    auto* store = wiring_.store ? wiring_.store() : nullptr;
    if (found == nullptr || store == nullptr)
    {
        setFailure(tr("Rien à séparer : le clip n'est plus là."));
        return std::nullopt;
    }

    // The sample, out of the store under its own extension: the separator
    // reads a format by its name as much as by its bytes.
    const auto source = wiring_.cache.getChildFile("sources").getChildFile(toJuce(
        found->sample.blob.digest + "." + (found->sample.format.empty() ? "wav" : found->sample.format)));
    if (!source.existsAsFile())
    {
        const auto bytes = store->get(found->sample.blob);
        static_cast<void>(source.getParentDirectory().createDirectory());
        if (!bytes || !source.replaceWithData(bytes.value().getData(), bytes.value().getSize()))
        {
            setFailure(tr("Le son du clip ne se lit pas : glisse de nouveau son fichier sur la toile."));
            return std::nullopt;
        }
    }

    // An edited clip is separated as it sounds, since its stems take its place; its render is its own
    // key.
    auto heard = source;
    auto key = found->sample.blob.digest;
    if (found->sample.edit.has_value())
    {
        heard = wiring_.samples.playedFileOf(found->sample, wiring_.state.tempoAt(found->startBeats));
        if (!heard.existsAsFile())
        {
            setFailure(tr("Le son du clip ne s'est pas rendu : réessaie ; si ça recommence, relance Proof."));
            return std::nullopt;
        }
        key = heard.getFileNameWithoutExtension().toStdString();
    }
    return std::pair{heard, key};
}

void StemSession::layNotes(domain::AudioClipId clip,
                           domain::transcription::Role role,
                           StemSeparation::Notes notes)
{
    using domain::transcription::Role;
    const auto* found = wiring_.state.findAudioClip(clip);
    auto* store = wiring_.store ? wiring_.store() : nullptr;
    if (found == nullptr || store == nullptr)
    {
        setFailure(tr("Les notes sont prêtes, mais le clip a été retiré entre-temps : rien n'est posé."));
        return;
    }
    if (notes.heard.empty())
    {
        setFailure(tr("Aucune note entendue dans ce clip."));
        return;
    }

    domain::transcription::Laying laying;
    laying.clip = clip;
    laying.role = role;
    laying.notes = std::move(notes.heard);
    laying.clipSeconds = found->sample.playedSeconds(wiring_.state.tempoAt(found->startBeats));
    laying.clipName = found->sample.name;
    for (std::size_t index = 0; index < 3; ++index)
    {
        laying.tracks[index] = domain::TrackId::generate();
        laying.inserts[index] = domain::TrackId::generate();
        laying.rows[index] = domain::ClipId::generate();
    }
    laying.instrument = domain::PluginId::generate();
    laying.pattern = domain::PatternId::generate();
    laying.placement = domain::PlacementId::generate();
    for (std::size_t index = 0; index < laying.notes.size(); ++index)
        laying.noteIds.push_back(domain::NoteId::generate());
    if (role == Role::drums)
    {
        // Proof's own kick, snare and hat : the shipped kit
        // (assets/sons-livres).
        const std::array<const char*, 3> names{"Kick.wav", "Caisse claire.wav", "Charley fermé.wav"};
        for (std::size_t index = 0; index < names.size(); ++index)
        {
            const auto file =
                wiring_.samples.proofSounds().getChildFile(juce::String::fromUTF8(names[index]));
            auto sound = file.existsAsFile()
                             ? SampleLibrary::importInto(*store, file)
                             : domain::Result<domain::SampleRef>{domain::fail(
                                   domain::ErrorCode::notFound, file.getFullPathName().toStdString())};
            if (!sound)
            {
                setFailure(tr("Les sons de Proof manquent pour la batterie : {1}", sound.error().message));
                return;
            }
            laying.drumSounds[index] = sound.value();
            laying.drumSounds[index].name =
                (wiring_.samples.titleOf(file) + file.getFileExtension()).toStdString();
        }
    }

    auto commands = domain::transcription::commandsFor(wiring_.state, laying);
    if (!commands)
    {
        setFailure(commands.error().message);
        return;
    }
    domain::GroupOptions group{};
    group.label = domain::transcription::groupLabel(laying);
    // Heard in a song, not played by the person: the style learning never reads them as theirs
    // (MachineNotes).
    group.origin.actor = domain::Actor::generator;
    auto done = wiring_.bus.executeGroup(std::move(commands).value(), group);
    if (!done)
    {
        setFailure(tr("Les notes n'ont pas pu être posées : {1}", done.error().message));
        return;
    }
    if (!done.value().empty() && done.value().front().group.has_value())
    {
        pending_ = done.value().front().group->id.toString();
        pendingTracks_.assign(laying.tracks.begin(), laying.tracks.end());
        sung_ = false;
    }

    const auto* pattern = wiring_.state.findPattern(laying.pattern);
    std::size_t written = 0;
    for (const auto& row : pattern != nullptr ? pattern->clips : std::vector<domain::Clip>{})
        written += row.notes.size();
    const auto bars =
        pattern != nullptr
            ? static_cast<int>(std::ceil(pattern->lengthBeats / wiring_.state.beatsPerBar() - 1e-9))
            : 0;
    laidSaid_ = tr(role == Role::drums ? "{1} coups · {2}{2| mesure| mesures}"
                                       : "{1} notes · {2}{2| mesure| mesures}",
                   written,
                   bars);
    if (notes.left > 0)
        laidSaid_ += tr(" · {1}{1| douteuse laissée| douteuses laissées}", notes.left);
    juce::Logger::writeToLog(
        toJuce("notes: " + laying.clipName + ", " + laidSaid_ + " (" + notes.signature + ")"));
    sendChangeMessage();
}

void StemSession::cancel()
{
    ++generation_; // an import in flight is dropped when it answers
    importing_ = false;
    separation_->cancel();
    // The phrase here stopped, its model kept: done at once (the service may still be loading, 70 s), its
    // « cancelled » dropped when it comes.
    if (chant_ != nullptr && singingNow_.load() && singingId_ != 0)
    {
        chant_->send(R"({"id": )" + juce::String{static_cast<juce::int64>(singingId_)} +
                     R"(, "method": "cancel"})");
        singingId_ = 0;
        singingNow_.store(false);
        chant_->keepFromNow();
    }
    if (stopSinging_ != nullptr)
        stopSinging_->store(true);
    juce::Logger::writeToLog(juce::String::fromUTF8("stems: annulé"));
    sendChangeMessage();
}

void StemSession::finished(domain::AudioClipId clip, domain::Result<StemSeparation::Separated> result)
{
    if (!result)
    {
        setFailure(result.error().message);
        return;
    }

    auto* store = wiring_.store ? wiring_.store() : nullptr;
    if (store == nullptr || wiring_.state.findAudioClip(clip) == nullptr)
    {
        setFailure(tr("Les stems sont prêts, mais le clip a été retiré entre-temps : rien n'est posé."));
        return;
    }

    // Into the store off the message thread: a digest and a copy of four
    // files the length of the song take seconds, and the window must not
    // stop for them (--verify-stems saw 656 ms for 20 s of audio).
    importing_ = true;
    const auto generation = generation_;
    sendChangeMessage();
    if (importer_.joinable())
        importer_.join();
    juce::Logger::writeToLog("stems: import started");
    importer_ = std::thread{[alive = alive_,
                             store,
                             clip,
                             generation,
                             separated = std::move(result).value(),
                             hold = std::exchange(importHoldMs_, 0),
                             this]() mutable
                            {
                                for (int waited = 0; waited < hold && alive->load(); waited += 20)
                                    juce::Thread::sleep(20);
                                std::map<std::string, domain::Result<domain::SampleRef>> imported;
                                for (const auto name : domain::stems::names)
                                {
                                    if (!alive->load())
                                        return; // the session, and the store after it, are going
                                    const auto file = separated.stems.find(std::string{name});
                                    imported.emplace(std::string{name},
                                                     file == separated.stems.end()
                                                         ? domain::Result<domain::SampleRef>{domain::fail(
                                                               domain::ErrorCode::notFound, "missing stem")}
                                                         : SampleLibrary::importInto(*store, file->second));
                                }
                                juce::MessageManager::callAsync(
                                    [alive,
                                     store,
                                     clip,
                                     generation,
                                     separated = std::move(separated),
                                     imported = std::move(imported),
                                     this]() mutable
                                    {
                                        if (!alive->load() || generation != generation_)
                                            return;
                                        lay(store, clip, std::move(separated), std::move(imported));
                                    });
                            }};
}

void StemSession::lay(engine::ContentStore* store,
                      domain::AudioClipId clip,
                      StemSeparation::Separated separated,
                      std::map<std::string, domain::Result<domain::SampleRef>> imported)
{
    importing_ = false;
    const auto* found = wiring_.state.findAudioClip(clip);
    if (found == nullptr || (wiring_.store ? wiring_.store() : nullptr) != store)
    {
        setFailure(tr("Les stems sont prêts, mais le clip a été retiré entre-temps : rien n'est posé."));
        return;
    }

    domain::stems::Laying laying;
    laying.sourceName = found->sample.name;
    laying.startBeats = found->startBeats;
    laying.replaced = clip;
    for (const auto name : domain::stems::names)
    {
        auto& sample = imported.at(std::string{name});
        if (!sample)
        {
            setFailure(tr("Le stem {1} n'a pas pu entrer dans le projet : {2}",
                          std::string{name},
                          sample.error().message));
            return;
        }
        auto named = sample.value();
        named.name = std::string{domain::stems::label(name)} + " — " + laying.sourceName;
        laying.stems.push_back(domain::stems::Stem{std::string{name},
                                                   named,
                                                   domain::TrackId::generate(),
                                                   domain::AudioClipId::generate(),
                                                   domain::TrackId::generate()});
    }

    auto commands = domain::stems::commandsFor(wiring_.state, laying);
    if (!commands)
    {
        setFailure(commands.error().message);
        return;
    }
    domain::GroupOptions group{};
    group.label = domain::stems::groupLabel(laying);
    auto done = wiring_.bus.executeGroup(std::move(commands).value(), group);
    if (!done)
    {
        setFailure(tr("Les stems n'ont pas pu être posés : {1}", done.error().message));
        return;
    }
    if (!done.value().empty() && done.value().front().group.has_value())
    {
        pending_ = done.value().front().group->id.toString();
        pendingTracks_.clear();
        for (const auto& stem : laying.stems)
            pendingTracks_.push_back(stem.track);
        sung_ = false;
    }
    laidSaid_.clear(); // the card is of these stems now, not of notes laid before

    Laid laid;
    for (const auto& stem : laying.stems)
        laid.tracks.push_back(stem.track);
    laid.files = separated.stems;
    laid.signature = separated.signature;
    laid.fromCache = separated.fromCache;
    laid.seconds = separated.seconds;
    laid_ = std::move(laid);
    juce::Logger::writeToLog("stems: " + toJuce(laying.sourceName) + juce::String::fromUTF8(" posé en ") +
                             juce::String(static_cast<int>(laying.stems.size())) + " pistes");
    sendChangeMessage();
}

void StemSession::onUndone(const domain::Receipt& receipt)
{
    if (pending_ && receipt.group && receipt.group->id.toString() == *pending_)
        keep();
}

void StemSession::keep()
{
    pending_.reset();
    pendingTracks_.clear();
    laidSaid_.clear();
    sung_ = false;
    sendChangeMessage();
}

std::string StemSession::refuse()
{
    if (!pending_)
        return {};
    // Still the last thing done: a Ctrl+Z would take its group back.
    const auto top = wiring_.bus.undoGroup();
    std::string said;
    if (top && top->toString() == *pending_)
        static_cast<void>(wiring_.bus.undo());
    else if (sung_)
        said = tr(
            "Le chant reste : d'autres changements sont venus après lui (Ctrl+Z les défait dans l'ordre).");
    else if (laidSaid_.empty())
        said = tr("Les stems restent : d'autres changements sont venus après eux (Ctrl+Z les défait dans "
                  "l'ordre).");
    else
        said = tr("Les notes restent : d'autres changements sont venus après elles (Ctrl+Z les défait dans "
                  "l'ordre).");
    keep();
    return said;
}

domain::Value StemSession::startFromCopilot(const domain::Value& arguments)
{
    using domain::Value;
    const auto clipText = arguments.stringAt("clipId");
    if (!clipText || !domain::AudioClipId::parse(clipText.value()))
        return Value::object(
            {{"started", Value{false}}, {"status", Value{tr("clipId manquant ou illisible").view()}}});
    const auto clip = domain::AudioClipId::parse(clipText.value()).value();

    const auto quality = arguments.stringAt("quality");
    separate(clip, quality && quality.value() == "fast" ? Quality::fast : Quality::best);
    return Value::object(
        {{"started", Value{failure_.empty()}},
         {"status", Value{status()}},
         {"says",
          Value{tr("La séparation tourne en fond, plusieurs minutes ; sa progression s'affiche dans la "
                   "playlist et la personne peut l'annuler. Les stems remplaceront le clip, sur quatre "
                   "pistes, en une seule entrée d'historique.")
                    .view()}}});
}

} // namespace daw::app
