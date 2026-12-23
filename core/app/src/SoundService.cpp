// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "SoundService.h"

#include "ProcessTree.h"
#include "RunPodCall.h"
#include "daw/domain/Numbers.h"
#include "daw/domain/Tr.h"
#include "daw/domain/serialization/Json.h"
#include "daw/engine/ContentStore.h"
#include "daw/ui/model/SingerLine.h"

#include <juce_audio_formats/juce_audio_formats.h>

#include <algorithm>
#include <array>
#include <cmath>

namespace daw::app
{
namespace
{

using domain::Value;

constexpr int readTimeoutMs = 20; // close() waits for it on the message thread
constexpr int acceptTimeoutMs = 30000;
constexpr int machineMegabytesAtLeast = 7680; // as the light mode counts 8 GB (DisplayMode.cpp)
// The model kept loaded after its card closes: five minutes, or until less than this is free.
constexpr double keptLoadedMs = 5.0 * 60.0 * 1000.0;
constexpr std::uint64_t freeMegabytesAtLeast = 1536;
constexpr int keptLookMs = 10000; // how often the kept model looks at the time and the memory

// The rented GPU: a serverless endpoint of RunPod, asked by /run and followed by /status,
// as the singer is (StemSinging.cpp). Only the phrase, its seconds and the seed leave the machine.
constexpr const char* runpodBase = "https://api.runpod.ai/v2/";
constexpr double queueAloneSeconds = 30.0; // in the queue with no machine starting: no card, the CPU instead
constexpr double jobAtMostSeconds = 120.0; // a wake measured 55 to 76 s, four sounds 2.5 to 4.5 s
constexpr int soundsAJob = 4;              // as measured: 7.5 MB of answer for four 808s
constexpr std::size_t wavBytesAtMost = std::size_t{16} << 20; // ten seconds of stereo float are 3.5 MB
constexpr int callTimeoutMs = 5000; // close() waits for a call in flight at most this long
// A generation is a job of four sounds at most : 200 a month, counted then
// said, so that a rented machine never costs more than expected.
constexpr int remoteJobsAMonth = 200;
constexpr const char* capReached = trKey("200 générations sur l'ordinateur loué ce mois-ci, la limite");

juce::String utf8(const std::string& text)
{
    return juce::String::fromUTF8(text.c_str());
}

void say(const std::string& line)
{
    juce::Logger::writeToLog(utf8("sons: " + line));
}

std::string text(const Value& value, std::string_view key, std::string fallback = {})
{
    const auto read = value.stringAt(key);
    return read ? read.value() : fallback;
}

std::int64_t intOr(const Value& value, std::string_view key, std::int64_t fallback)
{
    const auto read = value.intAt(key);
    return read ? read.value() : fallback;
}

double doubleOr(const Value& value, std::string_view key, double fallback)
{
    const auto read = value.doubleAt(key);
    return read ? read.value() : fallback;
}

std::optional<Value> readJson(const juce::File& file)
{
    if (!file.existsAsFile())
        return std::nullopt;
    auto parsed = domain::json::read(file.loadFileAsString().toStdString());
    return parsed ? std::optional<Value>{std::move(parsed).value()} : std::nullopt;
}

} // namespace

SoundService::SoundService(Wiring wiring)
    : juce::Thread("DAW IA sons")
    , wiring_(std::move(wiring))
    , alive_(std::make_shared<std::atomic<bool>>(true))
{
    disk_.addJob(
        [this]
        {
            const auto suites = readJson(wiring_.cache.getChildFile("suites.json"));
            const std::lock_guard<std::mutex> lock{mutex_};
            if (const auto* members = suites ? suites->asObject() : nullptr; members != nullptr)
                for (const auto& [phrase, seed] : *members)
                    if (const auto read = seed.asInt(); read)
                        suites_.emplace(phrase, static_cast<int>(std::max<std::int64_t>(1, read.value())));
        });
}

SoundService::~SoundService()
{
    alive_->store(false);
    stopTimer();
    closeNow();
}

juce::File SoundService::defaultCache()
{
    const auto local = juce::SystemStats::getEnvironmentVariable("LOCALAPPDATA", {});
    const auto base = local.isNotEmpty()
                          ? juce::File{local}
                          : juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory);
    return base.getChildFile("DAW IA").getChildFile("sons");
}

bool SoundService::enabled() const
{
    const auto* settings = wiring_.settings ? wiring_.settings() : nullptr;
    return (offered_ || remoteOffered()) && settings != nullptr && settings->getBoolValue("sons.on", false);
}

void SoundService::checkUsed(int jobs)
{
    if (auto* settings = wiring_.settings ? wiring_.settings() : nullptr; settings != nullptr)
        settings->setValue("sons.distant.mois",
                           juce::Time::getCurrentTime().formatted("%Y-%m") + " " + juce::String{jobs});
}

int SoundService::remoteUsed() const
{
    // « 2026-12 37 »: the month, then the jobs sent in it; another month counts from 0.
    const auto* settings = wiring_.settings ? wiring_.settings() : nullptr;
    const auto said = settings != nullptr ? settings->getValue("sons.distant.mois") : juce::String{};
    return said.upToFirstOccurrenceOf(" ", false, false) == juce::Time::getCurrentTime().formatted("%Y-%m")
               ? said.fromFirstOccurrenceOf(" ", false, false).getIntValue()
               : 0;
}

void SoundService::setEnabled(bool on)
{
    if (auto* settings = wiring_.settings ? wiring_.settings() : nullptr; settings != nullptr)
    {
        settings->setValue("sons.on", on);
        static_cast<void>(settings->saveIfNeeded());
    }
    if (!on)
        closeNow();
    notify();
}

void SoundService::setFolder(const juce::File& chosen)
{
    if (auto* settings = wiring_.settings ? wiring_.settings() : nullptr; settings != nullptr)
    {
        settings->setValue("sons.dossier", chosen.getFullPathName());
        static_cast<void>(settings->saveIfNeeded());
    }
    notify();
}

