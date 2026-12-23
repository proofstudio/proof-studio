// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "CopilotBridge.h"

#include "ProcessTree.h"
#include "daw/domain/Numbers.h"
#include "daw/domain/Tr.h"
#include "daw/domain/base/Beat.h"
#include "daw/domain/copilot/Applied.h"
#include "daw/domain/copilot/DoorTools.h"
#include "daw/domain/copilot/NotesWriting.h"
#include "daw/domain/copilot/Tools.h"
#include "daw/domain/project/InternalEffects.h"
#include "daw/domain/rights/Rights.h"
#include "daw/domain/serialization/Json.h"
#include "daw/ui/history/HistoryLog.h"
#include "daw/ui/model/CopilotRequest.h"
#include "daw/ui/model/DoorSamples.h"
#include "daw/ui/model/Gestures.h"
#include "daw/ui/model/Guide.h"
#include "daw/ui/model/StyleLearning.h"
#include "daw/ui/model/StyleSource.h"

#include <juce_core/juce_core.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdlib>
#include <future>
#include <optional>
#include <random>
#include <utility>

namespace daw::app
{
namespace
{

// A sum of dollars as the person reads it: « 0,04 $ », and under half a cent « moins d'un centime ».
[[nodiscard]] std::string priceOf(double dollars)
{
    if (dollars < 0.005)
        return tr("moins d'un centime");
    return domain::written(dollars, 2) + " $";
}

} // namespace

namespace
{

using domain::Value;

// Under the conversation, once a « Retirer » is clicked after the AI stopped waiting.
constexpr const char* answeredTooLate =
    trKey("Pas fait : ta réponse est venue trop tard, l'IA n'attendait plus. Redemande-lui.");
constexpr const char* guideOnScreen =
    trKey("Montre-moi est à l'écran : la personne fait les gestes, rien n'est appliqué. Échap le ferme.");
// How long a connection has to say who it is.
constexpr int helloTimeoutMs = 10000;

// A token the child alone is given: 128 bits from the system's generator.
std::string newToken()
{
    std::random_device device;
    std::string token;
    for (int word = 0; word < 4; ++word)
    {
        const auto bits = device();
        for (int shift = 28; shift >= 0; shift -= 4)
            token.push_back("0123456789abcdef"[(bits >> shift) & 0xF]);
    }
    return token;
}

// Set for the child alone: present while it is started, gone after, so the
// DAW's other children never inherit it.
void setTokenVariable(const std::string& token)
{
#if JUCE_WINDOWS
    _putenv_s("DAW_IA_COPILOT_JETON", token.c_str()); // empty removes it
#else
    if (token.empty())
        unsetenv("DAW_IA_COPILOT_JETON");
    else
        setenv("DAW_IA_COPILOT_JETON", token.c_str(), 1);
#endif
}

constexpr int readTimeoutMs = 200;
constexpr int watchIntervalMs = 1000;
// A process alive that never connects (uv waiting for a network, a Python that hangs): said after this
// long, with « Relancer ». Before, « Démarrage du copilote... » stayed for ever.
constexpr double startTimeoutMs = 60000.0;
constexpr int messageThreadTimeoutMs = 2000;
// The MCP server waits as long for the answer to a folder (mcp/__init__.py ADD_FOLDER_TIMEOUT).
constexpr int addFolderWaitSeconds = 600;

Value errorValue(std::string_view code, std::string message)
{
    return Value::object({{"code", Value{std::string{code}}}, {"message", Value{std::move(message)}}});
}

// Every failure the copilot can meet, said in French, because the panel shows
// it to whoever typed the request.
std::string describe(domain::ErrorCode code, const std::string& message)
{
    switch (code)
    {
    case domain::ErrorCode::unknownCommandType:
        return tr("Le copilote a demandé une action que ce logiciel ne connaît pas : {1}", message);
    case domain::ErrorCode::invalidPayload:
    case domain::ErrorCode::invalidArgument:
    case domain::ErrorCode::typeMismatch:
        return tr("Le copilote a envoyé une demande mal formée : {1}", message);
    case domain::ErrorCode::notFound:
        return tr("Le copilote a visé quelque chose qui n'existe pas : {1}", message);
    case domain::ErrorCode::conflict:
        return tr("Le projet a refusé : {1}", message);
    case domain::ErrorCode::wrongThread:
    case domain::ErrorCode::reentrantCall:
        return tr("Demande arrivée au mauvais moment, rien n'a été modifié : {1}", message);
    default:
        return tr("Le projet a refusé la demande du copilote : {1}", message);
    }
}

} // namespace

CopilotBridge::CopilotBridge(Wiring wiring)
    : juce::Thread{"copilot"}
    , wiring_{std::move(wiring)}
    , workers_{std::make_unique<juce::ThreadPool>(4)}
{
}

CopilotBridge::~CopilotBridge()
{
    stop();
}

// ---------------------------------------------------------------------------
// Life
// ---------------------------------------------------------------------------

void CopilotBridge::start()
{
    stop();

    // Without a key it has nothing to do: no process, its 60 to 100 MB
    // left to the machine. Fichier > Clé d'API starts it.
    if (auto note = readyNote(); !note.empty())
    {
        setStatus(Status::ready, std::move(note));
        return;
    }

    // No services: an empty --project is dropped from the command line, and uv would run whatever
    // `copilot` the PATH holds.
    if (juce::SystemStats::getEnvironmentVariable("DAW_IA_COPILOT_COMMAND", {}).isEmpty() &&
        servicesFolder() == juce::File{})
    {
        setStatus(Status::failed, tr("Les services de Proof sont introuvables : pose DAW_IA_SERVICES_DIR."));
        return;
    }

    setStatus(Status::starting, tr("Démarrage du copilote..."));

    // A port Windows gives: the fixed range 49500-49599 sat in
    // the dynamic range, where Hyper-V reserves blocks that change at boot.
    listener_ = std::make_unique<juce::StreamingSocket>();
    port_ = listener_->createListener(0, "127.0.0.1") ? listener_->getBoundPort() : 0;

    if (port_ <= 0)
    {
        listener_.reset();
        setStatus(Status::failed, tr("Aucun port local libre pour parler au copilote."));
        return;
    }

    process_ = std::make_unique<juce::ChildProcess>();
    const auto command = childCommand(port_);
    juce::Logger::writeToLog("copilot: launching " + command.joinIntoString(" "));
    const auto before = processes::children();
    token_ = newToken();
    setTokenVariable(token_);
    const auto started =
        process_->start(command, juce::ChildProcess::wantStdOut | juce::ChildProcess::wantStdErr);
    setTokenVariable({});
    processId_ = started ? processes::startedBetween(before, processes::children()) : 0;
    if (!started)
    {
        process_.reset();
        listener_.reset();
        setStatus(
            Status::failed,
            tr("Le process du copilote n'a pas démarré : {1}", command.joinIntoString(" ").toStdString()));
        return;
    }

    // The queue is drained on the message thread, and the socket thread is
    // what asks for it. The domain knows nothing of the AsyncUpdater behind.
    queue_ = std::make_unique<domain::CommandQueue>();
    queue_->onSubmitted([this] { triggerAsyncUpdate(); });

    startThread();
    startedAtMs_ = juce::Time::getMillisecondCounterHiRes();
    startTimer(watchIntervalMs);
}

void CopilotBridge::refuseWaiting()
{
    std::vector<std::shared_ptr<Decision>> waiting;
    {
        const std::lock_guard<std::mutex> lock{mutex_};
        waiting = waiting_;
    }
    for (const auto& decision : waiting)
        static_cast<void>(decision->give(false));
}

std::shared_ptr<CopilotBridge::Decision> CopilotBridge::awaitDecision()
{
    auto decision = std::make_shared<Decision>();
    const std::lock_guard<std::mutex> lock{mutex_};
    waiting_.push_back(decision);
    return decision;
}

void CopilotBridge::forgetDecision(const std::shared_ptr<Decision>& decision)
{
    const std::lock_guard<std::mutex> lock{mutex_};
    waiting_.erase(std::remove(waiting_.begin(), waiting_.end(), decision), waiting_.end());
}

void CopilotBridge::stop()
{
    stopTimer();
    signalThreadShouldExit();

    // Whoever waits is answered before any thread is asked to stop:
    // a worker waiting for the queue or for the person
    // could only be released by this very thread, and was killed by force.
    if (queue_ != nullptr)
        queue_->close();
    refuseWaiting();

    // Closing the sockets unblocks the reading thread, which would otherwise
    // sit in its timeout for as long as the timeout lasts.
    if (connection_ != nullptr)
        connection_->close();
    if (listener_ != nullptr)
        listener_->close();

    stopThread(2000);
    workers_->removeAllJobs(true, 4000);

    // uv, and the Pythons under it (ProcessTree.h).
    processes::killTree(processId_);
    processId_ = 0;
    if (process_ != nullptr)
    {
        process_->kill();
        process_.reset();
    }

    connection_.reset();
    listener_.reset();
    connected_ = false;
}

bool CopilotBridge::keyed() const
{
    // A check answering from a table needs no key.
    return table_ != juce::File{} || !wiring_.keyPresent || wiring_.keyPresent();
}

std::string CopilotBridge::readyNote() const
{
    if (keyed())
        return {};
    // Short enough for the status line of the copilot's page at its first
    // width: cut, it no longer said where the key goes.
    return tr("Sans clé : copilote éteint (Fichier > Clé d'API)");
}

void CopilotBridge::killForTest()
{
    // Python itself, as a crash of it: what holds the socket.
    processes::killTree(processId_);
}

void CopilotBridge::holdMessageThreadForTest(std::string method, int milliseconds)
{
    const std::lock_guard<std::mutex> lock{mutex_};
    heldMethod_ = std::move(method);
    heldMs_ = milliseconds;
}

void CopilotBridge::restart()
{
    start();
}

juce::File CopilotBridge::servicesFolder()
{
    if (const auto given = juce::SystemStats::getEnvironmentVariable("DAW_IA_SERVICES_DIR", {});
        given.isNotEmpty())
        return juce::File{given};

    // The working directory first, then the folders above the binary. The
    // working directory alone was the rule in earlier versions, and it held only for a
    // launch from the repository root: a double-click on the executable, or a
    // launch from anywhere else, started uv on a folder that does not exist
    // and the copilot died with code 2 before saying a word.
    const auto isServices = [](const juce::File& folder)
    { return folder.getChildFile("pyproject.toml").existsAsFile(); };

    auto candidate = juce::File::getCurrentWorkingDirectory().getChildFile("services");
    for (auto folder = juce::File::getSpecialLocation(juce::File::currentExecutableFile).getParentDirectory();
         !isServices(candidate) && folder.exists() && !folder.isRoot();
         folder = folder.getParentDirectory())
    {
        candidate = folder.getChildFile("services");
    }
    if (isServices(candidate))
        return candidate;
    // None, rather than the last folder tried: an
    // executable launched outside the repository wrote a .mcp.json on a Python that did not exist.
    static std::once_flag said;
    std::call_once(said, [] { juce::Logger::writeToLog("services introuvables, pose DAW_IA_SERVICES_DIR"); });
    return {};
}

juce::StringArray CopilotBridge::childCommand(int port) const
{
    // A whole command line, when the machine wants something else. Nothing in
    // here is a secret: the API key travels by environment, never by argument,
    // because arguments are readable by every process on the machine.
    const auto override = juce::SystemStats::getEnvironmentVariable("DAW_IA_COPILOT_COMMAND", {});
    if (override.isNotEmpty())
    {
        // fromTokens keeps the quotes it split on, and a path handed to a
        // process with its quotes still attached is a path that does not
        // exist.
        auto command = juce::StringArray::fromTokens(override, true);
        for (auto& argument : command)
            argument = argument.unquoted();

        command.add("--port");
        command.add(juce::String{port});
        return command;
    }

    const auto servicesDirectory = servicesFolder().getFullPathName();

    juce::StringArray command;
    command.add("uv");
    command.add("run");
    command.add("--project");
    command.add(servicesDirectory);
    command.add("daw-services");
    command.add("copilot");
    command.add("--port");
    command.add(juce::String{port});
    if (table_ != juce::File{})
    {
        command.add("--table");
        command.add(table_.getFullPathName());
    }
    return command;
}

// ---------------------------------------------------------------------------
// The socket thread
// ---------------------------------------------------------------------------

void CopilotBridge::run()
{
    if (listener_ == nullptr)
        return;

    // The first process to connect is the copilot only if it says the token
    // it was given: another local process is closed, and the
    // listener waits for the next one.
    for (;;)
    {
        auto* accepted = listener_->waitForNextConnection();
        if (accepted == nullptr)
        {
            if (!threadShouldExit())
                setStatus(Status::failed, tr("Le copilote ne s'est pas connecté."));
            return;
        }

        connection_.reset(accepted);
        if (greeted())
            break;

        juce::Logger::writeToLog("copilot: a connection without the token, closed");
        connection_->close();
        if (threadShouldExit())
            return;
    }
    // The API key, to this process alone: never in the
    // environment the DAW's other children inherit.
    if (const auto key = wiring_.key ? wiring_.key() : std::string{}; !key.empty())
        send(Value::object({{"jsonrpc", Value{std::string{"2.0"}}},
                            {"method", Value{std::string{"copilot.key"}}},
                            {"params", Value::object({{"key", Value{key}}})}}));
    connected_ = true;
    setStatus(Status::ready, readyNote());

    readMessages();

    connected_ = false;

    // A mix asked for and never answered: said, so that the mix falls back
    // on the rules instead of waiting for a process that is gone.
    std::map<std::int64_t, Decided> unanswered;
    {
        const std::lock_guard<std::mutex> lock{mutex_};
        unanswered.swap(mixes_);
    }
    for (auto& [id, decided] : unanswered)
        juce::MessageManager::callAsync(
            [decided = std::move(decided)]
            { decided(domain::fail(domain::ErrorCode::conflict, tr("le copilote s'est arrêté")), Value{}); });
    std::map<std::int64_t, std::function<void(WordsRead)>> unread;
    RemarkAnswered remark;
    {
        const std::lock_guard<std::mutex> lock{mutex_};
        unread.swap(words_);
        remarking_ = 0; // a remark asked of a process that died is never said
        remark = std::exchange(remarkAnswered_, {});
    }
    if (remark)
        juce::MessageManager::callAsync([remark = std::move(remark)] { remark({}, 0.0, true); });
    for (auto& [id, answered] : unread)
        juce::MessageManager::callAsync([answered = std::move(answered)]
                                        { answered(WordsRead{{}, {}, tr("le copilote s'est arrêté")}); });
}

bool CopilotBridge::greeted()
{
    // One line, within helloTimeoutMs: {"method": "copilot.hello", "params":
    // {"token": ...}}. What follows it on the wire stays for readMessages.
    incoming_.clear();
    std::array<char, 1024> buffer{};
    const auto deadline = juce::Time::getMillisecondCounter() + static_cast<juce::uint32>(helloTimeoutMs);
    while (!threadShouldExit() && incoming_.indexOfChar('\n') < 0 && incoming_.length() < 4096)
    {
        const auto now = juce::Time::getMillisecondCounter();
        if (now >= deadline)
            return false;
        const auto ready = connection_->waitUntilReady(true, static_cast<int>(deadline - now));
        if (ready <= 0)
            return false;
        const auto read = connection_->read(buffer.data(), static_cast<int>(buffer.size()), false);
        if (read <= 0)
            return false;
        incoming_ += juce::String::fromUTF8(buffer.data(), read);
    }

    const auto newline = incoming_.indexOfChar('\n');
    if (newline < 0)
        return false;
    const auto line = incoming_.substring(0, newline).trim();
    incoming_ = incoming_.substring(newline + 1);

    const auto parsed = domain::json::read(line.toStdString());
    if (!parsed)
        return false;
    const auto method = parsed.value().stringAt("method");
    const auto* params = parsed.value().find("params");
    if (!method || method.value() != "copilot.hello" || params == nullptr)
        return false;
    const auto token = params->stringAt("token");
    return token && !token_.empty() && token.value() == token_;
}

void CopilotBridge::readMessages()
{
    std::array<char, 8192> buffer{};

    while (!threadShouldExit() && connection_ != nullptr && connection_->isConnected())
    {
        const auto ready = connection_->waitUntilReady(true, readTimeoutMs);
        if (ready < 0)
            break;

        if (ready == 0)
            continue;

        const auto read = connection_->read(buffer.data(), static_cast<int>(buffer.size()), false);
        if (read <= 0)
            break;

        incoming_ += juce::String::fromUTF8(buffer.data(), read);

        // One JSON object per line. Anything after the last newline is the
        // beginning of a message that has not arrived whole yet.
        for (auto newline = incoming_.indexOfChar('\n'); newline >= 0; newline = incoming_.indexOfChar('\n'))
        {
            const auto line = incoming_.substring(0, newline).trim();
            incoming_ = incoming_.substring(newline + 1);

            if (line.isNotEmpty())
                handleMessage(line);
        }
    }

    if (!threadShouldExit())
        setStatus(Status::stopped, tr("Le copilote s'est arrêté. Le projet est intact."));
}

void CopilotBridge::handleMessage(const juce::String& line)
{
    auto parsed = domain::json::read(line.toStdString());
    if (!parsed)
        return;

    if (parsed.value().contains("method"))
    {
        const auto method = parsed.value().stringAt("method");
        const auto id = parsed.value().intAt("id");
        if (method && method.value() == "rpc.cancel")
        {
            if (const auto* params = parsed.value().find("params"); params != nullptr)
            {
                if (const auto given = params->intAt("id"); given)
                {
                    const std::lock_guard<std::mutex> lock{mutex_};
                    if (auto found = abandoned_.find(given.value()); found != abandoned_.end())
                        found->second->store(true);
                }
            }
            return;
        }

        auto abandoned = std::make_shared<std::atomic<bool>>(false);
        if (id)
        {
            const std::lock_guard<std::mutex> lock{mutex_};
            abandoned_[id.value()] = abandoned;
        }
        workers_->addJob([this, message = std::move(parsed).value(), abandoned]
                         { handleRequest(message, abandoned); });
        return;
    }

    // An answer waits for a group still being applied (handleAnswer): never on this thread, which must keep
    // reading, if only the request that applies it.
    workers_->addJob([this, message = std::move(parsed).value()] { handleAnswer(message); });
}

std::vector<std::string> CopilotBridge::capabilities() const
{
    // The commands it may ask for, and the methods handleRequest answers.
    auto offered = wiring_.registry.types();
    for (const auto* method : {"state.get",
                               "tools.list",
                               "clip.notes",
                               "plugins.find",
                               "plugin.parameters",
                               "mix.levels",
                               "gestures.list",
                               "song.read",
                               "notes.context",
                               "guide.show",
                               "guide.targets",
                               "beat.make",
                               "commands.check",
                               "commands.execute"})
        offered.emplace_back(method);
    return offered;
}

void CopilotBridge::handleRequest(const Value& message, std::shared_ptr<std::atomic<bool>> abandoned)
{
    if (auto answered = answer(message, std::move(abandoned), Asker::copilot, queue_.get());
        !answered.isNull())
        send(answered);
}

Value CopilotBridge::answer(const Value& message,
                            std::shared_ptr<std::atomic<bool>> abandoned,
                            Asker asker,
                            domain::CommandQueue* queue)
{
    const auto method = message.stringAt("method");
    if (!method)
        return {};
    const bool claude = asker == Asker::claude;

    {
        // A check's message thread held, as a heavy plugin window would hold
        // it, right before this request's task is posted behind it.
        const std::lock_guard<std::mutex> lock{mutex_};
        if (!heldMethod_.empty() && heldMethod_ == method.value())
        {
            juce::MessageManager::callAsync([held = heldMs_] { juce::Thread::sleep(held); });
            heldMethod_.clear();
        }
    }

    const auto* idValue = message.find("id");
    const auto* params = message.find("params");
    const Value empty{};
    const auto& arguments = params != nullptr ? *params : empty;

    Value result{};
    Value failure{};

    // Claude reads, checks and applies. The sounds of the browser are the door's alone;
    // the stems, the arrangement, the guide, the beat and the mix, with their cards, are its too.
    // mix.start stays the copilot's: the door measures, then proposes (mix.measure,
    // mix.propose).
    static const std::array<std::string_view, 22> claudeMethods{"beat.make",
                                                                "stems.separate",
                                                                "arrangement.reference",
                                                                "guide.show",
                                                                "guide.targets",
                                                                "mix.measure",
                                                                "mix.propose",
                                                                "mix.progress",
                                                                "samples.search",
                                                                "samples.folders",
                                                                "samples.add_folder",
                                                                "state.get",
                                                                "tools.list",
                                                                "clip.notes",
                                                                "plugins.find",
                                                                "plugin.parameters",
                                                                "mix.levels",
                                                                "gestures.list",
                                                                "song.read",
                                                                domain::copilot::notesContextName,
                                                                "commands.check",
                                                                "commands.execute"};
    // « Montre-moi » never does in the person's place: the door does not know where a request ends, so none
    // of these starts while the guide is on the screen (commands.execute looks again as it applies).
    static const std::array<std::string_view, 5> writes{
        "beat.make", "stems.separate", "arrangement.reference", "mix.propose", "commands.execute"};
    const auto guided = [this]
    {
        const auto running = onMessageThread(
            [this]() -> domain::Result<Value>
            { return Value{static_cast<bool>(wiring_.guideRunning) && wiring_.guideRunning()}; });
        return running && running.value() == Value{true};
    };
    if (claude && std::find(claudeMethods.begin(), claudeMethods.end(), std::string_view{method.value()}) ==
                      claudeMethods.end())
    {
        failure = errorValue("unknownMethod", tr("pas par cette porte : {1}", method.value()));
    }
    else if (claude &&
             std::find(writes.begin(), writes.end(), std::string_view{method.value()}) != writes.end() &&
             guided())
    {
        failure = errorValue("conflict", tr(guideOnScreen));
    }
    else if (method.value() == "state.get")
    {
        auto state = onMessageThread([this] { return readState(); });
        if (state)
            result = std::move(state).value();
        else
            failure = errorValue("state", state.error().message);
    }
    else if (method.value() == "tools.list")
    {
        auto tools = domain::copilot::toolsFor(wiring_.registry);
        if (tools)
        {
            tools.value().push_back(domain::copilot::generationTool());
            // The model writes melody, bass and chords itself.
            tools.value().push_back(domain::copilot::notesTool());
            result = domain::copilot::toValue(tools.value());
            // The MCP door's table: its own tools, and a $new: wherever an identifier goes.
            if (claude)
                result = domain::copilot::doorTable(result);
        }
        else
            failure = errorValue("tools", tools.error().message);
    }
    else if (method.value() == "gestures.list")
    {
        // What F1 shows, of the version that is running: docs/ is not installed.
        Value::Object pages;
        for (const auto& page : ui::gestures::pages())
        {
            Value::Array told;
            for (const auto& gesture : ui::gestures::of(page))
                told.emplace_back(Value{std::string{tr(gesture.gesture)} + domain::colon() +
                                        std::string{tr(gesture.effect)}});
            pages.emplace_back(page, Value::array(std::move(told)));
        }
        result = Value::object(std::move(pages));
    }
    else if (method.value() == "song.read")
    {
        // « Lire le morceau »: numbers only, never a sound sent to the model.
        auto read = onMessageThread(
            [this, claude]() -> domain::Result<Value>
            {
                const auto sound = wiring_.songSound ? wiring_.songSound() : std::nullopt;
                const auto reading = domain::copilot::readSong(
                    wiring_.state,
                    wiring_.unkept ? wiring_.unkept() : std::vector<domain::TrackId>{},
                    sound ? &*sound : nullptr);
                if (!claude) // « Lu : … » goes under the copilot's own answer
                {
                    const std::lock_guard<std::mutex> lock{mutex_};
                    read_ = reading.summary();
                }
                return reading.toValue();
            });
        if (read)
            result = std::move(read).value();
        else
            failure = errorValue("song", read.error().message);
    }
    else if (method.value() == domain::copilot::notesContextName)
    {
        // What plays where a line will sound, read by the rules: numbers only, as song.read.
        auto read = onMessageThread(
            [this, arguments]() -> domain::Result<Value>
            {
                auto context = domain::copilot::notesContext(wiring_.state,
                                                             arguments,
                                                             wiring_.unkept ? wiring_.unkept()
                                                                            : std::vector<domain::TrackId>{});
                if (!context)
                    return context.error();
                return context.value().toValue();
            });
        if (read)
            result = std::move(read).value();
        else
            failure = errorValue("notes", read.error().message);
    }
    else if (method.value() == "guide.targets")
    {
        auto listed = onMessageThread(
            [this]() -> domain::Result<Value>
            {
                if (!wiring_.guideTargets)
                    return domain::fail(domain::ErrorCode::notFound, "no guide in this process");
                return wiring_.guideTargets();
            });
        if (listed)
            result = std::move(listed).value();
        else
            failure = errorValue("guide", listed.error().message);
    }
    else if (method.value() == "guide.show")
    {
        // « Montre-moi »: shown on the screen, the person does every gesture.
        auto shown = onMessageThread(
            [this, arguments]() -> domain::Result<Value>
            {
                if (!wiring_.showGuide)
                    return domain::fail(domain::ErrorCode::notFound, "no guide in this process");
                return wiring_.showGuide(arguments);
            });
        if (shown)
        {
            if (!claude)
                guiding_ = true;
            result = std::move(shown).value();
        }
        else
        {
            failure = errorValue("guide", shown.error().message);
        }
    }
    else if (method.value() == "samples.search" || method.value() == "samples.folders")
    {
        // The browser's search and folders, read where the browser reads them.
        const bool search = method.value() == "samples.search";
        auto read = onMessageThread(
            [this, arguments, search]() -> domain::Result<Value>
            {
                auto* samples = wiring_.samples ? wiring_.samples() : nullptr;
                if (samples == nullptr)
                    return domain::fail(domain::ErrorCode::notFound, tr("pas de sons dans ce processus"));
                if (search)
                    return ui::door::searchAnswer(*samples, arguments);
                return wiring_.sampleFolders ? wiring_.sampleFolders()
                                             : ui::door::foldersAnswer(*samples, std::string{});
            });
        if (read)
            result = std::move(read).value();
        else
            failure = errorValue("samples", read.error().message);
    }
    else if (method.value() == "samples.add_folder")
    {
        // A folder the AI wants in the browser: the person says yes or no in Proof's window,
        // this worker waits as for a removal; never Claude's « oui ».
        const auto folder = arguments.stringAt("folder");
        const auto who = arguments.stringAt("who");
        // The path as given, before juce::File makes it absolute against Proof's own folder.
        const auto text = folder ? juce::String::fromUTF8(folder.value().c_str()) : juce::String{};
        if (!folder || !juce::File::isAbsolutePath(text) || !juce::File{text}.isDirectory())
            failure = errorValue("payload", tr("folder : le chemin complet d'un dossier de cette machine"));
        else if (!wiring_.addFolderForClaude)
            failure = errorValue("samples", tr("pas de navigateur dans ce processus"));
        else
        {
            const auto decision = awaitDecision();
            auto decided = decision->promise.get_future();
            juce::MessageManager::callAsync(
                [this, path = folder.value(), name = who ? who.value() : tr("L'IA"), decision]() mutable
                {
                    wiring_.addFolderForClaude(std::move(path),
                                               std::move(name),
                                               [decision](bool accepted)
                                               { return decision->give(accepted); });
                });
            // The client gives up after ten minutes (mcp/__init__.py ADD_FOLDER_TIMEOUT): so does this
            // worker, and a box answered later adds nothing.
            if (decided.wait_for(std::chrono::seconds{addFolderWaitSeconds}) != std::future_status::ready)
                static_cast<void>(decision->give(false));
            const bool accepted = decided.get();
            forgetDecision(decision);
            if (accepted)
                result = Value::object(
                    {{"ajoute", Value{true}},
                     {"mesure",
                      Value{tr("Proof mesure le dossier : samples.folders dit où en est la mesure, "
                               "samples.search trouve ses sons dès qu'ils sont listés.")
                                .view()}}});
            else
                failure = errorValue("refused", tr("la personne a refusé d'ajouter ce dossier dans Proof"));
        }
    }
    else if (method.value() == "clip.notes")
    {
        const auto clipText = arguments.stringAt("clipId");
        if (!clipText)
        {
            failure = errorValue("payload", clipText.error().message);
        }
        else
        {
            auto clipId = domain::ClipId::parse(clipText.value());
            if (!clipId)
            {
                failure = errorValue("payload", clipId.error().message);
            }
            else
            {
                auto notes = onMessageThread([this, id = clipId.value()]
                                             { return domain::copilot::clipNotes(wiring_.state, id); });
                if (notes)
                    result = std::move(notes).value();
                else
                    failure = errorValue("notFound", notes.error().message);
            }
        }
    }
    else if (method.value() == "mix.levels")
    {
        auto levels = onMessageThread(
            [this]() -> domain::Result<Value>
            {
                if (!wiring_.levels)
                    return domain::fail(domain::ErrorCode::notFound, "no meters in this process");
                return wiring_.levels();
            });
        if (levels)
            result = std::move(levels).value();
        else
            failure = errorValue("levels", levels.error().message);
    }
    else if (method.value() == "mix.start")
    {
        auto started = onMessageThread(
            [this, arguments]() -> domain::Result<Value>
            {
                if (!wiring_.startMix)
                    return domain::fail(domain::ErrorCode::notFound, "no mixer in this process");
                return wiring_.startMix(arguments);
            });
        if (started)
            result = std::move(started).value();
        else
            failure = errorValue("mix", started.error().message);
    }
    else if (method.value() == "mix.measure" || method.value() == "mix.propose" ||
             method.value() == "mix.progress")
    {
        auto answered = onMessageThread(
            [this, arguments, asked = method.value()]() -> domain::Result<Value>
            {
                if (!wiring_.mixFromDoor)
                    return domain::fail(domain::ErrorCode::notFound, "no mixer in this process");
                return wiring_.mixFromDoor(asked, arguments);
            });
        if (answered)
            result = std::move(answered).value();
        else
            failure = errorValue("mix", answered.error().message);
    }
    else if (method.value() == "stems.separate")
    {
        auto started = onMessageThread(
            [this, arguments]() -> domain::Result<Value>
            {
                if (!wiring_.separateStems)
                    return domain::fail(domain::ErrorCode::notFound, "no stem separator in this process");
                return wiring_.separateStems(arguments);
            });
        if (started)
            result = std::move(started).value();
        else
            failure = errorValue("stems", started.error().message);
    }
    else if (method.value() == "arrangement.reference")
    {
        auto arranged = onMessageThread(
            [this]() -> domain::Result<Value>
            {
                if (!wiring_.arrangeLikeReference)
                    return domain::fail(domain::ErrorCode::notFound, "no direction in this process");
                return wiring_.arrangeLikeReference();
            });
        if (arranged)
            result = std::move(arranged).value();
        else
            failure = errorValue("arrangement", arranged.error().message);
    }
    else if (method.value() == "beat.make")
    {
        auto made = onMessageThread(
            [this, claude, plan = arguments]() -> domain::Result<Value>
            {
                if (!wiring_.makeBeat)
                    return domain::fail(domain::ErrorCode::notFound, "no beat in this process");
                // On the message thread, where « Arrêter » is clicked: stopped before, nothing is written;
                // written, it is said as done and no longer stops.
                if (!claude && stoppedInFlight())
                    return domain::fail(domain::ErrorCode::conflict,
                                        tr("La personne a arrêté cette demande : rien n'est appliqué."));
                auto outcome = wiring_.makeBeat(plan);
                if (const auto done = outcome.boolAt("made"); !claude && done.ok() && done.value())
                {
                    const std::lock_guard<std::mutex> lock{mutex_};
                    applied_ = {tr("le beat, sur la carte du panneau Proof")};
                }
                return outcome;
            });
        if (made)
            result = std::move(made).value();
        else
            failure = errorValue("beat", made.error().message);
    }
    else if (method.value() == "plugins.find")
    {
        const auto query = arguments.stringAt("query");
        result = domain::copilot::findPlugins(machinePlugins(), query ? query.value() : std::string{});
    }
    else if (method.value() == "plugin.parameters")
    {
        // A plugin of the project by its pluginId, or one of the machine by
        // its format and identifier, before it is inserted.
        auto listed = onMessageThread(
            [this, arguments]() -> domain::Result<Value>
            {
                domain::PluginRef ref{};
                if (const auto pluginId = arguments.stringAt("pluginId"); pluginId)
                {
                    auto parsed = domain::PluginId::parse(pluginId.value());
                    if (!parsed)
                        return parsed.error();
                    const auto* plugin = wiring_.state.findPlugin(parsed.value());
                    if (plugin == nullptr)
                        return domain::fail(domain::ErrorCode::notFound,
                                            "no such plugin: " + pluginId.value());
                    ref = plugin->ref;
                }
                else
                {
                    const auto format = arguments.stringAt("format");
                    const auto identifier = arguments.stringAt("identifier");
                    if (!format || !identifier)
                        return domain::fail(domain::ErrorCode::invalidPayload,
                                            "pluginId, or format and identifier");
                    ref.format = format.value();
                    ref.identifier = identifier.value();
                    for (const auto& known : machinePlugins().available)
                    {
                        if (known.format == ref.format && known.identifier == ref.identifier)
                            ref.name = known.name;
                    }
                }
                if (ref.format == domain::PluginRef::internalFormat &&
                    domain::findInternalInstrument(ref.identifier) != nullptr)
                    return domain::fail(domain::ErrorCode::invalidPayload,
                                        tr("un instrument de Proof : il n'a aucun paramètre"));
                if (ref.format == domain::PluginRef::internalFormat)
                    return domain::fail(domain::ErrorCode::invalidPayload,
                                        tr("un effet du DAW : ses paramètres sont dans la description de "
                                           "plugin.set_parameter"));
                const auto declared =
                    wiring_.declaredParameters ? wiring_.declaredParameters(ref) : std::nullopt;
                if (!declared.has_value())
                    return domain::fail(domain::ErrorCode::notFound,
                                        tr("les paramètres de ce plugin ne se lisent pas sur cette machine"));
                return domain::copilot::describeParameters(ref, *declared);
            });
        if (listed)
            result = std::move(listed).value();
        else
            failure = errorValue("plugin", listed.error().message);
    }
    else if (method.value() == "commands.check" || method.value() == "commands.execute")
    {
        // Counted until what it applied is said (or it failed): the answer waits for it (handleAnswer).
        struct Executing
        {
            CopilotBridge* bridge{nullptr};
            explicit Executing(CopilotBridge* counted)
                : bridge(counted)
            {
                if (bridge != nullptr)
                {
                    const std::lock_guard<std::mutex> lock{bridge->mutex_};
                    ++bridge->executing_;
                }
            }
            ~Executing()
            {
                if (bridge == nullptr)
                    return;
                {
                    const std::lock_guard<std::mutex> lock{bridge->mutex_};
                    --bridge->executing_;
                }
                bridge->executed_.notify_all();
            }
            Executing(const Executing&) = delete;
            Executing& operator=(const Executing&) = delete;
        };
        // Claude's group is said in its own answer, never under the copilot's (handleAnswer waits for these).
        const Executing counted{method.value() == "commands.execute" && !claude ? this : nullptr};
        std::vector<domain::CommandQueue::Step> steps;
        const auto* commands = arguments.find("commands");
        // « Montre-moi » never does in the person's place: a request that showed applies nothing.
        if (method.value() == "commands.execute" && !claude && guiding_)
            failure =
                errorValue("guide",
                           tr("Montre-moi ne fait rien à la place de la personne : cette demande a montré, "
                              "elle n'applique aucune commande"));
        else if (method.value() == "commands.execute" && !claude && stoppedInFlight())
            failure = errorValue("stopped", tr("La personne a arrêté cette demande : rien n'est appliqué."));
        else if (commands == nullptr || commands->asArray() == nullptr || commands->asArray()->empty())
        {
            failure = errorValue("payload", "commands must be a non-empty array");
        }
        else
        {
            for (const auto& command : *commands->asArray())
            {
                const auto type = command.stringAt("type");
                const auto* payload = command.find("payload");
                if (!type || payload == nullptr)
                {
                    failure = errorValue("payload", "each command needs a type and a payload");
                    break;
                }

                // The MCP door's own tools are the door's alone: the copilot is not offered
                // them.
                if (!claude && domain::copilot::isDoorTool(type.value()))
                {
                    failure = errorValue("unknownCommand",
                                         tr("{1} : un outil de la porte MCP seulement", type.value()));
                    break;
                }
                steps.push_back(domain::CommandQueue::Step{type.value(), *payload});
            }
        }

        // Tried on a copy first, on the message thread where the project
        // lives: the steps the model sent, and pattern.generate turned into
        // the notes the generator writes, with the style learned from the
        // person. Nothing is applied here.
        auto expansion = std::make_shared<ui::copilot::Expansion>();
        if (failure.isNull())
        {
            auto tried = onMessageThread(
                [this, expansion, steps, guided = claude && method.value() == "commands.execute"]()
                    -> domain::Result<Value>
                {
                    // « Montre-moi » never does in the person's place: the door does not know where a
                    // request ends, so nothing is applied while the guide is on the screen.
                    if (guided && wiring_.guideRunning && wiring_.guideRunning())
                        return domain::fail(domain::ErrorCode::conflict, tr(guideOnScreen));
                    const auto& base = ui::styleModel();
                    auto* learning = ui::styleLearning();
                    const auto model =
                        learning != nullptr
                            ? learning->model(wiring_.state, base)
                            : std::shared_ptr<const domain::generation::StyleModel>{
                                  std::shared_ptr<const domain::generation::StyleModel>{}, &base};
                    auto* samples = wiring_.samples ? wiring_.samples() : nullptr;
                    *expansion = ui::copilot::expand(
                        wiring_.state,
                        wiring_.registry,
                        steps,
                        *model,
                        wiring_.unkept ? wiring_.unkept() : std::vector<domain::TrackId>{},
                        samples == nullptr
                            ? ui::door::Sounds{}
                            : ui::door::Sounds{[samples](const domain::ProjectState& state,
                                                         const domain::CommandQueue::Step& step)
                                               { return ui::door::soundCommandsOf(state, step, *samples); }});
                    // A parameter of a plugin of the person, which the domain
                    // cannot check: named as the plugin declares it, or refused.
                    if (expansion->ok())
                    {
                        if (auto refused = domain::copilot::checkPluginParameters(
                                wiring_.state, steps, wiring_.declaredParameters);
                            refused.has_value())
                            expansion->refusal = ui::copilot::Refusal{refused->index,
                                                                      domain::ErrorCode::invalidPayload,
                                                                      std::move(refused->message)};
                    }
                    return Value{};
                });
            if (!tried)
                failure = errorValue("state", tried.error().message);
        }

        const auto refusedText = [&expansion, &steps]
        {
            const auto& refusal = *expansion->refusal;
            return describe(
                refusal.code,
                tr("appel {1} ({2}) : {3}", refusal.index + 1, steps[refusal.index].type, refusal.message));
        };

        if (!failure.isNull())
        {
            // said below
        }
        else if (method.value() == "commands.check")
        {
            if (expansion->ok())
            {
                // What each notes.write wrote, by the rank of its call: the model reads it at its next turn.
                Value::Array written;
                for (const auto& [index, notes] : expansion->written)
                    written.push_back(Value::object(
                        {{"index", Value{static_cast<std::int64_t>(index)}}, {"notes", notes}}));
                Value::Array told;
                for (const auto& line : expansion->told)
                    told.push_back(Value{line});
                result = Value::object({{"ok", Value{true}},
                                        {"steps", Value{static_cast<std::int64_t>(expansion->steps.size())}},
                                        {"written", Value::array(std::move(written))},
                                        {"told", Value::array(std::move(told))}});
            }
            else
                result =
                    Value::object({{"ok", Value{false}},
                                   {"index", Value{static_cast<std::int64_t>(expansion->refusal->index)}},
                                   {"message", Value{refusedText()}}});
        }
        else if (!expansion->ok())
        {
            failure = errorValue("refused", refusedText());
        }
        else if (expansion->steps.empty())
        {
            // Nothing to apply (a sound already on its note): said, and no group.
            std::string text = tr("Rien n'a été changé dans le projet.");
            for (const auto& told : expansion->told)
                text += "\n" + told + ".";
            result = Value::object({{"said", Value{text}}});
        }
        else
        {
            domain::CommandQueue::Request request{};
            request.origin.actor = domain::Actor::copilot;
            if (const auto label = arguments.stringAt("label"); label)
                request.label = label.value();

            bool refusedByPerson = false;
            // Claude's door said the group removes much (its « confirm », removals.py): the person answers
            // in Proof's window, whatever Claude says.
            const auto confirm = arguments.stringAt("confirm");
            if (claude && confirm && !confirm.value().empty())
            {
                const auto decision = awaitDecision();
                auto decided = decision->promise.get_future();
                if (!wiring_.confirmForClaude)
                    static_cast<void>(decision->give(false));
                else
                    juce::MessageManager::callAsync(
                        [this, said = confirm.value(), label = request.label, decision]() mutable
                        {
                            wiring_.confirmForClaude(std::move(said),
                                                     std::move(label),
                                                     [this, decision](bool accepted)
                                                     {
                                                         if (!decision->give(accepted) && accepted)
                                                             addLine(Line::From::daw, tr(answeredTooLate));
                                                     });
                        });
                // The AI may stop waiting before the person answers (rpc.cancel, ten minutes): it has been
                // told that nothing was done, so a « Retirer » clicked later removes nothing, and says so.
                while (decided.wait_for(std::chrono::milliseconds{200}) != std::future_status::ready)
                    if (abandoned->load())
                        static_cast<void>(decision->give(false));
                refusedByPerson = !decided.get() && !abandoned->load();
                forgetDecision(decision);
            }
            const auto appliedSteps = expansion->steps;
            request.steps = std::move(expansion->steps);
            request.abandoned = abandoned;

            const auto label = request.label;
            if (refusedByPerson)
            {
                failure = errorValue("refused",
                                     tr("la personne a refusé dans Proof ce que cette demande retire ; "
                                        "rien n'est appliqué"));
            }
            else if (abandoned->load())
            {
                failure = errorValue("abandoned", tr("l'IA a cessé d'attendre ; rien n'est appliqué"));
            }
            else if (queue == nullptr)
            {
                failure = errorValue("stopped", tr("le copilote s'arrête ; rien n'est appliqué"));
            }
            else if (const auto outcome = queue->submit(std::move(request)).get(); outcome.ok())
            {
                Value::Array ids;
                ids.reserve(outcome.commandIds.size());
                for (const auto& id : outcome.commandIds)
                    ids.push_back(Value{id});

                result = Value::object(
                    {{"groupId", Value{outcome.groupId}}, {"commandIds", Value::array(std::move(ids))}});

                // What was applied, and what the plugins play, read after the
                // projection: the DAW says it under the copilot's
                // sentence, which is never the last word on a fact. Claude's
                // group: said at once in the conversation, under
                // its request, and in Claude's answer, in the same words.
                auto said = onMessageThread(
                    [this,
                     steps,
                     appliedSteps,
                     claude,
                     label,
                     told = expansion->told,
                     group = outcome.groupId]() -> domain::Result<Value>
                    {
                        auto done = domain::copilot::describeApplied(
                            wiring_.state,
                            appliedSteps,
                            [](std::string_view type)
                            { return std::string{ui::HistoryLog::describe(type)}; });
                        const auto found = domain::copilot::unplayedParameters(
                            wiring_.state, steps, wiring_.playedParameter);
                        auto unplayed =
                            found.empty() ? std::string{} : domain::copilot::describeUnplayed(found);
                        if (!claude)
                        {
                            const std::lock_guard<std::mutex> lock{mutex_};
                            applied_ = std::move(done);
                            unplayed_ = std::move(unplayed);
                            appliedGroup_ = group;
                            return Value{};
                        }
                        std::string text;
                        for (const auto& phrase : done)
                            text += tr(text.empty() ? "Fait : {1}" : " ; {1}", phrase);
                        text = text.empty() ? tr("Rien n'a été changé dans le projet.") : text + ".";
                        for (const auto& line : told)
                            text += "\n" + line + ".";
                        if (!unplayed.empty())
                            text += tr("\nPas fait : {1}", unplayed);
                        addLine(Line::From::copilot, label.empty() ? std::string{"Claude"} : label);
                        // With its group: the receipt of the Proof panel, « Garder » and « Refuser ».
                        addLine(Line::From::daw, text, done.empty() ? std::string{} : group);
                        return Value{text};
                    });
                if (claude && said && !said.value().isNull())
                    static_cast<void>(result.set("said", said.value()));
            }
            else
            {
                failure = errorValue("refused", describe(outcome.code, outcome.message));
            }
        }
    }
    else
    {
        failure = errorValue("unknownMethod", "no method " + method.value());
    }

    if (const auto id = message.intAt("id"); id && !claude) // the ids of Claude's door are its own
    {
        const std::lock_guard<std::mutex> lock{mutex_};
        abandoned_.erase(id.value());
    }

    if (idValue == nullptr || idValue->isNull())
        return {}; // a notification: nothing to answer

    Value reply = Value::object({{"jsonrpc", Value{std::string{"2.0"}}}, {"id", *idValue}});
    if (failure.isNull())
        static_cast<void>(reply.set("result", std::move(result)));
    else
        static_cast<void>(reply.set("error", std::move(failure)));
    return reply;
}

void CopilotBridge::handleAnswer(const Value& message)
{
    // What any answer of the model cost goes to the month, a mix or a read as much as a request.
    if (const auto* priced = message.find("result"); priced != nullptr && wiring_.spent)
        if (const auto dollars = priced->doubleAt("costUsd"); dollars && dollars.value() > 0.0)
            juce::MessageManager::callAsync([spent = wiring_.spent, cost = dollars.value()] { spent(cost); });

    // A remark offered: a line of the conversation, or nothing.
    if (const auto id = message.intAt("id"); id)
    {
        bool mine = false;
        std::string sentence;
        RemarkAnswered answered;
        {
            const std::lock_guard<std::mutex> lock{mutex_};
            if (remarking_ == id.value())
            {
                mine = true;
                remarking_ = 0;
                answered = std::exchange(remarkAnswered_, {});
                // Said only while nothing else is: a request asked meanwhile has the conversation.
                if (const auto* result = message.find("result"); result != nullptr && !result->isNull())
                    if (const auto chosen = result->stringAt("choice"); chosen && status_ == Status::ready)
                        sentence = domain::copilot::chosenSentence(findings_, chosen.value());
                remarked_ = remarked_ || !sentence.empty();
            }
        }
        if (mine)
        {
            if (answered)
            {
                const auto* result = message.find("result");
                double cost = 0.0;
                bool failed = result == nullptr || result->isNull();
                if (result != nullptr && !result->isNull())
                {
                    if (const auto dollars = result->doubleAt("costUsd"); dollars)
                        cost = dollars.value();
                    if (const auto broke = result->boolAt("failed"); broke && broke.value())
                        failed = true;
                }
                juce::MessageManager::callAsync([answered = std::move(answered), sentence, cost, failed]
                                                { answered(sentence, cost, failed); });
            }
            if (!sentence.empty())
            {
                juce::Logger::writeToLog(juce::String::fromUTF8(("remarque : " + sentence).c_str()));
                addLine(Line::From::copilot, sentence);
                addLine(Line::From::daw,
                        tr("Remarqué seul. Pour ne plus l'entendre sans le demander : écris « ne plus me le "
                           "dire »."));
            }
            return;
        }
    }

    // A mix asked for: its proposal, or why there is none.
    if (const auto id = message.intAt("id"); id)
    {
        Decided decided;
        {
            const std::lock_guard<std::mutex> lock{mutex_};
            if (auto found = mixes_.find(id.value()); found != mixes_.end())
            {
                decided = std::move(found->second);
                mixes_.erase(found);
            }
        }
        if (decided)
        {
            domain::Result<Value> proposal =
                domain::fail(domain::ErrorCode::conflict, tr("le copilote n'a rien rendu"));
            Value usage;
            if (const auto* result = message.find("result"); result != nullptr && !result->isNull())
            {
                if (const auto* cost = result->find("usage"); cost != nullptr)
                    usage = *cost;
                if (const auto* found = result->find("proposal"); found != nullptr)
                    proposal = *found;
                else if (const auto text = result->stringAt("message"); text)
                    proposal = domain::fail(domain::ErrorCode::conflict, text.value());
            }
            else if (const auto* failure = message.find("error"); failure != nullptr)
            {
                const auto text = failure->stringAt("message");
                proposal = domain::fail(domain::ErrorCode::conflict,
                                        text ? text.value() : tr("le copilote a échoué"));
            }
            juce::MessageManager::callAsync(
                [decided = std::move(decided), proposal = std::move(proposal), usage]
                { decided(proposal, usage); });
            return;
        }
    }

    // A phrase said of a sound: its words, or why there are none.
    if (const auto id = message.intAt("id"); id)
    {
        std::function<void(WordsRead)> answered;
        {
            const std::lock_guard<std::mutex> lock{mutex_};
            if (auto found = words_.find(id.value()); found != words_.end())
            {
                answered = std::move(found->second);
                words_.erase(found);
            }
        }
        if (answered)
        {
            WordsRead read;
            const auto strings = [](const Value* list)
            {
                std::vector<std::string> out;
                if (const auto* items = list != nullptr ? list->asArray() : nullptr; items != nullptr)
                    for (const auto& item : *items)
                        if (const auto text = item.asString(); text)
                            out.push_back(text.value());
                return out;
            };
            if (const auto* result = message.find("result"); result != nullptr && !result->isNull())
            {
                if (const auto failed = result->boolAt("failed"); failed && failed.value())
                {
                    const auto text = result->stringAt("message");
                    read.failure = text ? text.value() : tr("le modèle n'a pas lu la phrase");
                }
                read.words = strings(result->find("words"));
                read.refused = strings(result->find("refused"));
                if (const auto* usage = result->find("usage"); usage != nullptr)
                {
                    const auto in = usage->intAt("inputTokens");
                    const auto out = usage->intAt("outputTokens");
                    juce::Logger::writeToLog("remplacer : " + juce::String(in ? in.value() : 0) +
                                             " jetons en entree, " + juce::String(out ? out.value() : 0) +
                                             " en sortie");
                }
            }
            else
            {
                const auto* failure = message.find("error");
                const auto text = failure != nullptr ? failure->stringAt("message")
                                                     : domain::Result<std::string>{std::string{}};
                read.failure = text && !text.value().empty() ? text.value() : tr("le copilote a échoué");
            }
            juce::MessageManager::callAsync([answered = std::move(answered), read = std::move(read)]
                                            { answered(read); });
            return;
        }
    }

    // Otherwise, a request typed by the user: an answer is that request's
    // answer, and the next one may act again.
    {
        // The request the person stopped, or one before the request in flight: already said, its answer is
        // not shown (its cost is counted above), and nothing of it is carried to the next answer.
        const std::lock_guard<std::mutex> lock{mutex_};
        if (const auto id = message.intAt("id"); id && (id.value() != asking_ || id.value() == stopped_))
        {
            if (id.value() == stopped_)
            {
                applied_.clear();
                unplayed_.clear();
                appliedGroup_.clear();
                read_.clear();
            }
            return;
        }
    }
    guiding_ = false;

    // A breakdown of the process and a request that failed end the same way: what a group applied before
    // is still said (the failure used to drop it without waiting for it).
    const auto* failure = message.find("error");
    const bool broken = failure != nullptr && !failure->isNull();
    const auto* result = broken ? nullptr : message.find("result");
    if (!broken && result == nullptr)
        return;
    if (broken)
    {
        const auto text = failure->stringAt("message");
        addLine(Line::From::failure, text ? text.value() : tr("Le copilote a échoué."));
    }
    else
    {
        const auto text = result->stringAt("text");
        addLine(Line::From::copilot, text ? text.value() : std::string{});
    }
    std::vector<std::string> applied;
    std::string unplayed;
    std::string group;
    std::string read;
    {
        std::unique_lock<std::mutex> lock{mutex_};
        // A group still being applied is said with this answer, not lost under it.
        static_cast<void>(
            executed_.wait_for(lock, std::chrono::seconds(5), [this] { return executing_ == 0; }));
        applied = std::exchange(applied_, {});
        unplayed = std::exchange(unplayed_, {});
        group = std::exchange(appliedGroup_, {});
        read = std::exchange(read_, {});
    }
    // What the model read, in the DAW's words: its sentence is never the last word on a number.
    if (!read.empty())
        addLine(Line::From::daw, tr("Lu : {1}.", read));

    if (result != nullptr)
        if (const auto cost = result->find("usage"); cost != nullptr && !cost->isNull())
            juce::Logger::writeToLog("copilot: " + juce::String{domain::json::write(*cost)});

    // Under the copilot's sentence, the DAW's own: what the group
    // applied, then what was refused or is not played. A request that failed
    // and applied nothing: its sentence says why, the DAW says what it means.
    // A group applied just before the failure is still said as done.
    const auto failedAnswer = result != nullptr ? result->boolAt("failed") : domain::Result<bool>{false};
    const bool failed = broken || (failedAnswer && failedAnswer.value());
    {
        const std::lock_guard<std::mutex> lock{mutex_};
        lastFailed_ = failed && applied.empty();
    }
    if (failed && applied.empty())
    {
        addLine(Line::From::daw, tr("Rien n'a été changé dans le projet."));
        setStatus(Status::ready, readyNote());
        return;
    }
    std::string done;
    for (const auto& phrase : applied)
        done += tr(done.empty() ? "Fait : {1}" : " ; {1}", phrase);
    addLine(Line::From::daw,
            done.empty() ? tr("Rien n'a été changé dans le projet.") : done + ".",
            done.empty() ? std::string{} : group);

    std::string notDone = unplayed;
    if (const auto* refused = result != nullptr ? result->find("refused") : nullptr;
        refused != nullptr && refused->isArray())
        for (const auto& item : *refused->asArray())
            if (const auto said = item.asString(); said)
                notDone += tr(notDone.empty() ? "Refusé : {1}" : " Refusé : {1}", said.value());
    if (!notDone.empty())
        addLine(Line::From::daw, tr("Pas fait : {1}", notDone));
    if (const auto out = result != nullptr ? result->boolAt("outOfTurns") : domain::Result<bool>{false};
        out && out.value())
        addLine(Line::From::daw,
                tr("Le copilote s'est arrêté au bout de ses tours : il n'a peut-être pas fini. Ce qui est "
                   "écrit ci-dessus est ce qui a été fait."));
    if (result != nullptr)
    {
        // What this request cost: nothing said for a model
        // without a price (a check's table).
        const auto simple = result->boolAt("simple");
        const auto dollars = result->doubleAt("costUsd");
        if (simple && simple.value())
            addLine(Line::From::daw, tr("Cette demande : gratuite, faite sans le modèle."));
        else if (dollars && dollars.value() > 0.0)
            addLine(Line::From::daw, tr("Cette demande : {1}.", priceOf(dollars.value())));
    }

    setStatus(Status::ready, readyNote());
}

void CopilotBridge::send(const Value& message)
{
    const std::lock_guard<std::mutex> lock{writeMutex_};
    if (connection_ == nullptr || !connection_->isConnected())
        return;

    auto text = domain::json::write(message);
    text.push_back('\n');
    static_cast<void>(connection_->write(text.data(), static_cast<int>(text.size())));
}

// ---------------------------------------------------------------------------
// The message thread
// ---------------------------------------------------------------------------

void CopilotBridge::handleAsyncUpdate()
{
    if (queueHeld_.load())
    {
        juce::Logger::writeToLog("copilot: queue held (test)");
        return;
    }
    if (queue_ != nullptr)
        static_cast<void>(queue_->drain(wiring_.bus, wiring_.registry));
}

void CopilotBridge::timerCallback()
{
    if (process_ == nullptr)
        return;

    if (process_->isRunning())
    {
        // Still not connected: said once. If it connects after all, it becomes ready as usual.
        if (status() == Status::starting &&
            juce::Time::getMillisecondCounterHiRes() - startedAtMs_ > startTimeoutMs)
            setStatus(Status::failed,
                      tr("Le copilote met plus d'une minute à démarrer. Attends encore, ou relance-le ; tout "
                         "le reste de Proof Studio marche sans lui."));
        return;
    }

    // The process died. The DAW goes on, and says so: a copilot that vanishes
    // silently is worse than one that is missing.
    const auto exitCode = process_->getExitCode();
    process_.reset();
    stopTimer();

    setStatus(Status::stopped,
              tr("Le copilote s'est arrêté (code {1}). Le projet est intact, l'édition continue.", exitCode));
}

domain::Result<Value> CopilotBridge::onMessageThread(std::function<domain::Result<Value>()> job)
{
    if (juce::MessageManager::getInstance()->isThisTheMessageThread())
        return job();

    // The task stays in the message queue after the wait runs out:
    // it ran later, a mix started after the copilot was told
    // it had not. Whoever moves first wins: the task from waiting to running,
    // or the caller from waiting to abandoned; a task already running is
    // waited for to its end, so nothing it captured dies under it.
    enum : int
    {
        waiting,
        running,
        abandoned
    };
    auto stage = std::make_shared<std::atomic<int>>(waiting);
    auto promise = std::make_shared<std::promise<domain::Result<Value>>>();
    auto future = promise->get_future();

    juce::MessageManager::callAsync(
        [stage, promise, job = std::move(job)]() mutable
        {
            auto expected = static_cast<int>(waiting);
            if (stage->compare_exchange_strong(expected, running))
                promise->set_value(job());
        });

    if (future.wait_for(std::chrono::milliseconds{messageThreadTimeoutMs}) != std::future_status::ready)
    {
        auto expected = static_cast<int>(waiting);
        if (stage->compare_exchange_strong(expected, abandoned))
            return domain::fail(domain::ErrorCode::conflict, "the application did not answer in time");
    }

    return future.get();
}

domain::Result<Value> CopilotBridge::readState() const
{
    return domain::copilot::summarise(wiring_.state, machinePlugins());
}

domain::copilot::MachinePlugins CopilotBridge::machinePlugins() const
{
    domain::copilot::MachinePlugins plugins{};
    if (wiring_.installedPlugins)
        plugins.available = wiring_.installedPlugins();

    return plugins;
}

// ---------------------------------------------------------------------------
// What the panel reads
// ---------------------------------------------------------------------------

CopilotBridge::Status CopilotBridge::status() const
{
    const std::lock_guard<std::mutex> lock{mutex_};
    return status_;
}

std::string CopilotBridge::statusMessage() const
{
    const std::lock_guard<std::mutex> lock{mutex_};
    return statusMessage_;
}

std::vector<CopilotBridge::Line> CopilotBridge::transcript() const
{
    // Written under the lock from the socket thread, so read as a copy taken
    // under it. A reference was not safe: an answer
    // appended while the panel painted reallocated the vector under it, and
    // the panel drew past the layouts it had made (--verify crashed in
    // CopilotPanel::paint).
    const std::lock_guard<std::mutex> lock{mutex_};
    return transcript_;
}

bool CopilotBridge::guideWaits() const
{
    return wiring_.guideWaits && wiring_.guideWaits();
}

void CopilotBridge::ask(std::string_view request)
{
    if (request.empty())
        return;

    // « Ai-je le droit ? », asked here and nowhere else for the copilot.
    if (!domain::rights::allows(domain::rights::Feature::copilot))
    {
        addLine(Line::From::failure, domain::rights::refusal(domain::rights::Feature::copilot));
        return;
    }

    // « reprends », a guide stopped by Échap waiting: taken up here, with or without a key.
    // Nothing stopped: the word goes to the copilot, as any other.
    if (ui::guide::asksToResume(request) && wiring_.resumeGuide && wiring_.resumeGuide())
    {
        addLine(Line::From::user, std::string{request});
        addLine(Line::From::daw, tr("Je reprends où tu en étais."));
        return;
    }

    // « Fais-moi une batterie », with or without a key: the model made a mute line of it,
    // the generator writes kick, snare and hat on their sounds. A sentence that asks for more goes on.
    if (domain::beat::asksForDrums(request) && wiring_.makeDrums)
    {
        addLine(Line::From::user, std::string{request});
        const auto outcome = wiring_.makeDrums();
        const auto made = outcome.boolAt("made");
        addLine(made.ok() && made.value() ? Line::From::daw : Line::From::failure,
                outcome.stringAt("said").value());
        return;
    }

    // Not connected, or connected to a process that died since (its
    // socket can outlive it for a moment).
    if (!connected_ || status() == Status::stopped || status() == Status::failed)
    {
        // Without a key there is no process: the request and where the
        // key goes, as the copilot itself answered before.
        // « Montre-moi » without the copilot, no key or a copilot that died: F1's words, a
        // route written by hand.
        if (ui::guide::asksToBeShown(request) && wiring_.guideFromWords)
        {
            addLine(Line::From::user, std::string{request});
            if (!wiring_.guideFromWords(std::string{request}))
                addLine(
                    Line::From::daw,
                    tr("Sans le copilote, je ne cherche que dans F1, et je n'y trouve rien de tel. Fichier "
                       "> Clé "
                       "d'API... pour le copilote."));
            return;
        }
        // « Fais-moi un beat… » without the copilot: Proof's rules read the sentence.
        if (domain::beat::asksForBeat(request) && wiring_.makeBeat)
        {
            addLine(Line::From::user, std::string{request});
            const auto outcome = wiring_.makeBeat(Value::object({{"sentence", Value{std::string{request}}}}));
            const auto made = outcome.boolAt("made");
            addLine(made.ok() && made.value() ? Line::From::daw : Line::From::failure,
                    outcome.stringAt("said").value());
            return;
        }
        if (!readyNote().empty())
        {
            addLine(Line::From::user, std::string{request});
            addLine(Line::From::failure,
                    tr("Aucune clé d'API : Fichier > Clé d'API... dans Proof Studio. Sans clé, pilote Proof "
                       "depuis "
                       "Claude ou une autre IA : Fichier > Brancher une IA... Tout le reste marche "
                       "sans."));
            return;
        }
        addLine(Line::From::failure,
                tr("Le copilote n'est pas là. Relance-le pour lui parler ; le projet ne bouge pas."));
        return;
    }

    addLine(Line::From::user, std::string{request});
    setStatus(Status::working, tr("Le copilote réfléchit..."));
    guiding_ = false; // a copilot that died after showing never answered: this request may act

    const auto id = nextRequestId_++;
    {
        const std::lock_guard<std::mutex> lock{mutex_};
        lastRequest_ = std::string{request};
        lastFailed_ = false;
        asking_ = id;
        stopped_ = 0;
    }
    send(Value::object({{"jsonrpc", Value{std::string{"2.0"}}},
                        {"id", Value{id}},
                        {"method", Value{std::string{"copilot.ask"}}},
                        {"params", Value::object({{"request", Value{std::string{request}}}})}}));
}

void CopilotBridge::stopRequest()
{
    {
        const std::lock_guard<std::mutex> lock{mutex_};
        // A group being applied, or already applied, is let through: its answer says what it did.
        if (status_ != Status::working || executing_ > 0 || !applied_.empty())
            return;
        stopped_ = asking_;
        lastFailed_ = true;
    }
    send(Value::object({{"jsonrpc", Value{std::string{"2.0"}}},
                        {"method", Value{std::string{"copilot.stop"}}},
                        {"params", Value::object({})}}));
    addLine(Line::From::daw, tr("Arrêté à ta demande. Rien n'a été changé dans le projet."));
    setStatus(Status::ready, readyNote());
}

bool CopilotBridge::canRetry() const
{
    const std::lock_guard<std::mutex> lock{mutex_};
    return lastFailed_ && !lastRequest_.empty() && status_ == Status::ready;
}

void CopilotBridge::retry()
{
    std::string again;
    {
        const std::lock_guard<std::mutex> lock{mutex_};
        again = lastRequest_;
    }
    if (canRetry())
        ask(again);
}

std::optional<double> CopilotBridge::monthSpent() const
{
    return wiring_.month ? wiring_.month() : std::nullopt;
}

bool CopilotBridge::stoppedInFlight() const
{
    const std::lock_guard<std::mutex> lock{mutex_};
    return stopped_ != 0 && stopped_ == asking_;
}

void CopilotBridge::decideMix(const Value& brief,
                              const Value& previous,
                              const Value& refusals,
                              Decided decided)
{
    if (!connected_)
    {
        if (decided)
            decided(domain::fail(domain::ErrorCode::conflict, tr("le copilote n'est pas là")), Value{});
        return;
    }

    const auto id = nextRequestId_++;
    {
        const std::lock_guard<std::mutex> lock{mutex_};
        mixes_[id] = std::move(decided);
    }

    Value::Object params{{"brief", brief}};
    if (!previous.isNull())
        params.emplace_back("previous", previous);
    if (!refusals.isNull())
        params.emplace_back("refusals", refusals);
    send(Value::object({{"jsonrpc", Value{std::string{"2.0"}}},
                        {"id", Value{id}},
                        {"method", Value{std::string{"mix.decide"}}},
                        {"params", Value::object(std::move(params))}}));
}

bool CopilotBridge::hasRemarked() const
{
    const std::lock_guard<std::mutex> lock{mutex_};
    return remarked_;
}

void CopilotBridge::forgetRemark()
{
    const std::lock_guard<std::mutex> lock{mutex_};
    remarkAnswered_ = {};
}

std::optional<bool> CopilotBridge::offerRemark(RemarkAnswered answered)
{
    // A real model only: a check's table has no remark to give, and its silence would read as one.
    if (!connected_ || status() != Status::ready || table_ != juce::File{} || !keyed() ||
        !domain::rights::allows(domain::rights::Feature::copilot))
        return std::nullopt;
    const auto sound = wiring_.songSound ? wiring_.songSound() : std::nullopt;
    const auto reading =
        domain::copilot::readSong(wiring_.state,
                                  wiring_.unkept ? wiring_.unkept() : std::vector<domain::TrackId>{},
                                  sound ? &*sound : nullptr);
    auto found = domain::copilot::remarksOf(reading);
    if (found.empty())
    {
        if (answered)
            answered({}, 0.0, false);
        return false;
    }
    Value::Array findings;
    for (const auto& remark : found)
        findings.emplace_back(Value::object({{"id", Value{remark.id}}, {"phrase", Value{remark.sentence}}}));
    const auto id = nextRequestId_++;
    {
        const std::lock_guard<std::mutex> lock{mutex_};
        if (remarking_ != 0)
            return std::nullopt;
        remarking_ = id;
        remarkAnswered_ = std::move(answered);
        findings_ = std::move(found);
    }
    send(Value::object({{"jsonrpc", Value{std::string{"2.0"}}},
                        {"id", Value{id}},
                        {"method", Value{std::string{"song.remark"}}},
                        {"params",
                         Value::object({{"reading", reading.toValue()},
                                        {"findings", Value::array(std::move(findings))}})}}));
    return true;
}

bool CopilotBridge::readWords(const std::string& phrase, std::function<void(WordsRead)> answered)
{
    if (!connected_)
        return false;
    const auto id = nextRequestId_++;
    {
        const std::lock_guard<std::mutex> lock{mutex_};
        words_[id] = std::move(answered);
    }
    send(Value::object({{"jsonrpc", Value{std::string{"2.0"}}},
                        {"id", Value{id}},
                        {"method", Value{std::string{"sound.words"}}},
                        {"params", Value::object({{"phrase", Value{phrase}}})}}));
    return true;
}

void CopilotBridge::setStatus(Status status, std::string message)
{
    // The log, as well as the panel. A copilot that never appears is diagnosed
    // from the log file, and the panel is gone by the time anyone asks.
    if (!message.empty())
        juce::Logger::writeToLog("copilot: " +
                                 juce::String::fromUTF8(message.data(), static_cast<int>(message.size())));

    {
        const std::lock_guard<std::mutex> lock{mutex_};
        status_ = status;
        statusMessage_ = std::move(message);
    }

    sendChangeMessage();
}

void CopilotBridge::addLine(Line::From from, std::string text, std::string group)
{
    {
        const std::lock_guard<std::mutex> lock{mutex_};
        transcript_.push_back(Line{from, std::move(text), {}, 0, std::move(group)});
    }

    sendChangeMessage();
}

void CopilotBridge::tellSteps(std::string lead, std::vector<std::string> steps)
{
    {
        const std::lock_guard<std::mutex> lock{mutex_};
        transcript_.push_back(Line{Line::From::guide, std::move(lead), std::move(steps)});
    }
    sendChangeMessage();
}

void CopilotBridge::reach(std::size_t step)
{
    {
        const std::lock_guard<std::mutex> lock{mutex_};
        const auto last = std::find_if(transcript_.rbegin(),
                                       transcript_.rend(),
                                       [](const Line& line) { return line.from == Line::From::guide; });
        if (last == transcript_.rend() || last->reached == step)
            return;
        last->reached = step;
    }
    sendChangeMessage();
}

} // namespace daw::app
