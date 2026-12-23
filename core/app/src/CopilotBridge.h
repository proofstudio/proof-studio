// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "daw/domain/BlobRef.h"
#include "daw/domain/command/CommandBus.h"
#include "daw/domain/command/CommandQueue.h"
#include "daw/domain/command/CommandRegistry.h"
#include "daw/domain/copilot/PluginParameters.h"
#include "daw/domain/copilot/SongReading.h"
#include "daw/domain/copilot/StateView.h"
#include "daw/domain/project/ProjectState.h"
#include "daw/ui/model/CopilotHost.h"
#include "daw/ui/model/SampleHost.h"

#include <juce_events/juce_events.h>

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <future>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace juce
{
class ChildProcess;
class StreamingSocket;
class ThreadPool;
} // namespace juce

namespace daw::app
{

// The copilot, seen from the application: a Python process, a local socket,
// and the rule that the bus belongs to the message thread.
//
// Who calls whom, and why it goes both ways. The DAW listens on 127.0.0.1 on
// an ephemeral port and passes that port to the process it launches, so the
// child needs no configuration of its own and two DAWs on one machine do not
// fight over a port. Once connected, both sides ask:
//
//   the copilot asks the DAW    state.get, clip.notes, plugins.find,
//                               mix.levels, tools.list, commands.execute
//   the DAW asks the copilot    copilot.ask, once per request typed by the user
//
// The frame is one JSON object per line, UTF-8. Content-Length framing would
// buy nothing here: every message is small and a newline cannot appear inside
// a JSON string without being escaped.
//
// Threads. The socket is read by this object's own thread, and that thread
// never touches the bus or the project: commands go through a CommandQueue and
// are run by the message thread, reads are run by the message thread too and
// waited for. The process is watched by a timer, and its death is reported,
// never fatal: a DAW whose copilot died is a DAW.
class CopilotBridge final : public ui::CopilotHost,
                            private juce::Thread,
                            private juce::Timer,
                            private juce::AsyncUpdater
{
public:
    struct Wiring
    {
        domain::CommandBus& bus;
        domain::ProjectState& state;
        const domain::CommandRegistry& registry;

        // What this machine holds, asked for when the copilot wants it rather
        // than kept here: a scan can happen while the application runs.
        std::function<std::vector<domain::PluginRef>()> installedPlugins;

        // What the meters read now, as mix.levels answers it. Run on the
        // message thread, where the meters live.
        std::function<domain::Value()> levels;

        // The mix by the AI started from a sentence: it starts, says
        // what it does, and writes nothing. Run on the message thread.
        std::function<domain::Value(const domain::Value&)> startMix;

        // The stem separation of an audio clip started from a sentence:
        // it starts and says so; the stems are laid when it ends. Run on the
        // message thread.
        std::function<domain::Value(const domain::Value&)> separateStems;
        // An API key is there: without one, ready says what is off.
        std::function<bool()> keyPresent;
        // The key itself: sent to the copilot alone, on its
        // socket, once it has said its token. Read on the socket thread.
        std::function<std::string()> key;
        // The parameters a plugin of this machine declares:
        // what plugin.parameters answers and a plugin.set_parameter of the
        // copilot is checked against. Run on the message thread.
        domain::copilot::DeclaredParametersOf declaredParameters;
        // What a hosted plugin plays for one parameter, read after the group
        // is applied: a value the plugin does not play is said to the person.
        // Run on the message thread.
        domain::copilot::PlayedParameter playedParameter;
        // « Arrange comme la référence »: laid at once, kept
        // or refused in the canvas; says the sections, or why nothing was
        // laid. Run on the message thread.
        std::function<domain::Value()> arrangeLikeReference;
        // « Montre-moi »: a guide the copilot asks for (guide.show), checked against the
        // table and the project, shown, or why not; the targets it chooses among (guide.targets).
        // Run on the message thread. A request that showed applies no command.
        std::function<domain::Result<domain::Value>(const domain::Value&)> showGuide;
        std::function<domain::Value()> guideTargets;
        // Without a key, a sentence that asks to be shown, answered from F1 alone; « reprends ».
        // On the message thread; false when nothing was shown.
        std::function<bool(const std::string&)> guideFromWords;
        std::function<bool()> resumeGuide;
        // Whether « reprends » has something to take up. On the message thread.
        std::function<bool()> guideWaits;
        // What an answer of the model cost, in dollars, added to the month on this machine; and the month so
        // far. On the message thread.
        std::function<void(double)> spent;
        std::function<std::optional<double>()> month;
        // The channels whose card still waits for « Garder », which its generation does not hear.
        std::function<std::vector<domain::TrackId>()> unkept;
        // « Lire le morceau »: the measure of this project's render as it is now, or
        // nothing when the song changed since. On the message thread.
        std::function<std::optional<domain::copilot::SongSound>()> songSound;
        // « Fais-moi un beat »: the plan read from the sentence, written on an empty
        // project; {made, said}. On the message thread.
        std::function<domain::Value(const domain::Value&)> makeBeat;
        // « Fais-moi une batterie »: drums written by the DAW, with or without a key; {made,
        // said}. On the message thread.
        std::function<domain::Value()> makeDrums;
        // Claude, through the MCP door, wants to apply what removes much: the person is asked
        // in Proof's own window, never in Claude's conversation, where Claude could say « oui » itself.
        // `said` is what it removes, `label` the request; `answer` told once, on the message thread.
        std::function<void(std::string said, std::string label, std::function<void(bool)> answer)>
            confirmForClaude;
        // The MCP door's sounds: the browser's library, which its tools search, import and
        // measure; the folders and where their measure stands. On the message thread.
        std::function<ui::SampleHost*()> samples;
        std::function<domain::Value()> sampleFolders;
        // The AI wants a folder in the browser: asked in Proof's window, never in its conversation; on
        // « Ajouter », added and measured as a folder given by hand. `answer` told once, on the message
        // thread; false when the request already gave up: then nothing is added.
        std::function<void(std::string folder, std::string who, std::function<bool(bool)> answer)>
            addFolderForClaude;
        // The mix decided by the AI of the terminal: mix.measure, mix.propose and
        // mix.progress (MixSession::fromDoor). On the message thread.
        std::function<domain::Result<domain::Value>(const std::string& method, const domain::Value&)>
            mixFromDoor;
        // A guide is on the screen: the person does its gestures, so no group of the door is applied.
        // On the message thread.
        std::function<bool()> guideRunning;
    };

    // The services' folder (the one holding pyproject.toml): DAW_IA_SERVICES_DIR,
    // else services/ in the working directory or above the executable; none (an empty File, said once in
    // the log) when no such folder holds pyproject.toml.
    [[nodiscard]] static juce::File servicesFolder();

    explicit CopilotBridge(Wiring wiring);
    ~CopilotBridge() override;

    CopilotBridge(const CopilotBridge&) = delete;
    CopilotBridge& operator=(const CopilotBridge&) = delete;
    CopilotBridge(CopilotBridge&&) = delete;
    CopilotBridge& operator=(CopilotBridge&&) = delete;

    // Who asks a method of the bridge: its copilot's process, or Claude through the MCP door
    // (McpDoor.h), which reads, checks and applies, and nothing else.
    enum class Asker
    {
        copilot,
        claude
    };

    // One request of either door, answered: the JSON-RPC answer, null for a notification. Run on a
    // worker, never on a socket's thread nor the message thread. A group Claude applies goes to `queue`,
    // its door's own; the copilot's to the bridge's.
    [[nodiscard]] domain::Value answer(const domain::Value& message,
                                       std::shared_ptr<std::atomic<bool>> abandoned,
                                       Asker asker,
                                       domain::CommandQueue* queue);

    // Opens the port, launches the process and starts watching it. Failures
    // are states, not exceptions: the panel says what happened.
    void start();

    // A check's copilot: the process answers from this table, written
    // by the check, instead of a model. Before start().
    void answerFromTable(juce::File table) { table_ = std::move(table); }
    void stop();
    // The removal the person has not answered yet is refused, its worker released (Claude's door closing).
    void refuseWaiting();

    // For a check only: the process killed from outside, as a crash
    // of the service would end it. What follows is what a crash gets.
    void killForTest();

    // For a check only: the next request named `method`
    // finds the message thread held for `milliseconds`, longer than the bridge
    // waits for it.
    void holdMessageThreadForTest(std::string method, int milliseconds);
    // For scripts/verify-quit.ps1 only: requests stay in the queue, as if the
    // message thread never came round to them.
    void holdQueueForTest() { queueHeld_ = true; }
    // For a check only: the port the copilot is to connect to.
    [[nodiscard]] int portForTest() const noexcept { return port_; }

    // --- CopilotHost
    [[nodiscard]] Status status() const override;
    [[nodiscard]] bool keyed() const override;
    [[nodiscard]] std::string statusMessage() const override;
    [[nodiscard]] std::vector<Line> transcript() const override;
    void ask(std::string_view request) override;
    [[nodiscard]] bool guideWaits() const override;
    bool showWritten(std::string_view request) override
    {
        return wiring_.guideFromWords && wiring_.guideFromWords(std::string{request});
    }

    void restart() override;
    void stopRequest() override;
    [[nodiscard]] bool canRetry() const override;
    void retry() override;
    [[nodiscard]] std::optional<double> monthSpent() const override;
    [[nodiscard]] std::vector<std::string> capabilities() const override;

    // A line of the DAW's own in the conversation (what « Montre-moi » shows and sees).
    void tell(std::string text) { addLine(Line::From::daw, std::move(text)); }

    // Montre-moi's steps, as the panel's pastilles; `reach` moves the last of them.
    void tellSteps(std::string lead, std::vector<std::string> steps);
    void reach(std::size_t step);

    // True when the copilot's process is connected: a mix, a remark or a sound's words can be asked of its
    // model. Whether the model then answers is another matter.
    [[nodiscard]] bool canInterpret() const noexcept { return connected_; }

    // --- the mix

    // Sends the brief of a mix — numbers only — and, on a second round, the
    // proposal and what the guards refused of it. `decided` is called once,
    // on the message thread, with the proposal as the model wrote it (the
    // caller checks it), or a French failure. Nothing when the process is
    // not there: the caller falls back on the rules.
    using Decided = std::function<void(domain::Result<domain::Value> proposal, domain::Value usage)>;
    void decideMix(const domain::Value& brief,
                   const domain::Value& previous,
                   const domain::Value& refusals,
                   Decided decided);

    // --- « Remplacer ce son »
    bool readWords(const std::string& phrase, std::function<void(WordsRead)> answered) override;

    // « Proof parle le premier »: the rules
    // find, the model picks one finding or none, and the rule's own sentence is said as a line of the
    // conversation, never over a request. Message thread. Nothing when it cannot be asked yet; else whether a
    // model was asked: no finding, no call, nothing to say. `answered`, for the bench (--ask-file): told on
    // the message thread with the sentence said (empty: none) and what it cost.
    using RemarkAnswered = std::function<void(const std::string& sentence, double costUsd, bool failed)>;
    std::optional<bool> offerRemark(RemarkAnswered answered = {});
    // Whoever asked is gone: its `answered` is never called (AskOnce's destructor).
    void forgetRemark();
    // Whether a remark unasked was said since this process started.
    [[nodiscard]] bool hasRemarked() const;

private:
    // --- the socket thread
    void run() override;
    // The first line of a connection says the token given to the child.
    [[nodiscard]] bool greeted();
    void readMessages();
    void handleMessage(const juce::String& line);
    // Run on a worker, never on the socket thread: a request waits for the
    // message thread or for the person, and the socket must stay read
    // meanwhile, if only to hear that the copilot gave up (rpc.cancel).
    void handleRequest(const domain::Value& message, std::shared_ptr<std::atomic<bool>> abandoned);
    void handleAnswer(const domain::Value& message);
    void send(const domain::Value& message);

    // --- the message thread
    void timerCallback() override;
    void handleAsyncUpdate() override;

    // Runs `job` on the message thread and waits for it. Used by the socket
    // thread for the reads: a project read from two threads is a race, even
    // when nothing is written.
    [[nodiscard]] domain::Result<domain::Value>
    onMessageThread(std::function<domain::Result<domain::Value>()> job);

    [[nodiscard]] domain::Result<domain::Value> readState() const;
    [[nodiscard]] bool stoppedInFlight() const;
    [[nodiscard]] domain::copilot::MachinePlugins machinePlugins() const;

    // --- state shared between the two threads
    void setStatus(Status status, std::string message);
    // Ready, said: empty with a key; without one, what is off and what is not.
    [[nodiscard]] std::string readyNote() const;
    void addLine(Line::From from, std::string text, std::string group = {});

    [[nodiscard]] juce::StringArray childCommand(int port) const;

    Wiring wiring_;
    // Rebuilt at every start: close() is final by design, so a queue that was
    // closed when the process died cannot serve the process that replaces it.
    std::unique_ptr<domain::CommandQueue> queue_;

    std::unique_ptr<juce::StreamingSocket> listener_;
    std::unique_ptr<juce::StreamingSocket> connection_;
    std::unique_ptr<juce::ChildProcess> process_;
    std::uint32_t processId_{0}; // uv's, found at start (ProcessTree.h)
    int port_{0};
    std::string token_;
    juce::File table_;

    mutable std::mutex mutex_;
    Status status_{Status::stopped};
    double startedAtMs_{0.0}; // message thread
    std::string statusMessage_;
    std::vector<Line> transcript_;

    // The mixes and the words asked and not yet answered, by request id: an id missing here is a copilot.ask.
    std::map<std::int64_t, Decided> mixes_;
    std::map<std::int64_t, std::function<void(WordsRead)>> words_;
    // What the last group applied and what it does not play,
    // until the copilot's answer to it is shown.
    std::vector<std::string> applied_;
    std::string unplayed_;
    std::string appliedGroup_; // its history entry: « Refuser » under the answer takes back this one only

    // What song.read answered during this request, said under the answer as « Lu : … ».
    std::string read_;
    // The remark asked, the findings it chooses from, and whether one was said since the process started.
    std::int64_t remarking_{0};
    std::vector<domain::copilot::Remark> findings_;
    bool remarked_{false};
    RemarkAnswered remarkAnswered_;
    // The groups being applied, from the request until applied_ says them: the answer of a
    // copilot that stopped waiting can come first, read on the socket's thread, and would say
    // « Rien n'a été changé » under a group applied a moment later.
    int executing_{0};
    std::condition_variable executed_;
    // « Réessayer » and « Arrêter »: the last request typed and whether it failed; the
    // copilot.ask in flight, and the one the person stopped, whose answer is then not shown and whose
    // groups are refused until the next request.
    std::string lastRequest_;
    bool lastFailed_{false};
    std::int64_t asking_{0};
    std::int64_t stopped_{0};
    std::string heldMethod_;
    int heldMs_{0};
    std::atomic<bool> queueHeld_{false};
    // A guide was shown during the request in flight: its commands are refused.
    std::atomic<bool> guiding_{false};

    // The person's answer to a phrase said aloud that removes, given once:
    // by the person, or "no" by stop().
    struct Decision
    {
        std::promise<bool> promise;
        std::atomic<bool> given{false};
        // True for the answer taken: a later one (a box answered after its worker gave up) is not.
        bool give(bool accepted)
        {
            if (given.exchange(true))
                return false;
            promise.set_value(accepted);
            return true;
        }
    };
    // Every answer a worker waits for (the door serves two at once, a box of each may be
    // open): stop() and refuseWaiting() say "no" for all of them.
    std::vector<std::shared_ptr<Decision>> waiting_;
    [[nodiscard]] std::shared_ptr<Decision> awaitDecision();
    void forgetDecision(const std::shared_ptr<Decision>& decision);

    // The requests of the copilot being handled, by id: rpc.cancel sets the
    // flag, and a group not yet applied is then refused.
    std::map<std::int64_t, std::shared_ptr<std::atomic<bool>>> abandoned_;
    std::unique_ptr<juce::ThreadPool> workers_;

    std::mutex writeMutex_;
    std::atomic<std::int64_t> nextRequestId_{1};
    std::atomic<bool> connected_{false};
    juce::String incoming_;
};

} // namespace daw::app