juce::File SoundService::folder() const
{
    if (wiring_.folder != juce::File{})
        return wiring_.folder;
    const auto* settings = wiring_.settings ? wiring_.settings() : nullptr;
    const auto named = settings != nullptr ? settings->getValue("sons.dossier") : juce::String{};
    return named.isNotEmpty() ? juce::File{named} : juce::File{};
}

juce::File SoundService::python() const
{
    if (!wiring_.fake.empty())
        return wiring_.services.getChildFile(".venv").getChildFile("Scripts").getChildFile("python.exe");
    const auto described = readJson(folder().getChildFile("sons.json"));
    const auto named = described ? text(*described, "python") : std::string{};
    if (named.empty())
        return {};
    return juce::File::isAbsolutePath(utf8(named)) ? juce::File{utf8(named)}
                                                   : folder().getChildFile(utf8(named));
}

bool SoundService::remoteOffered() const
{
    return remoteKeyOf().isNotEmpty() && pointOf().isNotEmpty();
}

juce::String SoundService::remoteKeyOf() const
{
    if (checkBase_.isNotEmpty())
        return "faux"; // the fake endpoint's own, never a real key
    return wiring_.remoteKey ? wiring_.remoteKey() : juce::String{};
}

juce::String SoundService::pointOf() const
{
    const auto point = checkBase_.isNotEmpty() ? juce::String{"faux"}
                       : wiring_.remotePoint   ? wiring_.remotePoint().trim()
                                               : juce::String{};
    return ui::singerPoint(point.toStdString()) ? point : juce::String{};
}

std::optional<bool> SoundService::remoteChosen() const
{
    const auto* settings = wiring_.settings ? wiring_.settings() : nullptr;
    if (settings == nullptr || !settings->containsKey("sons.distant"))
        return std::nullopt;
    return settings->getBoolValue("sons.distant", false);
}

void SoundService::chooseRemote(bool remote)
{
    if (auto* settings = wiring_.settings ? wiring_.settings() : nullptr; settings != nullptr)
    {
        settings->setValue("sons.distant", remote);
        static_cast<void>(settings->saveIfNeeded());
    }
    // The card open goes the chosen way from its next « Générer »: the model or the wake starts again.
    closeNow();
    notify();
}

bool SoundService::remoteNow() const
{
    const std::lock_guard<std::mutex> lock{mutex_};
    return remoteNow_;
}

std::string SoundService::fellBack() const
{
    const std::lock_guard<std::mutex> lock{mutex_};
    return fellBack_;
}

std::string SoundService::refusal() const
{
    // Nothing runs here on the rented GPU: neither the light mode nor the memory refuses it;
    // a fall back to this machine says its own refusal when it has one (openLocal). Before the first-send
    // box answered, « Générer » opens it.
    if (remoteOffered() && remoteChosen() != false)
        return {};
    if (!offered_)
        return tr("Ici, les sons se font sur un ordinateur loué : Fichier > Génération > Générer sur un "
                  "ordinateur loué.");
    return localRefusal();
}

std::string SoundService::localRefusal() const
{
    if (wiring_.light && wiring_.light())
        return tr("En affichage léger, Proof ne génère pas de sons : le modèle prend 5 Go et quatre fils "
                  "pendant "
                  "15 à 25 s par son.");
    if (const auto megabytes = juce::SystemStats::getMemorySizeInMegabytes();
        megabytes < machineMegabytesAtLeast)
        return tr("Générer un son demande 8 Go de mémoire ; cette machine en a {1}.",
                  static_cast<int>(std::lround(megabytes / 1024.0)));
    if (!wiring_.fake.empty())
        return {};
    if (folder() == juce::File{})
        return tr("Le dossier du modèle n'est pas réglé (sons.dossier, un réglage de la machine).");
    return {}; // the folder's files are looked at by open(), never from a paint
}

void SoundService::setStage(Stage stage, std::string why)
{
    {
        const std::lock_guard<std::mutex> lock{mutex_};
        why_ = std::move(why);
    }
    stage_.store(stage);
    notify();
}

void SoundService::notify()
{
    sendChangeMessage();
}

std::string SoundService::status() const
{
    const auto seconds = [this]
    {
        const std::lock_guard<std::mutex> lock{mutex_};
        return static_cast<int>((juce::Time::getMillisecondCounterHiRes() - openedMs_) / 1000.0);
    };
    const auto [remote, fell] = [this]
    {
        const std::lock_guard<std::mutex> lock{mutex_};
        return std::pair{remoteNow_, fellBack_.empty() ? std::string{} : fellBack_ + domain::colon()};
    }();
    switch (stage_.load())
    {
    case Stage::closed:
        return {};
    case Stage::checking:
        return tr("{1}, la première fois : {2} Mo · le premier son vers une minute",
                  (fell.empty() ? tr("Les poids vérifiés") : tr("{1}les poids vérifiés", fell)),
                  megabytes_.load());
    case Stage::loading:
        return remote ? tr("L'ordinateur loué se réveille · vers une minute")
               : fell.empty()
                   ? tr("Le modèle se charge · le premier son vers une minute")
                   : tr("{1}les sons se font sur ta machine · le premier son vers une minute", fell);
    case Stage::ready:
        return remote ? tr("L'ordinateur loué est prêt.")
                      : (fell.empty() ? tr("Le modèle est prêt.") : tr("{1}le modèle est prêt.", fell));
    case Stage::failed:
        break;
    }
    const std::lock_guard<std::mutex> lock{mutex_};
    return why_;
}

