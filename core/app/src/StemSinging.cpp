// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "RunPodCall.h"
#include "StemSession.h"
#include "daw/domain/Tr.h"
#include "daw/domain/commands/SampleCommands.h"
#include "daw/domain/commands/TrackCommands.h"
#include "daw/domain/commands/TransportCommands.h"
#include "daw/domain/lyrics/Lyrics.h"
#include "daw/domain/rights/Rights.h"
#include "daw/ui/model/SingerLine.h"

#include <juce_events/juce_events.h>

#include <algorithm>
#include <chrono>
#include <memory>
#include <utility>
#include <vector>

// The door « Chanter »: a row of notes and its lyrics, sung by
// `daw-services chant`, one process a phrase, then laid as an audio clip on a track of its own, in one
// group, kept or refused as the stems are.

namespace daw::app
{

namespace
{

juce::String toJuce(const std::string& text)
{
    return juce::String::fromUTF8(text.c_str());
}

// The remote singer: RunPod's serverless endpoint, asked by /run and
// followed by /status (a /runsync held open is what a network gone left hanging).
constexpr const char* runpodBase = "https://api.runpod.ai/v2/";
constexpr double queueAlone = 30.0; // seconds in the queue with no machine starting: a draft here instead
constexpr double queueAtMost = 180.0;
constexpr auto noNetwork = trKey("Pas de réseau : le modèle distant ne répond pas. Rechante : Proof chantera "
                                 "en brouillon sur ta machine.");
constexpr auto noNetworkNoDraft =
    trKey("Pas de réseau : le modèle distant ne répond pas. Rechante quand il est revenu.");

using runpod::call;
using runpod::noMachine;

} // namespace

juce::var StemSession::described() const
{
    readDescribed();
    return described_.get();
}

void StemSession::readDescribed() const
{
    const auto folder = wiring_.singerFolder ? wiring_.singerFolder() : juce::File{};
    if (!described_.valid() || folder.getFullPathName() != describedFolder_)
    {
        describedFolder_ = folder.getFullPathName();
        described_ = std::async(std::launch::async,
                                [folder]
                                {
                                    // No folder chosen: nothing is read (a relative chant.json would be the
                                    // working directory's).
                                    return folder == juce::File{}
                                               ? juce::var{}
                                               : juce::JSON::parse(folder.getChildFile("chant.json"));
                                })
                         .share();
    }
}

juce::String StemSession::pointOf() const
{
    // Never waits: the panel and each note.set_lyrics ask on the message thread; until chant.json is read, no
    // endpoint.
    readDescribed();
    if (described_.wait_for(std::chrono::seconds{0}) != std::future_status::ready)
        return {};
    // The folder's first; else what a person pasted with their key.
    auto point = described_.get().getProperty("distant", {}).getProperty("point", {}).toString();
    if (point.isEmpty() && wiring_.remotePoint)
        point = wiring_.remotePoint();
    return ui::singerPoint(point.toStdString()) ? point : juce::String{};
}

bool StemSession::singsRemotely() const
{
    return wiring_.singer != "fake" && wiring_.singer != "soulx" && wiring_.remoteKey &&
           wiring_.remoteKey().isNotEmpty() && pointOf().isNotEmpty();
}

void StemSession::onExecuted(const domain::Receipt& receipt)
{
    if (receipt.type != "note.set_lyrics" || !sings() || !singsRemotely() || waking_.load() ||
        !domain::rights::allows(domain::rights::Feature::singing))
        return;
    // A worker kept warm is asked again within the minute for nothing: once a minute at most.
    const auto now = juce::Time::currentTimeMillis();
    if (now - wokenAt_ < 60'000)
        return;
    wokenAt_ = now;
    if (waker_.joinable())
        waker_.join(); // ended: waking_ was false
    waking_.store(true);
    waker_ = std::thread(
        [this, key = wiring_.remoteKey(), url = juce::String{runpodBase} + pointOf() + "/run"]
        {
            // Its answer does not matter: the job only starts a machine, which loads the model.
            static_cast<void>(call(key, url, R"({"input":{"phrases":[]}})", 5000));
            waking_.store(false);
        });
    juce::Logger::writeToLog(juce::String::fromUTF8("chant: la machine distante réveillée"));
}

void StemSession::sing(domain::ClipId row, double startBeats)
{
    using domain::rights::Feature;
    if (!domain::rights::allows(Feature::singing))
    {
        setFailure(domain::rights::refusal(Feature::singing));
        return;
    }
    if (!sings())
    {
        setFailure(tr("Le chant est éteint : Fichier > Génération > Chanter les mélodies."));
        return;
    }
    if (importing_ || singingNow_.load() || separation_->running())
    {
        setFailure(tr("Proof travaille déjà : attends qu'il finisse."));
        return;
    }
    failure_.clear();

    const auto* clip = wiring_.state.findClip(row);
    const auto phrase =
        clip != nullptr ? domain::lyrics::sung(clip->notes) : std::vector<domain::lyrics::Sung>{};
    if (phrase.empty())
    {
        setFailure(tr("Rien à chanter : ces notes n'ont pas de paroles (Ctrl+L les écrit)."));
        return;
    }

    // The CI's singer runs with the services' Python; the real one with the Python its folder names, or on
    // the endpoint that folder names.
    const auto fake = wiring_.singer == "fake"; // --chant-modele soulx: a check on the real singer
    const auto drafting = std::exchange(draftNext_, false); // the one phrase after the endpoint failed
    if (!fake)
        static_cast<void>(
            described()); // a click waits for chant.json, read since the opening (pointOf does not)
    const auto reachable = singsRemotely();
    if (wiring_.singer == "distant" && !reachable)
    {
        setFailure(tr("Le chanteur distant n'est pas réglé : Fichier > Génération > Clé de RunPod."));
        return;
    }
    const auto folder = !fake && wiring_.singerFolder ? wiring_.singerFolder() : juce::File{};
    auto python = wiring_.services.getChildFile(".venv").getChildFile("Scripts").getChildFile("python.exe");
    juce::String voice;
    auto remote = reachable;
    auto canDraft = fake;
    if (!fake)
    {
        const auto read = described();
        const auto named = read.getProperty("python", {}).toString();
        canDraft = named.isNotEmpty();
        remote = reachable && !(drafting && canDraft); // no singer here: the endpoint again
        if (!canDraft && !remote)
        {
            setFailure(
                tr("Le dossier du chant n'est pas réglé, ou n'a pas de chant.json : rien n'est chanté."));
            return;
        }
        python = folder.getChildFile(named);
        // shortcut: the first voice of the folder, one voice today; a choice on the card when there are two.
        if (const auto* voices = read.getProperty("voix", {}).getDynamicObject())
            if (voices->getProperties().size() > 0)
                voice = voices->getProperties().getName(0).toString();
        // shortcut: no folder names a voice, so the endpoint is asked for the
        // starting voice by its name there; the endpoint refuses an empty one. A choice when there are two.
        if (remote && voice.isEmpty())
            voice = "D";
    }

    const auto work = wiring_.cache.getChildFile("chant");
    static_cast<void>(work.createDirectory());
    const auto stamp = juce::Uuid().toString();
    const auto output = work.getChildFile(stamp + ".wav");

    juce::Array<juce::var> notes;
    for (const auto& note : phrase)
    {
        auto* one = new juce::DynamicObject();
        one->setProperty("start", note.startBeats);
        one->setProperty("length", note.lengthBeats);
        one->setProperty("pitch", note.pitch);
        one->setProperty("word", toJuce(note.word));
        one->setProperty("held", note.held);
        notes.add(juce::var{one});
    }
    auto* request = new juce::DynamicObject();
    request->setProperty("bpm", wiring_.state.tempoAt(startBeats));
    request->setProperty("language", "en");
    request->setProperty("voice", voice);
    request->setProperty("notes", notes);
    const juce::var asking{request};

    const auto* channel = wiring_.state.findTrack(clip->trackId);
    std::string name = tr("{1} chanté", (channel != nullptr ? channel->name : tr("Mélodie")));
    double ends = 0.0;
    for (const auto& note : phrase)
        ends = std::max(ends, note.startBeats + note.lengthBeats);
    if (remote)
    {
        // What leaves the machine: the notes and their words, the tempo, the voice's name. Never a path.
        auto* input = new juce::DynamicObject();
        input->setProperty("phrases", juce::Array<juce::var>{asking});
        input->setProperty("relire", 3); // « Proof relit »: the best understood of three
        auto* job = new juce::DynamicObject();
        job->setProperty("input", juce::var{input});
        singRemotely(row,
                     startBeats,
                     juce::JSON::toString(juce::var{job}, true),
                     output,
                     std::move(name),
                     phrase.size(),
                     canDraft);
        return;
    }
    // Measured on a laptop: 70 s to load, once now, then about 30 s a bar at 8 steps.
    // shortcut: bars of four beats, the ring a little off in another metre.
    const auto loaded = chant_ != nullptr && chant_->running();
    singExpected_.store((loaded ? 0.0 : 70.0) + 30.0 * std::max(1.0, ends / 4.0));
    singingPhase_.store(0);
    const auto generation = ++generation_;
    request->setProperty("id", static_cast<juce::int64>(generation));
    request->setProperty("method", "sing");
    request->setProperty("output", output.getFullPathName());

    // The package from its sources: the model's Python has never heard of daw_services. One process kept
    // loaded (D4, ChantProcess): the model loads with the first phrase, not with each.
    juce::StringArray command{
        python.getFullPathName(),
        "-c",
        "import sys; sys.path.insert(0, sys.argv.pop(1)); "
        "from daw_services.chant.__main__ import main; raise SystemExit(main(sys.argv[1:]))",
        wiring_.services.getChildFile("src").getFullPathName(),
        "--modele",
        fake ? "fake" : "soulx"};
    if (!fake)
        command.addArray(juce::StringArray{"--dossier", folder.getFullPathName()});
    else // a phrase that lasts, as a real one: « Annuler » in a check reaches it in flight
        command.addArray(juce::StringArray{"--delai", "3"});

    // Heard on the service's thread; what ends the phrase goes to the message thread.
    const auto heard =
        [this, alive = alive_, output, startBeats, name = std::move(name), generation, count = phrase.size()](
            const juce::var& event)
    {
        const auto kind = event.getProperty("event", {}).toString();
        const auto id = static_cast<juce::int64>(event.getProperty("id", -1));
        const auto gone = kind == "error" && event.getProperty("code", {}).toString() == "gone";
        if ((id != static_cast<juce::int64>(generation) && !gone) ||
            (kind != "sing" && kind != "error" && kind != "cancelled"))
            return; // checking, checked, loaded: the card's ring counts on
        if (kind == "cancelled")
            cancelsHeard_.fetch_add(1);
        const auto failure = event.getProperty("message", {}).toString().toStdString();
        juce::MessageManager::callAsync(
            [this, alive, output, startBeats, name, generation, count, kind, failure]
            {
                if (!alive->load() || generation != singingId_ || !singingNow_.load())
                    return; // a phrase before this one, one cancelled, or the session gone
                singingNow_.store(false);
                singingId_ = 0; // a late word of this process never ends a remote phrase
                // A refused load stays refused in a kept process (sons.run): let it go, the next one rereads.
                if (chant_ != nullptr)
                {
                    if (kind == "error")
                        chant_->stop();
                    else
                        chant_->keepFromNow();
                }
                if (generation != generation_ || kind == "cancelled") // cancelled meanwhile: nothing is laid
                {
                    static_cast<void>(output.deleteFile());
                    sendChangeMessage();
                    return;
                }
                if (kind != "sing" || !output.existsAsFile())
                {
                    static_cast<void>(output.deleteFile());
                    setFailure(
                        failure.empty()
                            ? tr("Le chant n'a pas abouti : réessaie ; si ça recommence, relance Proof.")
                            : failure);
                    return;
                }
                laySung(startBeats, name, output, count, false);
            });
    };
    if (chant_ == nullptr)
        chant_ = std::make_unique<ChantProcess>();
    chant_->ensure(command, heard);
    singingId_ = generation;
    singStarted_.store(juce::Time::getMillisecondCounterHiRes());
    singingNow_.store(true);
    chant_->send(juce::JSON::toString(asking, true));
    juce::Logger::writeToLog(toJuce("chant: " + std::to_string(phrase.size()) + " notes, brouillon"));
    startPolling();
    sendChangeMessage();
}

void StemSession::singRemotely(domain::ClipId row,
                               double startBeats,
                               juce::String body,
                               juce::File output,
                               std::string name,
                               std::size_t count,
                               bool canDraft)
{
    if (singer_.joinable())
        singer_.join(); // the phrase before: its thread has ended, singingNow_ was false
    stopSinging_ = std::make_shared<std::atomic<bool>>(false);
    singingPhase_.store(1);
    singExpected_.store(100.0); // a sleeping machine: 60 to 90 s, measured
    singStarted_.store(juce::Time::getMillisecondCounterHiRes());
    singingNow_.store(true);
    const auto generation = ++generation_;
    singer_ = std::thread(
        [this,
         alive = alive_,
         stop = stopSinging_,
         key = wiring_.remoteKey(),
         base = juce::String{runpodBase} + pointOf() + "/",
         body = std::move(body),
         output,
         row,
         startBeats,
         name = std::move(name),
         generation,
         count,
         canDraft]
        {
            std::string failure;
            auto sung = false;
            auto draft = false; // the network or the machines failed: a draft here is the way out
            auto alone = false; // no machine at all: the draft starts at once
            const auto sent = call(key, base + "run", body, 15000);
            const auto job = sent.json.getProperty("id", {}).toString();
            if (job.isEmpty())
            {
                draft = sent.status == 0;
                failure = sent.status == 0 ? std::string{tr(noNetwork)}
                          : sent.status == 401 || sent.status == 403
                              ? tr("RunPod refuse la clé : rien n'est chanté.")
                              : tr("Le chant a échoué : le point d'accès a répondu {1}.", sent.status);
            }
            const auto started = juce::Time::getMillisecondCounterHiRes();
            auto silent = 0;     // answers in a row that did not come
            auto looked = false; // the machines counted once, past queueAlone
            while (!job.isEmpty())
            {
                if (stop->load())
                {
                    static_cast<void>(call(key, base + "cancel/" + job, "{}", 5000));
                    break;
                }
                juce::Thread::sleep(500);
                const auto asked = call(key, base + "status/" + job, {});
                if (asked.status == 0)
                {
                    // Six in a row, 3 s when nothing answers at once, 30 s at most when each waits its 5 s:
                    // a blip of the Wi-Fi is not the network gone.
                    if (++silent < 6)
                        continue;
                    static_cast<void>(call(key, base + "cancel/" + job, "{}", 5000));
                    failure = tr(noNetwork);
                    draft = true;
                    break;
                }
                silent = 0;
                const auto state = asked.json.getProperty("status", {}).toString();
                const auto waited = (juce::Time::getMillisecondCounterHiRes() - started) / 1000.0;
                if (state == "IN_QUEUE")
                {
                    const auto lonely = waited > queueAlone && !looked && noMachine(key, base);
                    looked = looked || waited > queueAlone;
                    if (lonely || waited > queueAtMost)
                    {
                        static_cast<void>(call(key, base + "cancel/" + job, "{}", 5000));
                        draft = alone = true;
                        break;
                    }
                }
                else if (state == "IN_PROGRESS")
                {
                    if (singingPhase_.exchange(2) != 2)
                    {
                        singExpected_.store(waited + 8.0); // three takes and their reading, about 7 s
                    }
                }
                else if (state == "COMPLETED")
                {
                    // What the network sent is checked before it is read: an empty answer is not a phrase.
                    const auto* phrases =
                        asked.json.getProperty("output", {}).getProperty("phrases", {}).getArray();
                    const auto first =
                        phrases != nullptr && !phrases->isEmpty() ? phrases->getFirst() : juce::var{};
                    juce::MemoryOutputStream wav;
                    sung = juce::Base64::convertFromBase64(wav, first.getProperty("wav", {}).toString()) &&
                           wav.getDataSize() > 44 && output.replaceWithData(wav.getData(), wav.getDataSize());
                    if (!sung)
                        failure = tr("Le chant a échoué : le son reçu ne s'est pas écrit (le disque est "
                                     "peut-être plein).");
                    else
                        juce::Logger::writeToLog(
                            toJuce("chant: distant, en " + std::to_string(waited) + " s, compris : ") +
                            first.getProperty("entendu", {}).toString());
                    break;
                }
                else
                {
                    failure =
                        tr("Le chant a échoué : {1}",
                           asked.json.getProperty("error", state).toString().substring(0, 200).toStdString());
                    break;
                }
            }
            if (draft && !canDraft)
            {
                draft = alone = false; // no singer here: said, and the next one asks the endpoint again
                failure = failure == tr(noNetwork).view()
                              ? std::string{tr(noNetworkNoDraft)}
                              : tr("RunPod n'a aucune machine libre : rechante plus tard.");
            }
            juce::MessageManager::callAsync(
                [this, alive, output, row, startBeats, name, generation, count, failure, sung, draft, alone]
                {
                    if (!alive->load())
                        return;
                    singingNow_.store(false);
                    if (generation != generation_) // cancelled meanwhile: nothing is laid
                    {
                        static_cast<void>(output.deleteFile());
                        sendChangeMessage();
                        return;
                    }
                    draftNext_ = draft; // one phrase a draft, then the endpoint again (sing() takes it back)
                    if (alone)
                    {
                        // RunPod had no card: the draft here, said by the card, rather than waiting on.
                        juce::Logger::writeToLog(
                            juce::String::fromUTF8("chant: pas de machine distante libre, brouillon ici"));
                        sing(row, startBeats);
                        return;
                    }
                    if (!sung)
                    {
                        static_cast<void>(output.deleteFile());
                        setFailure(failure.empty() ? tr("Le chant n'a pas abouti : réessaie.") : failure);
                        return;
                    }
                    laySung(startBeats, name, output, count, true);
                });
        });
    juce::Logger::writeToLog(toJuce("chant: " + std::to_string(count) + " notes, avec le modèle distant"));
    startPolling();
    sendChangeMessage();
}

void StemSession::laySung(
    double startBeats, const std::string& name, const juce::File& file, std::size_t notes, bool remote)
{
    auto* store = wiring_.store ? wiring_.store() : nullptr;
    if (store == nullptr)
    {
        setFailure(tr("Le projet n'est plus là : le chant n'est pas posé."));
        return;
    }
    // shortcut: a phrase is a few hundred kilobytes, read here on the message thread; off it when a whole
    // song is sung at once.
    auto sample = SampleLibrary::importInto(*store, file);
    static_cast<void>(file.deleteFile());
    if (!sample)
    {
        setFailure(tr("Le chant n'a pas pu entrer dans le projet : {1}", sample.error().message));
        return;
    }
    auto named = sample.value();
    named.name = name;

    const auto track = domain::TrackId::generate();
    std::vector<std::unique_ptr<domain::Command>> commands;
    commands.push_back(std::make_unique<domain::AddTrack>(track, name, 0.0, domain::TrackId::generate()));
    commands.push_back(
        std::make_unique<domain::PlaceAudio>(domain::AudioClipId::generate(), track, named, startBeats));
    domain::GroupOptions group{};
    group.label = tr("Chanter : {1}", name);
    group.origin.actor = domain::Actor::generator;
    auto done = wiring_.bus.executeGroup(std::move(commands), group);
    if (!done)
    {
        setFailure(tr("Le chant n'a pas pu être posé : {1}", done.error().message));
        return;
    }
    // Heard as a song: the singing is an audio clip of the
    // song, PAT plays the pattern alone and one would think it mute. When it lands, not at the press;
    // « Refuser » and Ctrl+Z leave the mode where it is.
    if (wiring_.state.transport().mode != domain::PlayMode::song)
        static_cast<void>(wiring_.bus.execute(
            std::make_unique<domain::TransportSetMode>(domain::PlayMode::song, domain::PatternId{})));
    pending_.reset();
    if (!done.value().empty() && done.value().front().group.has_value())
        pending_ = done.value().front().group->id.toString();
    pendingTracks_ = {track}; // the card waiting now is the song's: a transcription before it counts again
    sung_ = pending_.has_value();
    laidRemote_ = remote;
    laidSaid_ = tr("{1}{1| note chantée| notes chantées}", notes);
    juce::Logger::writeToLog(toJuce("chant: " + name + ", " + laidSaid_));
    sendChangeMessage();
}

} // namespace daw::app
