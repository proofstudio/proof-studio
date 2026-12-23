// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "ProcessOutput.h"
#include "daw/domain/generation/Continuation.h"

#include <juce_core/juce_core.h>
#include <juce_events/juce_events.h>

#include <atomic>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace daw::app
{

// The model of notes: `daw-services
// notes`, a Python process of its own, started when a model is chosen
// (--notes-model, or this machine's notes.model), never by default, and kept
// loaded while Proof lives. It receives a SuiteRequest's value, never the
// project, and never the API key (the DAW took it out of its environment at
// launch). One JSON object a line on a local socket, as the voice
// (services/src/daw_services/notes/service.py). Its answers come on the
// message thread, once each.
class NotesService final : private juce::Thread
{
public:
    enum class Stage
    {
        starting, // launched, the model loading
        ready,
        stopped, // ended, or not started yet: the next suite starts it again
        failed,  // could not start, or the model is not on the machine: never again in this session
    };
    using Answered = std::function<void(domain::Result<std::vector<domain::generation::GhostNote>>)>;

    // `model`: fake, fake-lent, amt-small or amt-medium. `delaySeconds`: how long
    // fake-lent sleeps before it answers (a verification).
    NotesService(juce::File services, std::string model, double delaySeconds = 30.0);
    ~NotesService() override;

    NotesService(const NotesService&) = delete;
    NotesService& operator=(const NotesService&) = delete;

    // Launches the process; the model loads at once. Nothing when it runs, or failed.
    void start();
    // Asks for a suite: only when ready.
    void ask(const domain::generation::SuiteRequest& request, Answered answered);

    [[nodiscard]] Stage stage() const noexcept { return stage_.load(); }
    [[nodiscard]] const std::string& model() const noexcept { return model_; }
    // Why the stage is what it is, in French, for the journal.
    [[nodiscard]] std::string why() const;
    // The requests asked and not answered.
    [[nodiscard]] std::size_t waiting() const;
    // When the oldest request still waiting was asked (getMillisecondCounterHiRes), 0 when none waits.
    [[nodiscard]] double oldestWaitingMs() const;
    // When the last request was asked (juce::Time::getMillisecondCounterHiRes): a verification times the
    // deadline from it, not from its own step.
    [[nodiscard]] double lastAskedMs() const noexcept { return lastAskedMs_.load(); }

    // A verification kills the process in the middle of a request.
    void killForTest();

private:
    void stop();
    void run() override;
    void handleLine(const juce::String& line);
    void send(const std::string& line);
    void setStage(Stage stage, std::string why);

    const juce::File services_;
    const std::string model_;
    const double delaySeconds_;
    std::shared_ptr<std::atomic<bool>> alive_;
    std::atomic<Stage> stage_{Stage::stopped};

    std::unique_ptr<juce::StreamingSocket> listener_;
    std::unique_ptr<juce::StreamingSocket> connection_;
    std::unique_ptr<juce::ChildProcess> process_;
    std::unique_ptr<ProcessOutput> output_; // what it says: let go of after it is killed
    std::uint32_t processId_{0};
    std::atomic<bool> connected_{false};
    std::atomic<double> lastAskedMs_{0.0};

    mutable std::mutex mutex_;
    std::string why_;
    std::int64_t nextId_{1};
    std::map<std::int64_t, Answered> waiting_;
    mutable std::map<std::int64_t, double> askedAt_; // by request, trimmed to those still waiting
    std::vector<std::string> unsent_;
};

// The NoteSource that asks the service (SuiteHost::makeSource): the first source
// that answers later. When the service is not there, not ready yet, failed,
// killed in the middle of a request or slower than the deadline, the suite comes
// from the Markov chain at once, without waiting nor holding the canvas, and the
// journal says why. An answer after the deadline is dropped. name() says who
// answered the last suite: the service's model, or « markov ».
class ServiceSource final : public domain::generation::NoteSource
{
public:
    static constexpr int deadlineMs = 4000;

    ServiceSource(NotesService& service, std::shared_ptr<const domain::generation::StyleModel> model);

    void suite(const domain::generation::SuiteRequest& request, Done done) override;
    [[nodiscard]] std::string_view name() const noexcept override { return *answeredBy_; }
    // When the Markov chain last answered in the service's place, on the clock of NotesService::lastAskedMs.
    [[nodiscard]] double lastFallbackMs() const noexcept { return *fellBackMs_; }

private:
    NotesService& service_;
    std::shared_ptr<domain::generation::MarkovSource> markov_;
    std::shared_ptr<std::string> answeredBy_;
    std::shared_ptr<double> fellBackMs_{std::make_shared<double>(0.0)};
};

} // namespace daw::app