void SoundService::open()
{
    // A card again within the five minutes: the model kept is the one it uses.
    stopTimer();
    keptSinceMs_ = -1.0;
    if (stage_.load() != Stage::closed && stage_.load() != Stage::failed)
        return;
    closeNow();
    {
        const std::lock_guard<std::mutex> lock{mutex_};
        // Each start tries the rented GPU again; a model kept after a fall back serves the next card first.
        fellBack_.clear();
    }
    // No call before the box said yes (remoteChosen), the wake included.
    if (remoteChosen() == true && remoteOffered())
    {
        if (remoteUsed() >= remoteJobsAMonth)
            localAfter(tr(capReached));
        else
            openRemote();
        return;
    }
    // Without a model here, nothing to start before the box answers: « Générer » opens it.
    if (!offered_ && remoteOffered() && !remoteChosen().has_value())
        return;
    openLocal();
}

void SoundService::localAfter(std::string why)
{
    {
        const std::lock_guard<std::mutex> lock{mutex_};
        fellBack_ = why;
    }
    openLocal();
    if (stage_.load() != Stage::failed)
        return;
    // Nothing here either: each sound asked is answered by why.
    std::vector<std::uint64_t> waiting;
    std::string said;
    {
        const std::lock_guard<std::mutex> lock{mutex_};
        for (const auto& [id, request] : requests_)
            waiting.push_back(id);
        said = why + domain::colon() + why_;
        why_ = said;
    }
    notify();
    for (const auto id : waiting)
        arrive(id, domain::fail(domain::ErrorCode::conflict, said));
}

void SoundService::openLocal()
{
    // The installed application has no model: only the rented GPU renders there.
    if (!offered_)
    {
        setStage(Stage::failed, tr("réessaie plus tard."));
        return;
    }
    if (const auto refused = localRefusal(); !refused.empty())
    {
        setStage(Stage::failed, refused);
        return;
    }
    if (wiring_.fake.empty() && !folder().getChildFile("sons.json").existsAsFile())
    {
        setStage(
            Stage::failed,
            tr("Le dossier du modèle n'a pas de sons.json : {1}.", folder().getFullPathName().toStdString()));
        return;
    }
    if (!python().existsAsFile())
    {
        setStage(Stage::failed,
                 tr("Le Python du modèle n'est pas là : {1}.", python().getFullPathName().toStdString()));
        return;
    }
    if (!wiring_.cache.createDirectory())
    {
        setStage(Stage::failed,
                 tr("Le cache des sons n'a pas pu être créé : {1}.",
                    wiring_.cache.getFullPathName().toStdString()));
        return;
    }

    auto listener = std::make_unique<juce::StreamingSocket>();
    if (!listener->createListener(0, "127.0.0.1"))
    {
        setStage(Stage::failed, tr("Aucun port local libre pour le modèle des sons."));
        return;
    }
    // The package from this copy of the services, whatever Python runs it: the model's own environment does
    // not install it (SoundService.h).
    const auto source = wiring_.services.getChildFile("src").getFullPathName().replace("\\", "/");
    juce::StringArray command{python().getFullPathName(),
                              "-c",
                              "import sys; sys.path.insert(0, r'" + source +
                                  "'); from daw_services.sons.__main__ import main; raise SystemExit(main())",
                              "--modele",
                              wiring_.fake.empty() ? "sa3" : utf8(wiring_.fake),
                              "--cache",
                              wiring_.cache.getFullPathName(),
                              "--port",
                              juce::String{listener->getBoundPort()}};
    if (wiring_.fake.empty())
        command.addArray(juce::StringArray{"--dossier", folder().getFullPathName()});
    else
        command.addArray(juce::StringArray{"--delai", juce::String{wiring_.fakeDelaySeconds}});

    auto process = std::make_unique<juce::ChildProcess>();
    const auto before = processes::children();
    if (!process->start(command, juce::ChildProcess::wantStdOut | juce::ChildProcess::wantStdErr))
    {
        setStage(Stage::failed, tr("Le modèle des sons n'a pas démarré."));
        return;
    }
    {
        const std::lock_guard<std::mutex> lock{mutex_};
        listener_ = std::move(listener);
        process_ = std::move(process);
        output_ = std::make_unique<ProcessOutput>(
            *process_, [](const juce::String& said) { say("dit : " + said.toStdString()); });
        processId_ = processes::startedBetween(before, processes::children());
        openedMs_ = juce::Time::getMillisecondCounterHiRes();
        signature_.clear();
        unsent_.clear();
    }
    say("lancement, " + std::string{wiring_.fake.empty() ? "le vrai modèle" : "le faux modèle"});
    setStage(Stage::loading, {});
    startThread();
    send(R"({"id": 0, "method": "load"})");
}

void SoundService::close()
{
    const auto stage = stage_.load();
    // The rented GPU keeps nothing here: its worker stays awake a few minutes there, on RunPod's clock.
    if (!remoteNow() && (stage == Stage::checking || stage == Stage::loading || stage == Stage::ready))
    {
        keptSinceMs_ = juce::Time::getMillisecondCounterHiRes();
        startTimer(keptLookMs);
        say("la carte fermée : le modèle reste chargé 5 min");
        return;
    }
    closeNow();
}

void SoundService::timerCallback()
{
    const auto free = processes::freeMegabytes();
    const auto shortOfMemory = free > 0 && free < freeMegabytesAtLeast;
    if (juce::Time::getMillisecondCounterHiRes() - keptSinceMs_ < keptLoadedMs && !shortOfMemory)
        return;
    stopTimer();
    say(shortOfMemory ? "la mémoire manque (" + std::to_string(free) + " Mo libres) : le modèle est rendu"
                      : "5 min sans carte : le modèle est rendu");
    keptSinceMs_ = -1.0;
    closeNow();
}

