// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include <juce_events/juce_events.h>

#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace daw::ui
{

// What the copilot panel is allowed to know.
//
// The copilot is a separate process, reached over a socket, watched by the
// application. None of that belongs in a panel: the panel has a field, a send
// button, a conversation and a state to show. It asks, and it is told.
//
// The same shape as PluginHost and WorkspaceHost, for the same reason: what is
// framework, process or machine stops at the application, and core/ui stays
// buildable without any of it.
//
// It is a ChangeBroadcaster because an answer arrives on a socket thread and a
// repaint belongs to the message thread. The broadcaster defers and collapses,
// so a burst of lines costs one repaint.
class CopilotHost : public juce::ChangeBroadcaster
{
public:
    enum class Status
    {
        // No process. Either it was never started, or it died and the
        // application said so — the DAW goes on either way.
        stopped,

        starting,

        // The process answers, and nothing is being asked of it. Or, without
        // an API key, no process at all: statusMessage() says it is off,
        // and a request is answered with where the key goes.
        ready,

        // A request is running. The interface must stay alive throughout: the
        // model thinks for seconds, and a frozen window for seconds is a
        // broken application as far as anyone using it is concerned.
        working,

        // The process is there and cannot work — no API key, no network. The
        // reason is in statusMessage(), in French, because it is read.
        failed
    };

    // One line of the conversation. The copilot's answers are in French, and
    // so are its refusals: "I could not do that" is an answer, not a crash.
    struct Line
    {
        enum class From
        {
            user,
            copilot,
            failure,
            // What the DAW itself says it applied, under the copilot's
            // sentence.
            daw,
            // Montre-moi's steps: `text` leads, each step a pastille under it, those before
            // `reached` ticked, the one at `reached` lit.
            guide
        };

        From from{From::user};
        std::string text;
        std::vector<std::string> steps;
        std::size_t reached{0};
        // « Fait : … »: the history entry the request applied, the one « Refuser » takes back.
        std::string group;
    };

    CopilotHost() = default;
    ~CopilotHost() override = default;

    CopilotHost(const CopilotHost&) = delete;
    CopilotHost& operator=(const CopilotHost&) = delete;
    CopilotHost(CopilotHost&&) = delete;
    CopilotHost& operator=(CopilotHost&&) = delete;

    [[nodiscard]] virtual Status status() const = 0;

    // Whether a model can answer (a key, or a check's table): ready without one, the copilot answers only its
    // written routes.
    [[nodiscard]] virtual bool keyed() const { return true; }

    // What to show next to the state. Empty when there is nothing to say.
    [[nodiscard]] virtual std::string statusMessage() const = 0;

    // A copy: the lines are written from another thread.
    [[nodiscard]] virtual std::vector<Line> transcript() const = 0;

    // Sends a request. Returns at once: whatever happens next arrives through
    // the broadcaster.
    virtual void ask(std::string_view request) = 0;

    // A route of Montre-moi written by hand, never the model, key or no key (« Ton premier
    // beat » from an empty project costs nothing). False when no route answers the words.
    virtual bool showWritten(std::string_view request)
    {
        static_cast<void>(request);
        return false;
    }

    // A guide stopped by Échap, or an offer put off, that « reprends » takes up. On the message thread.
    [[nodiscard]] virtual bool guideWaits() const { return false; }

    // Starts the process again after it died. The panel offers it; it never
    // does it on its own behind a click the user did not make.
    virtual void restart() = 0;

    // « Arrêter » while a request runs, « Réessayer » under one that failed. Stopped, a
    // request applies nothing; tried again, it is the same words asked again.
    virtual void stopRequest() {}
    [[nodiscard]] virtual bool canRetry() const { return false; }
    virtual void retry() {}

    // What the model has cost this month on this machine, in dollars; nothing when it is not counted.
    [[nodiscard]] virtual std::optional<double> monthSpent() const { return std::nullopt; }

    // Everything the copilot can reach: the command types it may ask for and
    // the methods the application answers it. What the "Mixer par l'IA" check
    // is run against.
    [[nodiscard]] virtual std::vector<std::string> capabilities() const = 0;

    // « Remplacer ce son »: a phrase said of a sound, read by the
    // model into the closed list of the kit's words, by their tokens
    // (domain::kit::tokenOf), and what of it no measure says. `answered` is
    // called once, on the message thread; `failure`, in French, when the
    // model gave nothing. False, and nothing called, when the copilot's
    // process is not there (no key): the safe words read the phrase.
    struct WordsRead
    {
        std::vector<std::string> words;
        std::vector<std::string> refused;
        std::string failure;
    };
    virtual bool readWords(const std::string& phrase, std::function<void(WordsRead)> answered) = 0;
};

} // namespace daw::ui
