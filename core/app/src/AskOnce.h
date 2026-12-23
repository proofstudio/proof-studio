// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "CopilotBridge.h"
#include "daw/domain/Value.h"
#include "daw/domain/command/CommandBus.h"
#include "daw/domain/command/CommandRegistry.h"
#include "daw/domain/project/ProjectState.h"

#include <juce_core/juce_core.h>
#include <juce_events/juce_events.h>

#include <functional>
#include <string>
#include <vector>

namespace daw::app
{

// --ask-once "<demande>": one request to the copilot, on the project the
// application opened, then out. What a person gets from typing it in the
// Proof panel: the model's sentence, what the DAW says it applied and did not,
// how long it took, all in daw.log, the tokens beside them (the bridge writes
// them). The group is then undone: the project is left as it was.
//
// --ask-file <entrée.json> --ask-sortie <sortie.jsonl>: the same
// for the copilot's bench, a list of
// requests on one project. The entry says the commands that write the project,
// those that give the transport back after each request, and the requests,
// each with what to answer if the copilot asks instead of acting, and what to
// say next whatever it did (the conversation goes on). For each
// request, a line: the project before and after, all that was said, the time.
//
// Neither is a verification, as --mix-once is not: they check nothing, call
// the API and cost money, and never run in CI. The first use of --ask-once is
// the request that ended on « The read operation timed out ».
class AskOnce final : private juce::Timer
{
public:
    AskOnce(CopilotBridge& copilot, domain::CommandBus& bus, std::string request, std::function<void()> done);
    AskOnce(CopilotBridge& copilot,
            domain::CommandBus& bus,
            const domain::ProjectState& state,
            const domain::CommandRegistry& registry,
            juce::File entry,
            juce::File out,
            std::function<void()> done);
    ~AskOnce() override;

    AskOnce(const AskOnce&) = delete;
    AskOnce& operator=(const AskOnce&) = delete;
    AskOnce(AskOnce&&) = delete;
    AskOnce& operator=(AskOnce&&) = delete;

    // « Lire le morceau »: each request waits until the song's sound is measured (at most
    // soundWaitMs), and the reading Proof would give is written once, after the project's line, as
    // {"lecture": …}: the bench judges its findings (the remarks Proof would make unasked).
    static constexpr double soundWaitMs = 180000.0;
    void waitForSound(std::function<bool()> pending, std::function<domain::Value()> reading);
    // Before each request: a guide left on the screen by the one before is closed, as Échap would (the
    // terminal's AI applies nothing under it).
    void beforeEach(std::function<void()> leave) { leave_ = std::move(leave); }

private:
    struct Asked
    {
        std::string id;
        std::string request;
        std::string reply;             // said if the copilot asks instead of acting
        std::vector<std::string> then; // said after it, whatever it answered
    };

    void timerCallback() override;
    void finish(const juce::String& why);
    void ask(const std::string& request);
    [[nodiscard]] bool askedAndWaiting() const;
    void logAnswer(double waited);

    // The bench's list.
    void prepare();
    void askNext();
    void recordAnswer(bool timedOut);
    [[nodiscard]] bool run(const domain::Value& commands);
    [[nodiscard]] domain::Value project() const;

    CopilotBridge& copilot_;
    domain::CommandBus& bus_;
    const domain::ProjectState* state_{nullptr};
    const domain::CommandRegistry* registry_{nullptr};
    std::string request_;
    std::function<void()> done_;
    double startedAtMs_{0.0};
    bool asked_{false};
    std::size_t linesBefore_{0};

    juce::File entry_;
    juce::File out_;
    bool prepared_{false};
    std::vector<Asked> requests_;
    std::size_t next_{0};
    domain::Value reset_{};
    domain::Value before_{};
    double firstAskedAtMs_{0.0};
    std::size_t firstLine_{0};
    bool replied_{false};
    std::size_t thenSaid_{0};
    // The project after each phrase said, the phrases of `then` included: « une autre » is judged against
    // what the first answer wrote (the notes' bench).
    domain::Value::Array steps_;
    std::function<void()> leave_;
    std::function<bool()> soundPending_;
    std::function<domain::Value()> reading_;
    double soundSinceMs_{0.0};
    bool readingWritten_{false};
    // Proof's remark on the song read, written as {"remarque": …, "cout": …} before the first request.
    static constexpr double remarkWaitMs = 60000.0;
    bool remarkWaiting_{false};
    bool reads_{false}; // the entry's "lire"
    double remarkSinceMs_{0.0};
};

} // namespace daw::app