void SoundService::closeNow()
{
    {
        const std::lock_guard<std::mutex> lock{mutex_};
        remoteStop_ = true;
        remoteNow_ = false;
        remoteQueue_.clear();
    }
    remoteWake_.notify_all();
    // shortcut: a call in flight holds this up to callTimeoutMs; a thread of its own if a card closing lags.
    if (remote_.joinable() && remote_.get_id() != std::this_thread::get_id())
        remote_.join();
    signalThreadShouldExit();
    {
        const std::lock_guard<std::mutex> lock{mutex_};
        if (connection_ != nullptr)
            connection_->close();
        if (listener_ != nullptr)
            listener_->close();
    }
    stopThread(3000);
    {
        const std::lock_guard<std::mutex> lock{mutex_};
        // The launcher and the Python under it (ProcessTree.h): the model's memory goes with them.
        processes::killTree(processId_);
        processId_ = 0;
        if (process_ != nullptr)
            static_cast<void>(process_->kill());
        output_.reset();
        process_.reset();
        connection_.reset();
        listener_.reset();
        requests_.clear();
        unsent_.clear();
        signature_.clear();
    }
    if (stage_.exchange(Stage::closed) != Stage::closed)
        notify();
}

void SoundService::openRemote()
{
    if (!wiring_.cache.createDirectory())
    {
        setStage(Stage::failed,
                 tr("Le cache des sons n'a pas pu être créé : {1}.",
                    wiring_.cache.getFullPathName().toStdString()));
        return;
    }
    {
        const std::lock_guard<std::mutex> lock{mutex_};
        remoteNow_ = true;
        remoteStop_ = false;
        remoteQueue_.clear();
        signature_.clear();
        openedMs_ = juce::Time::getMillisecondCounterHiRes();
        used_ = remoteUsed();
    }
    say("l'ordinateur loué réveillé");
    setStage(Stage::loading, {});
    // The key and the address read here, on the message thread that stores and removes the key.
    remote_ = std::thread([this,
                           key = remoteKeyOf(),
                           base = (checkBase_.isNotEmpty() ? checkBase_ : juce::String{runpodBase}) +
                                  pointOf() + "/"] { remoteLoop(key, base); });
}

namespace
{

struct Job
{
    juce::var output; // RunPod's « output » once COMPLETED
    std::string why;  // why not, in French; empty with an output, or when stopped
    bool stopped{false};
};

// One job by /run then /status, bounded: no network, a key refused, no card, too long, each said in words.
Job runJob(const juce::String& key,
           const juce::String& base,
           const juce::var& sounds,
           const std::function<bool()>& stop)
{
    auto* input = new juce::DynamicObject();
    input->setProperty("sons", sounds);
    auto* body = new juce::DynamicObject();
    body->setProperty("input", juce::var{input});
    const auto sent =
        runpod::call(key, base + "run", juce::JSON::toString(juce::var{body}, true), callTimeoutMs);
    const auto job = sent.json.getProperty("id", {}).toString();
    if (job.isEmpty())
        return {{},
                sent.status == 0 ? tr("Pas de réseau")
                : sent.status == 401 || sent.status == 403
                    ? tr("RunPod refuse la clé")
                    : tr("L'ordinateur loué a répondu {1}", sent.status)};
    const auto cancel = [&]
    { static_cast<void>(runpod::call(key, base + "cancel/" + job, "{}", callTimeoutMs)); };
    const auto started = juce::Time::getMillisecondCounterHiRes();
    auto silent = 0;
    auto looked = false;
    for (;;)
    {
        if (stop())
        {
            cancel();
            return {{}, {}, true};
        }
        juce::Thread::sleep(500);
        const auto asked = runpod::call(key, base + "status/" + job, {}, callTimeoutMs);
        const auto waited = (juce::Time::getMillisecondCounterHiRes() - started) / 1000.0;
        if (asked.status == 0)
        {
            // A blip of the Wi-Fi is not the network gone: six answers missed in a row.
            if (++silent < 6)
                continue;
            cancel();
            return {{}, tr("Pas de réseau")};
        }
        silent = 0;
        const auto state = asked.json.getProperty("status", {}).toString();
        if (state == "COMPLETED")
        {
            const auto output = asked.json.getProperty("output", {});
            if (const auto error = output.getProperty("error", {}).toString(); error.isNotEmpty())
                return {{}, tr("L'ordinateur loué a refusé : {1}", error.substring(0, 200).toStdString())};
            return {output, {}};
        }
        if (state != "IN_QUEUE" && state != "IN_PROGRESS")
            return {{}, tr("L'ordinateur loué a échoué ({1})", state.substring(0, 40).toStdString())};
        if (state == "IN_QUEUE" && waited > queueAloneSeconds && !looked)
        {
            looked = true;
            if (runpod::noMachine(key, base))
            {
                cancel();
                return {{}, tr("Aucune carte libre chez RunPod")};
            }
        }
        if (waited > jobAtMostSeconds)
        {
            cancel();
            return {{}, tr("L'ordinateur loué n'a pas répondu en deux minutes")};
        }
    }
}

// What the network sent, checked before it is kept: a WAV of IEEE floats, not empty, not huge.
bool wavOf(const juce::var& sound, juce::MemoryOutputStream& wav)
{
    if (!juce::Base64::convertFromBase64(wav, sound.getProperty("wav", {}).toString()))
        return false;
    const auto* bytes = static_cast<const char*>(wav.getData());
    return wav.getDataSize() > 44 && wav.getDataSize() <= wavBytesAtMost &&
           std::string_view{bytes, 4} == "RIFF" && std::string_view{bytes + 8, 4} == "WAVE";
}

} // namespace

