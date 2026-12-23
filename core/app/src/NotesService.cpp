// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "NotesService.h"

#include "ProcessTree.h"
#include "daw/domain/Tr.h"
#include "daw/domain/serialization/Json.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace daw::app
{
namespace
{

using domain::Value;
using Ghosts = std::vector<domain::generation::GhostNote>;

constexpr int readTimeoutMs = 200;
constexpr int acceptTimeoutMs = 30000;

void say(const std::string& line)
{
    juce::Logger::writeToLog(juce::String::fromUTF8(("notes: " + line).c_str()));
}

std::string text(const Value& value, std::string_view key, std::string fallback = {})
{
    const auto read = value.stringAt(key);
    return read ? read.value() : fallback;
}

// JUCE's timer thread counts from its last wake: a callAfterDelay can fire up to 80 ms early, as the pause
// of the suite did (CanvasPanel::suiteDue); what is left is waited on the same request.
template <typename Pending, typename Fallback>
void atDeadline(std::shared_ptr<Pending> pending, Fallback fromMarkov, double dueMs)
{
    const auto left = dueMs - juce::Time::getMillisecondCounterHiRes();
    juce::Timer::callAfterDelay(std::max(1, static_cast<int>(std::ceil(left))),
                                [pending, fromMarkov, dueMs]() mutable
                                {
                                    if (pending->settled)
                                        return;
                                    if (juce::Time::getMillisecondCounterHiRes() < dueMs)
                                    {
                                        atDeadline(pending, fromMarkov, dueMs);
                                        return;
                                    }
                                    pending->settled = true;
                                    fromMarkov(*pending, tr("le service a dépassé 4 s"));
                                });
}

} // namespace

NotesService::NotesService(juce::File services, std::string model, double delaySeconds)
    : juce::Thread("DAW IA notes")
    , services_(std::move(services))
    , model_(std::move(model))
    , delaySeconds_(delaySeconds)
    , alive_(std::make_shared<std::atomic<bool>>(true))
{
    why_ = tr("le service des notes n'est pas lancé");
}

NotesService::~NotesService()
{
    alive_->store(false);
    stop();
}

std::string NotesService::why() const
{
    const std::lock_guard<std::mutex> lock{mutex_};
    return why_;
}

std::size_t NotesService::waiting() const
{
    const std::lock_guard<std::mutex> lock{mutex_};
    return waiting_.size();
}

double NotesService::oldestWaitingMs() const
{
    const std::lock_guard<std::mutex> lock{mutex_};
    if (waiting_.empty())
    {
        askedAt_.clear();
        return 0.0;
    }
    const auto oldest = waiting_.begin()->first; // the identifiers grow with each request
    askedAt_.erase(askedAt_.begin(), askedAt_.lower_bound(oldest));
    const auto found = askedAt_.find(oldest);
    return found != askedAt_.end() ? found->second : 0.0;
}

void NotesService::setStage(Stage stage, std::string why)
{
    stage_.store(stage);
    const std::lock_guard<std::mutex> lock{mutex_};
    why_ = std::move(why);
}

void NotesService::killForTest()
{
    processes::killTree(processId_);
}

void NotesService::start()
{
    if (stage_.load() != Stage::stopped)
        return;
    stop(); // what an ended process left: its thread, its socket

    listener_ = std::make_unique<juce::StreamingSocket>();
    if (!listener_->createListener(0, "127.0.0.1"))
    {
        listener_.reset();
        setStage(Stage::failed, tr("aucun port local libre pour le service des notes"));
        say(why());
        return;
    }
    const auto python = services_.getChildFile(".venv").getChildFile("Scripts").getChildFile("python.exe");
    juce::StringArray command{python.getFullPathName(),
                              "-m",
                              "daw_services",
                              "notes",
                              "--model",
                              juce::String{model_},
                              "--port",
                              juce::String{listener_->getBoundPort()}};
    if (model_ == "fake-lent")
        command.addArray(juce::StringArray{"--delai", juce::String{delaySeconds_}});
    process_ = std::make_unique<juce::ChildProcess>();
    say("lancement de " + command.joinIntoString(" ").toStdString());
    const auto before = processes::children();
    const auto started =
        process_->start(command, juce::ChildProcess::wantStdOut | juce::ChildProcess::wantStdErr);
    processId_ = started ? processes::startedBetween(before, processes::children()) : 0;
    if (!started)
    {
        process_.reset();
        listener_.reset();
        setStage(Stage::failed, tr("le service des notes n'a pas démarré"));
        say(why());
        return;
    }
    output_ = std::make_unique<ProcessOutput>(
        *process_, [](const juce::String& said) { say("dit : " + said.toStdString()); });
    setStage(Stage::starting, tr("le service des notes charge {1}", model_));
    startThread();
    send(R"({"id": 0, "method": "load"})");
}

void NotesService::stop()
{
    signalThreadShouldExit();
    if (connection_ != nullptr)
        connection_->close();
    if (listener_ != nullptr)
        listener_->close();
    stopThread(3000);
    // The launcher, and the Python under it (ProcessTree.h).
    processes::killTree(processId_);
    processId_ = 0;
    if (process_ != nullptr)
    {
        process_->kill();
        output_.reset();
        process_.reset();
    }
    connection_.reset();
    listener_.reset();
    connected_.store(false);

    std::map<std::int64_t, Answered> unanswered;
    {
        const std::lock_guard<std::mutex> lock{mutex_};
        unanswered.swap(waiting_);
        unsent_.clear();
    }
    for (auto& [id, answered] : unanswered)
        juce::MessageManager::callAsync(
            [alive = alive_, answered = std::move(answered)]
            {
                if (alive->load())
                    answered(
                        domain::fail(domain::ErrorCode::conflict, tr("le service des notes s'est arrêté")));
            });
}

void NotesService::ask(const domain::generation::SuiteRequest& request, Answered answered)
{
    const auto now = juce::Time::getMillisecondCounterHiRes();
    lastAskedMs_.store(now);
    std::int64_t id = 0;
    {
        const std::lock_guard<std::mutex> lock{mutex_};
        id = nextId_++;
        waiting_[id] = std::move(answered);
        askedAt_[id] = now;
    }
    send(domain::json::write(Value::object(
        {{"id", Value{id}}, {"method", Value{std::string{"suite"}}}, {"request", request.toValue()}})));
}

void NotesService::send(const std::string& line)
{
    const std::lock_guard<std::mutex> lock{mutex_};
    if (!connected_.load() || connection_ == nullptr)
    {
        unsent_.push_back(line);
        return;
    }
    const auto framed = line + "\n";
    connection_->write(framed.data(), static_cast<int>(framed.size()));
}

void NotesService::run()
{
    if (listener_ == nullptr || process_ == nullptr || output_ == nullptr)
        return;
    if (!ProcessOutput::waitForCall(
            *listener_, *process_, acceptTimeoutMs, [this] { return threadShouldExit(); }))
    {
        if (!threadShouldExit())
        {
            // Dead before it called: its last words, not a 30 s wait.
            setStage(Stage::failed,
                     process_->isRunning()
                         ? tr("le service des notes ne s'est pas connecté")
                         : output_->endedBeforeCall(tr("le service des notes")).toStdString());
            say(why());
        }
        return;
    }
    auto* accepted = listener_->waitForNextConnection();
    if (accepted == nullptr)
        return;
    {
        const std::lock_guard<std::mutex> lock{mutex_};
        connection_.reset(accepted);
        connected_.store(true);
        for (const auto& line : unsent_)
        {
            const auto framed = line + "\n";
            connection_->write(framed.data(), static_cast<int>(framed.size()));
        }
        unsent_.clear();
    }

    std::array<char, 8192> buffer{};
    juce::String incoming;
    while (!threadShouldExit() && connection_->isConnected())
    {
        const auto ready = connection_->waitUntilReady(true, readTimeoutMs);
        if (ready < 0)
            break;
        if (ready == 0)
            continue;
        const auto read = connection_->read(buffer.data(), static_cast<int>(buffer.size()), false);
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
    connected_.store(false);
    if (!threadShouldExit() && stage_.load() != Stage::failed)
    {
        setStage(Stage::stopped, tr("le service des notes s'est arrêté"));
        say(why());
        // The requests it took with it: answered now, each by the Markov chain (ServiceSource).
        std::map<std::int64_t, Answered> unanswered;
        {
            const std::lock_guard<std::mutex> lock{mutex_};
            unanswered.swap(waiting_);
        }
        for (auto& [id, answered] : unanswered)
            juce::MessageManager::callAsync(
                [alive = alive_, answered = std::move(answered)]
                {
                    if (alive->load())
                        answered(domain::fail(domain::ErrorCode::conflict,
                                              tr("le service des notes s'est arrêté")));
                });
    }
}

void NotesService::handleLine(const juce::String& line)
{
    auto parsed = domain::json::read(line.toStdString());
    if (!parsed)
        return;
    const auto& message = parsed.value();
    const auto event = text(message, "event");
    const auto readId = message.intAt("id");
    const auto id = readId ? readId.value() : std::int64_t{-1};

    if (event == "loaded")
    {
        const auto seconds = message.doubleAt("seconds");
        setStage(Stage::ready, {});
        say(model_ + " chargé en " + juce::String{seconds ? seconds.value() : 0.0, 2}.toStdString() + " s");
        return;
    }
    if (event == "error" && id == 0)
    {
        // The model could not load (its weights absent, ONNX Runtime missing): not again this session.
        setStage(Stage::failed, text(message, "message", tr("le modèle des notes ne s'est pas chargé")));
        say(why());
        return;
    }

    Answered answered;
    {
        const std::lock_guard<std::mutex> lock{mutex_};
        if (auto found = waiting_.find(id); found != waiting_.end())
        {
            answered = std::move(found->second);
            waiting_.erase(found);
        }
    }
    if (!answered)
        return;

    domain::Result<Ghosts> answer = domain::fail(domain::ErrorCode::invalidPayload, tr("la suite a échoué"));
    if (event == "notes")
    {
        const auto* notes = message.find("notes");
        answer = notes != nullptr ? domain::generation::ghostsFromValue(*notes)
                                  : domain::Result<Ghosts>{domain::ErrorCode::invalidPayload,
                                                           tr("une réponse sans notes")};
    }
    else
        answer = domain::fail(domain::ErrorCode::conflict, text(message, "message", tr("la suite a échoué")));
    juce::MessageManager::callAsync(
        [alive = alive_, answered = std::move(answered), answer = std::move(answer)]() mutable
        {
            if (alive->load())
                answered(std::move(answer));
        });
}

ServiceSource::ServiceSource(NotesService& service,
                             std::shared_ptr<const domain::generation::StyleModel> model)
    : service_(service)
    , markov_(std::make_shared<domain::generation::MarkovSource>(std::move(model)))
    , answeredBy_(std::make_shared<std::string>(service.model()))
{
}

void ServiceSource::suite(const domain::generation::SuiteRequest& request, Done done)
{
    struct Pending
    {
        domain::generation::SuiteRequest request;
        Done done;
        bool settled{false};
    };
    auto pending = std::make_shared<Pending>(Pending{request, std::move(done)});
    // Held by the answer and the deadline, not by this source: a suite closed keeps neither alive.
    const auto fromMarkov =
        [markov = markov_, by = answeredBy_, at = fellBackMs_](Pending& waited, const std::string& why)
    {
        *at = juce::Time::getMillisecondCounterHiRes();
        auto said = why;
        if (!said.empty() && said.back() == '.')
            said.pop_back(); // the service's sentences end with one
        say(said + " : la suite vient du Markov");
        *by = std::string{markov->name()};
        markov->suite(waited.request, std::move(waited.done));
    };

    if (service_.stage() == NotesService::Stage::stopped)
        service_.start(); // ended since the last suite: started again, this one from the Markov chain
    if (service_.stage() != NotesService::Stage::ready)
    {
        fromMarkov(*pending, service_.why());
        return;
    }
    // Still on a suite past its deadline: this one would wait behind it, and come from the Markov chain
    // 4 s later anyway. One still within its time is waited for, as before.
    if (const auto oldest = service_.oldestWaitingMs();
        oldest > 0.0 && juce::Time::getMillisecondCounterHiRes() - oldest >= deadlineMs)
    {
        fromMarkov(*pending, tr("le service est encore sur la suite d'avant"));
        return;
    }
    service_.ask(request,
                 [pending, fromMarkov, by = answeredBy_, name = service_.model()](
                     domain::Result<Ghosts> answer) mutable
                 {
                     if (pending->settled)
                     {
                         say("une réponse après l'échéance, ignorée");
                         return;
                     }
                     pending->settled = true;
                     if (!answer.ok())
                     {
                         fromMarkov(*pending, answer.error().message);
                         return;
                     }
                     *by = name;
                     pending->done(std::move(answer));
                 });
    atDeadline(pending, fromMarkov, juce::Time::getMillisecondCounterHiRes() + deadlineMs);
}

} // namespace daw::app