void SoundService::remoteLoop(const juce::String& key, const juce::String& base)
{
    const auto stop = [this]
    {
        const std::lock_guard<std::mutex> lock{mutex_};
        return remoteStop_;
    };

    // The wake: an empty job, the worker loads the model at its start; its answer names the recipe, which
    // keys the cache (a seed does not give the GPU's sound on the CPU).
    const auto woke = runJob(key, base, juce::Array<juce::var>{}, stop);
    if (woke.stopped)
        return;
    if (!woke.why.empty())
    {
        fallBack(woke.why);
        return;
    }
    const auto recipe = juce::JSON::toString(woke.output.getProperty("recette", {}), true).toStdString();
    {
        const std::lock_guard<std::mutex> lock{mutex_};
        signature_ = "distant-" + engine::ContentStore::digestOf(recipe.data(), recipe.size()).substr(0, 16);
        if (auto read = domain::json::read(recipe); read)
            recipe_ = std::move(read).value();
        gpu_ = woke.output.getProperty("gpu", {}).toString().toStdString();
        for (const auto& [asked, request] : requests_)
            if (!request.sent)
                disk_.addJob([this, asked] { dispatch(asked); });
    }
    say("l'ordinateur loué est prêt (" + gpu_ + ")");
    setStage(Stage::ready, {});

    for (;;)
    {
        std::uint64_t id = 0;
        Request request;
        {
            std::unique_lock<std::mutex> lock{mutex_};
            remoteWake_.wait(lock, [this] { return remoteStop_ || !remoteQueue_.empty(); });
            if (remoteStop_)
                return;
            id = remoteQueue_.front();
            remoteQueue_.pop_front();
            const auto found = requests_.find(id);
            if (found == requests_.end())
                continue; // cancelled meanwhile
            request.phrase = found->second.phrase;
            request.seconds = found->second.seconds;
            request.seed = found->second.seed;
        }
        // This seed and the next ones of its phrase, four a job: « Générer » asks them one after the other.
        juce::Array<juce::var> sounds;
        std::vector<int> seeds;
        for (auto seed = request.seed; seed < request.seed + soundsAJob; ++seed)
        {
            std::string cacheKey;
            {
                const std::lock_guard<std::mutex> lock{mutex_};
                cacheKey = keyOf(request.phrase, request.seconds, seed);
            }
            if (seed != request.seed && wiring_.cache.getChildFile(utf8(cacheKey + ".wav")).existsAsFile())
                continue;
            auto* sound = new juce::DynamicObject();
            sound->setProperty("phrase", utf8(request.phrase));
            sound->setProperty("secondes", request.seconds);
            sound->setProperty("graine", seed);
            sounds.add(juce::var{sound});
            seeds.push_back(seed);
        }
        const auto used = [this]
        {
            const std::lock_guard<std::mutex> lock{mutex_};
            return used_;
        }();
        if (used >= remoteJobsAMonth)
        {
            fallBack(tr(capReached));
            return;
        }
        const auto started = juce::Time::getMillisecondCounterHiRes();
        const auto done = runJob(key, base, sounds, stop);
        if (done.stopped)
            return;
        const auto* made = done.output.getProperty("sons", {}).getArray();
        if (done.why.empty() && (made == nullptr || made->size() != static_cast<int>(seeds.size())))
        {
            fallBack(tr("L'ordinateur loué a rendu autre chose que les sons demandés"));
            return;
        }
        if (!done.why.empty())
        {
            fallBack(done.why);
            return;
        }
        const auto seconds = (juce::Time::getMillisecondCounterHiRes() - started) / 1000.0;
        const auto counted = [this]
        {
            const std::lock_guard<std::mutex> lock{mutex_};
            return ++used_;
        }();
        // Kept on the machine, written on the message thread as every setting.
        juce::MessageManager::callAsync(
            [this, alive = alive_, counted]
            {
                auto* settings = alive->load() && wiring_.settings ? wiring_.settings() : nullptr;
                if (settings == nullptr || counted <= remoteUsed())
                    return;
                settings->setValue("sons.distant.mois",
                                   juce::Time::getCurrentTime().formatted("%Y-%m") + " " +
                                       juce::String{counted});
                static_cast<void>(settings->saveIfNeeded());
            });
        say("« " + request.phrase + " », graines " + std::to_string(seeds.front()) + " à " +
            std::to_string(seeds.back()) +
            " sur l'ordinateur loué : " + juce::String{seconds, 1}.toStdString() + " s ; " +
            std::to_string(counted) + " sur " + std::to_string(remoteJobsAMonth) + " ce mois-ci");
        std::optional<domain::Result<Sound>> head;
        for (std::size_t index = 0; index < seeds.size(); ++index)
        {
            juce::MemoryOutputStream wav;
            std::string cacheKey;
            {
                const std::lock_guard<std::mutex> lock{mutex_};
                cacheKey = keyOf(request.phrase, request.seconds, seeds[index]);
            }
            const auto file = wiring_.cache.getChildFile(utf8(cacheKey + ".wav"));
            auto one = request;
            one.seed = seeds[index];
            const auto kept = wavOf((*made)[static_cast<int>(index)], wav) &&
                              file.replaceWithData(wav.getData(), wav.getDataSize());
            renderedRemotely_.fetch_add(kept ? 1 : 0);
            auto result = kept ? measured(cacheKey, one, seconds)
                               : domain::Result<Sound>{
                                     domain::fail(domain::ErrorCode::storageError,
                                                  tr("Le son reçu de l'ordinateur loué n'est pas un son."))};
            if (seeds[index] == request.seed)
                head.emplace(std::move(result));
        }
        // Once all four are kept and measured: the next seed asked on its arrival finds its sound in the
        // cache, never a second job.
        if (head)
            arrive(id, std::move(*head));
    }
}

void SoundService::fallBack(std::string why)
{
    say("ordinateur loué : " + why + " ; les sons se font sur cette machine");
    {
        const std::lock_guard<std::mutex> lock{mutex_};
        fellBack_ = why;
        remoteNow_ = false;
        remoteQueue_.clear();
        signature_.clear();
        for (auto& [id, request] : requests_)
            request.sent = false; // asked again of the process here, once its weights are checked
    }
    juce::MessageManager::callAsync(
        [this, alive = alive_, why, ending = std::this_thread::get_id()]
        {
            // A card closed and opened again meanwhile runs a remote thread of its own: never join that one.
            if (!alive->load() || stage_.load() == Stage::closed || remoteNow() ||
                (remote_.joinable() && remote_.get_id() != ending))
                return;
            if (remote_.joinable())
                remote_.join(); // it ended with this call
            localAfter(why);
        });
}

bool SoundService::processRunning() const
{
    const std::lock_guard<std::mutex> lock{mutex_};
    return process_ != nullptr && process_->isRunning();
}

void SoundService::send(const std::string& line)
{
    const std::lock_guard<std::mutex> lock{mutex_};
    if (connection_ == nullptr || !connection_->isConnected())
    {
        unsent_.push_back(line);
        return;
    }
    const auto framed = line + "\n";
    connection_->write(framed.data(), static_cast<int>(framed.size()));
}

std::string SoundService::keyOf(const std::string& phrase, int seconds, int seed) const
{
    // What 3.5 lists: the signature holds the weights, the LoRA, its strength, the steps, the guidance, the
    // margin, the threads and the code; then what changes from one sound to the next.
    const auto key =
        domain::json::write(Value::object({{"signature", Value{signature_}},
                                           {"phrase", Value{phrase}},
                                           {"seed", Value{static_cast<std::int64_t>(seed)}},
                                           {"seconds", Value{static_cast<std::int64_t>(seconds)}}}));
    return engine::ContentStore::digestOf(key.data(), key.size());
}

std::optional<SoundService::Sound> SoundService::cached(const std::string& key) const
{
    const auto wav = wiring_.cache.getChildFile(utf8(key + ".wav"));
    const auto described = readJson(wiring_.cache.getChildFile(utf8(key + ".json")));
    if (!wav.existsAsFile() || !described)
        return std::nullopt;
    const auto* features = described->find("features");
    auto read = features != nullptr
                    ? domain::kit::Features::fromValue(*features)
                    : domain::Result<domain::kit::Features>{domain::ErrorCode::invalidPayload, ""};
    if (!read)
        return std::nullopt;
    // Heard again: the last to go (« le plus ancien part d'abord »).
    static_cast<void>(wav.setLastModificationTime(juce::Time::getCurrentTime()));
    Sound sound;
    sound.file = wav.getFullPathName().toStdString();
    sound.features = read.value();
    sound.phrase = text(*described, "phrase");
    sound.seed = static_cast<int>(intOr(*described, "seed", 0));
    sound.seconds = static_cast<int>(intOr(*described, "seconds", 0));
    sound.fromCache = true;
    return sound;
}

std::uint64_t SoundService::ask(const std::string& phrase, int seconds, int seed, Arrived arrived)
{
    const std::lock_guard<std::mutex> lock{mutex_};
    const auto id = nextId_++;
    auto& request = requests_[id];
    request = Request{phrase, seconds, seed, std::move(arrived), false};
    // The cache looked into off the message thread; a request cancelled or closed before is not there any
    // more.
    if (!signature_.empty())
        disk_.addJob([this, id] { dispatch(id); });
    return id;
}

void SoundService::dispatch(std::uint64_t id)
{
    std::string key;
    {
        const std::lock_guard<std::mutex> lock{mutex_};
        const auto found = requests_.find(id);
        if (found == requests_.end() || found->second.sent)
            return;
        key = keyOf(found->second.phrase, found->second.seconds, found->second.seed);
    }
    // The files without the lock: the message thread's status() and ask() wait on it.
    auto sound = cached(key);
    const std::lock_guard<std::mutex> lock{mutex_};
    const auto found = requests_.find(id);
    if (found == requests_.end())
        return; // cancelled meanwhile
    auto& request = found->second;
    if (sound.has_value())
    {
        auto arrived = std::move(request.arrived);
        requests_.erase(found);
        juce::MessageManager::callAsync(
            [alive = alive_, arrived = std::move(arrived), sound = std::move(*sound)]() mutable
            {
                if (alive->load() && arrived)
                    arrived(std::move(sound));
            });
        return;
    }
    request.sent = true;
    if (remoteNow_)
    {
        remoteQueue_.push_back(id);
        remoteWake_.notify_all();
        return;
    }
    const auto line = domain::json::write(Value::object(
        {{"id", Value{static_cast<std::int64_t>(id)}},
         {"method", Value{std::string{"sound"}}},
         {"prompt", Value{request.phrase}},
         {"seconds", Value{static_cast<std::int64_t>(request.seconds)}},
         {"seed", Value{static_cast<std::int64_t>(request.seed)}},
         {"output", Value{wiring_.cache.getChildFile(utf8(key + ".wav")).getFullPathName().toStdString()}}}));
    const auto framed = line + "\n";
    if (connection_ != nullptr && connection_->isConnected())
        connection_->write(framed.data(), static_cast<int>(framed.size()));
    else
        unsent_.push_back(line);
}

std::optional<double> SoundService::doneOf(std::uint64_t asked) const
{
    const std::lock_guard<std::mutex> lock{mutex_};
    const auto found = requests_.find(asked);
    if (found == requests_.end() || found->second.done < 0.0)
        return std::nullopt;
    return found->second.done;
}

void SoundService::cancel(std::uint64_t asked)
{
    bool sent = false;
    {
        const std::lock_guard<std::mutex> lock{mutex_};
        if (const auto found = requests_.find(asked); found != requests_.end())
        {
            // On the rented GPU a job in flight goes on (two seconds): its sounds land in the cache.
            sent = found->second.sent && !remoteNow_;
            requests_.erase(found);
        }
    }
    if (sent)
        send(domain::json::write(Value::object(
            {{"id", Value{static_cast<std::int64_t>(asked)}}, {"method", Value{std::string{"cancel"}}}})));
}

void SoundService::arrive(std::uint64_t id, domain::Result<Sound> result)
{
    Arrived arrived;
    {
        const std::lock_guard<std::mutex> lock{mutex_};
        const auto found = requests_.find(id);
        if (found == requests_.end())
            return; // cancelled, or the card closed
        arrived = std::move(found->second.arrived);
        requests_.erase(found);
    }
    // Handed over: a cancel() after this point does not reach it, the caller checks what it asked.
    juce::MessageManager::callAsync(
        [alive = alive_, arrived = std::move(arrived), result = std::move(result)]() mutable
        {
            if (alive->load() && arrived)
                arrived(std::move(result));
        });
}

domain::Result<SoundService::Sound>
SoundService::measured(const std::string& key, const Request& request, double seconds)
{
    const auto wav = wiring_.cache.getChildFile(utf8(key + ".wav"));
    juce::WavAudioFormat format;
    std::unique_ptr<juce::AudioFormatReader> reader{
        format.createReaderFor(new juce::FileInputStream(wav), true)};
    if (reader == nullptr || reader->lengthInSamples <= 0)
        return domain::fail(domain::ErrorCode::storageError, tr("Le son rendu n'a pas pu être lu."));
    const auto frames = static_cast<int>(reader->lengthInSamples);
    juce::AudioBuffer<float> buffer{static_cast<int>(std::max(1U, reader->numChannels)), frames};
    reader->read(&buffer, 0, frames, 0, true, true);
    Sound sound;
    sound.features = domain::kit::measure(buffer.getReadPointer(0),
                                          buffer.getReadPointer(buffer.getNumChannels() > 1 ? 1 : 0),
                                          static_cast<std::size_t>(frames),
                                          reader->sampleRate);
    reader.reset();
    sound.file = wav.getFullPathName().toStdString();
    sound.phrase = request.phrase;
    sound.seed = request.seed;
    sound.seconds = request.seconds;
    sound.renderSeconds = seconds;
    std::string signature;
    {
        const std::lock_guard<std::mutex> lock{mutex_};
        signature = signature_;
    }
    const auto described =
        domain::json::write(Value::object({{"features", sound.features.toValue()},
                                           {"phrase", Value{sound.phrase}},
                                           {"seed", Value{static_cast<std::int64_t>(sound.seed)}},
                                           {"seconds", Value{static_cast<std::int64_t>(sound.seconds)}},
                                           {"signature", Value{signature}},
                                           {"render", Value{seconds}}}));
    if (!wiring_.cache.getChildFile(utf8(key + ".json")).replaceWithText(utf8(described)))
        return domain::fail(domain::ErrorCode::storageError, tr("La mesure du son n'a pas pu être gardée."));
    prune();
    return sound;
}

void SoundService::prune() const
{
    // 1 GB at most, the least lately heard first (a sound heard from the cache is touched, cached()).
    auto files = wiring_.cache.findChildFiles(juce::File::findFiles, false, "*.wav");
    std::int64_t total = 0;
    for (const auto& file : files)
        total += file.getSize();
    if (total <= cacheBytes)
        return;
    std::sort(files.begin(),
              files.end(),
              [](const juce::File& a, const juce::File& b)
              { return a.getLastModificationTime() < b.getLastModificationTime(); });
    for (const auto& file : files)
    {
        if (total <= cacheBytes)
            break;
        total -= file.getSize();
        static_cast<void>(file.deleteFile());
        static_cast<void>(file.withFileExtension("json").deleteFile());
    }
}

void SoundService::run()
{
    juce::StreamingSocket* listener = nullptr;
    juce::ChildProcess* process = nullptr;
    ProcessOutput* output = nullptr;
    {
        const std::lock_guard<std::mutex> lock{mutex_};
        listener = listener_.get();
        process = process_.get();
        output = output_.get();
    }
    if (listener == nullptr || process == nullptr || output == nullptr)
        return;
    if (!ProcessOutput::waitForCall(
            *listener, *process, acceptTimeoutMs, [this] { return threadShouldExit(); }))
    {
        if (threadShouldExit())
            return;
        // Dead before it called (note 13: its environment's Python gone): its last words, not a 30 s wait.
        const auto why = process->isRunning()
                             ? tr("Le modèle des sons ne s'est pas connecté.")
                             : output->endedBeforeCall(tr("Le modèle des sons")).toStdString();
        say(why);
        setStage(Stage::failed, why);
        return;
    }
    auto* accepted = listener->waitForNextConnection();
    if (accepted == nullptr)
        return;
    juce::StreamingSocket* connection = nullptr;
    {
        const std::lock_guard<std::mutex> lock{mutex_};
        connection_.reset(accepted);
        connection = accepted;
        for (const auto& line : unsent_)
        {
            const auto framed = line + "\n";
            connection_->write(framed.data(), static_cast<int>(framed.size()));
        }
        unsent_.clear();
    }

    std::array<char, 8192> buffer{};
    juce::String incoming;
    while (!threadShouldExit() && connection->isConnected())
    {
        const auto ready = connection->waitUntilReady(true, readTimeoutMs);
        if (ready < 0)
            break;
        if (ready == 0)
            continue;
        const auto read = connection->read(buffer.data(), static_cast<int>(buffer.size()), false);
        if (read <= 0)
            break;
        incoming += juce::String::fromUTF8(buffer.data(), read);
        for (auto newline = incoming.indexOfChar('\n'); newline >= 0; newline = incoming.indexOfChar('\n'))
        {
            const auto line = incoming.substring(0, newline).trim();
            incoming = incoming.substring(newline + 1);
            if (line.isNotEmpty())
                handleLine(line);
        }
    }
    if (threadShouldExit())
        return;
    // Gone while the card is open (killed, crashed): said, the sounds asked answered by the failure.
    std::vector<std::uint64_t> waiting;
    {
        const std::lock_guard<std::mutex> lock{mutex_};
        for (const auto& [id, request] : requests_)
            waiting.push_back(id);
    }
    if (stage_.load() != Stage::failed)
        setStage(Stage::failed, tr("Le modèle des sons s'est arrêté."));
    for (const auto id : waiting)
        arrive(id, domain::fail(domain::ErrorCode::conflict, tr("Le modèle des sons s'est arrêté.")));
}

void SoundService::handleLine(const juce::String& line)
{
    auto parsed = domain::json::read(line.toStdString());
    if (!parsed)
    {
        say(line.toStdString()); // stderr's words, a trace
        return;
    }
    const auto& message = parsed.value();
    const auto event = text(message, "event");
    const auto id = static_cast<std::uint64_t>(std::max<std::int64_t>(0, intOr(message, "id", 0)));

    if (event == "checking")
    {
        megabytes_.store(static_cast<int>(intOr(message, "megabytes", 0)));
        setStage(Stage::checking, {});
        return;
    }
    if (event == "checked")
    {
        {
            const std::lock_guard<std::mutex> lock{mutex_};
            signature_ = text(message, "signature");
            if (const auto* recipe = message.find("recipe"); recipe != nullptr)
                recipe_ = *recipe;
            for (const auto& [asked, request] : requests_)
                if (!request.sent)
                    disk_.addJob([this, asked] { dispatch(asked); });
        }
        say("poids vérifiés, " + text(message, "signature"));
        setStage(Stage::loading, {});
        return;
    }
    if (event == "loaded")
    {
        say("chargé en " + juce::String{doubleOr(message, "seconds", 0.0), 1}.toStdString() + " s, " +
            juce::String{doubleOr(message, "memory_gb", 0.0), 2}.toStdString() + " Go au plus");
        setStage(Stage::ready, {});
        return;
    }
    if (event == "error" && id == 0)
    {
        const auto why = text(message, "message", tr("Le modèle des sons ne s'est pas chargé."));
        say(why);
        std::vector<std::uint64_t> waiting;
        {
            const std::lock_guard<std::mutex> lock{mutex_};
            for (const auto& [asked, request] : requests_)
                waiting.push_back(asked);
        }
        setStage(Stage::failed, why);
        for (const auto asked : waiting)
            arrive(asked, domain::fail(domain::ErrorCode::conflict, why));
        return;
    }
    if (event == "step")
    {
        {
            const std::lock_guard<std::mutex> lock{mutex_};
            if (const auto found = requests_.find(id); found != requests_.end())
                found->second.done =
                    doubleOr(message, "done", 0.0) / std::max(1.0, doubleOr(message, "of", 1.0));
        }
        notify();
        return;
    }
    if (event == "cancelled")
        return;

    Request request;
    {
        const std::lock_guard<std::mutex> lock{mutex_};
        const auto found = requests_.find(id);
        if (found == requests_.end())
            return;
        request.phrase = found->second.phrase;
        request.seconds = found->second.seconds;
        request.seed = found->second.seed;
    }
    if (event == "sound")
    {
        rendered_.fetch_add(1);
        const auto seconds = doubleOr(message, "seconds", 0.0);
        say("« " + request.phrase + " », graine " + std::to_string(request.seed) + " : " +
            juce::String{seconds, 1}.toStdString() + " s, " +
            juce::String{doubleOr(message, "memory_gb", 0.0), 2}.toStdString() + " Go au plus");
        std::string key;
        {
            const std::lock_guard<std::mutex> lock{mutex_};
            key = keyOf(request.phrase, request.seconds, request.seed);
        }
        arrive(id, measured(key, request, seconds));
        return;
    }
    arrive(id, domain::fail(domain::ErrorCode::conflict, text(message, "message", tr("Le son a échoué."))));
}

int SoundService::firstSeed(const std::string& phrase) const
{
    const std::lock_guard<std::mutex> lock{mutex_};
    const auto found = suites_.find(phrase);
    return found != suites_.end() ? found->second : 1;
}

void SoundService::setFirstSeed(const std::string& phrase, int seed)
{
    Value::Object members;
    {
        const std::lock_guard<std::mutex> lock{mutex_};
        suites_[phrase] = seed;
        for (const auto& [one, first] : suites_)
            members.emplace_back(one, Value{static_cast<std::int64_t>(first)});
    }
    disk_.addJob(
        [cache = wiring_.cache, text = domain::json::write(Value::object(std::move(members)))]
        {
            static_cast<void>(cache.createDirectory());
            static_cast<void>(cache.getChildFile("suites.json").replaceWithText(utf8(text)));
        });
}

std::optional<domain::BlobRef> SoundService::provenance(const Sound& sound)
{
    auto* store = wiring_.store ? wiring_.store() : nullptr;
    if (store == nullptr)
        return std::nullopt;
    Value recipe;
    std::string signature;
    std::string gpu;
    {
        const std::lock_guard<std::mutex> lock{mutex_};
        recipe = recipe_;
        signature = signature_;
        gpu = gpu_;
    }
    // The machine by what changes the sound (a seed does not give it back elsewhere), not by its
    // name; the rented GPU by its card.
    const auto machine = signature.rfind("distant-", 0) == 0
                             ? tr("ordinateur loué, {1}", gpu)
                             : juce::SystemStats::getCpuModel().toStdString() + ", " +
                                   std::to_string(juce::SystemStats::getNumCpus()) + " fils, " +
                                   std::to_string(juce::SystemStats::getMemorySizeInMegabytes() / 1024) +
                                   " Go";
    const auto said =
        domain::json::write(Value::object({{"generator", Value{std::string{"sons"}}},
                                           {"recipe", recipe},
                                           {"signature", Value{signature}},
                                           {"phrase", Value{sound.phrase}},
                                           {"seed", Value{static_cast<std::int64_t>(sound.seed)}},
                                           {"seconds", Value{static_cast<std::int64_t>(sound.seconds)}},
                                           {"machine", Value{machine}},
                                           {"features", sound.features.toValue()}}));
    auto blob = store->put(said.data(), said.size());
    if (!blob)
        return std::nullopt;
    return std::optional<domain::BlobRef>{blob.value()};
}

} // namespace daw::app
