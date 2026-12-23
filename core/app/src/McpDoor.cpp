// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "McpDoor.h"

#include "daw/domain/Tr.h"
#include "daw/domain/serialization/Json.h"

#include <juce_core/juce_core.h>

#include <array>
#include <atomic>
#include <map>
#include <memory>
#include <random>
#include <utility>

#if JUCE_WINDOWS
#include <windows.h>
#endif

namespace daw::app
{
namespace
{

using domain::Value;

// How long a connection has to say who it is, as the copilot's.
constexpr int helloTimeoutMs = 10000;
constexpr int readTimeoutMs = 500;
// The clients that may be connected at once. One elsewhere on the machine takes its place at its first tool
// only; the terminal's own, as soon as it starts, must still find one.
constexpr std::size_t mostConnections = 16;
// A request line past this is not Claude's: the connection is closed.
constexpr std::size_t mostLineBytes = 1u << 20u;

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

std::int64_t processId()
{
#if JUCE_WINDOWS
    return static_cast<std::int64_t>(GetCurrentProcessId());
#else
    return 0;
#endif
}

} // namespace

struct McpDoor::Connection
{
    std::unique_ptr<juce::StreamingSocket> socket;
    std::mutex writing;
    std::thread reader;
    std::atomic<bool> done{false};
    // Who it is, once greeted, under the door's mutex.
    std::string client;
    std::string terminal;
    bool here{false};
    // Requests still answered on a worker: the connection is let go only after the last one.
    std::atomic<int> busy{0};

    void send(const Value& message)
    {
        const std::lock_guard<std::mutex> lock{writing};
        if (socket == nullptr || !socket->isConnected())
            return;
        auto text = domain::json::write(message);
        text.push_back('\n');
        static_cast<void>(socket->write(text.data(), static_cast<int>(text.size())));
    }
};

McpDoor::McpDoor(CopilotBridge& bridge, domain::CommandBus& bus, const domain::CommandRegistry& registry)
    : juce::Thread{"mcp door"}
    , bridge_{bridge}
    , bus_{bus}
    , registry_{registry}
    , workers_{std::make_unique<juce::ThreadPool>(2)}
    , terminalMark_{newToken()}
{
}

McpDoor::~McpDoor()
{
    close();
}

juce::File McpDoor::defaultFile()
{
    return juce::File::getSpecialLocation(juce::File::windowsLocalAppData)
        .getChildFile("DAW IA")
        .getChildFile("mcp.json");
}

bool McpDoor::open(juce::File file)
{
    close();

    listener_ = std::make_unique<juce::StreamingSocket>();
    const auto port = listener_->createListener(0, "127.0.0.1") ? listener_->getBoundPort() : 0;
    if (port <= 0)
    {
        listener_.reset();
        juce::Logger::writeToLog("mcp: no local port");
        return false;
    }

    token_ = newToken();
    file_ = std::move(file);
    const auto written =
        file_.getParentDirectory().createDirectory().wasOk() &&
        file_.replaceWithText(
            juce::String{domain::json::write(Value::object({{"port", Value{static_cast<std::int64_t>(port)}},
                                                            {"token", Value{token_}},
                                                            {"pid", Value{processId()}}}))});
    if (!written)
    {
        listener_.reset();
        juce::Logger::writeToLog("mcp: could not write " + file_.getFullPathName());
        return false;
    }

    queue_ = std::make_shared<domain::CommandQueue>();
    queue_->onSubmitted([this] { triggerAsyncUpdate(); });
    startThread();
    juce::Logger::writeToLog("mcp: door open on port " + juce::String{port});
    return true;
}

void McpDoor::close()
{
    signalThreadShouldExit();
    // Whoever waits for the queue is answered first: its worker could not end otherwise.
    if (queue_ != nullptr)
        queue_->close();
    if (listener_ != nullptr)
        listener_->close();
    stopThread(2000);

    // A request waiting for the person's answer to a removal is refused: its worker could not end otherwise.
    bridge_.refuseWaiting();

    std::vector<std::shared_ptr<Connection>> connections;
    {
        const std::lock_guard<std::mutex> lock{mutex_};
        connections.swap(connections_);
    }
    for (auto& connection : connections)
        if (connection->socket != nullptr)
            connection->socket->close();
    for (auto& connection : connections)
        if (connection->reader.joinable())
            connection->reader.join();
    workers_->removeAllJobs(true, 4000);

    // Removed only while it is still this door's: another Proof may have written its own since.
    if (file_ != juce::File{} && file_.existsAsFile() && !token_.empty() &&
        file_.loadFileAsString().contains(juce::String{token_}))
        static_cast<void>(file_.deleteFile());

    listener_.reset();
    queue_.reset();
    token_.clear();
}

void McpDoor::run()
{
    while (!threadShouldExit() && listener_ != nullptr)
    {
        auto* accepted = listener_->waitForNextConnection();
        if (accepted == nullptr)
            return;

        auto connection = std::make_shared<Connection>();
        connection->socket.reset(accepted);

        const std::lock_guard<std::mutex> lock{mutex_};
        // The connections whose reader ended are let go here, on the door's thread.
        for (auto it = connections_.begin(); it != connections_.end();)
        {
            if ((*it)->done.load() && (*it)->busy.load() == 0)
            {
                if ((*it)->reader.joinable())
                    (*it)->reader.join();
                it = connections_.erase(it);
            }
            else
                ++it;
        }
        if (connections_.size() >= mostConnections)
        {
            juce::Logger::writeToLog("mcp: too many connections, one closed");
            connection->socket->close();
            continue;
        }
        connection->reader = std::thread{[this, served = connection] { serve(served); }};
        connections_.push_back(std::move(connection));
    }
}

std::string McpDoor::terminalClient() const
{
    const std::lock_guard<std::mutex> lock{mutex_};
    for (const auto& connection : connections_)
        if (connection->here && connection->terminal == terminalMark_)
            return connection->client;
    return {};
}

bool McpDoor::greeted(Connection& connection, std::string& incoming) const
{
    auto& socket = *connection.socket;
    // One line, within helloTimeoutMs: {"method": "mcp.hello", "params": {"token": ...}}.
    std::array<char, 1024> buffer{};
    const auto deadline = juce::Time::getMillisecondCounter() + static_cast<juce::uint32>(helloTimeoutMs);
    while (incoming.find('\n') == std::string::npos && incoming.size() < 4096)
    {
        const auto now = juce::Time::getMillisecondCounter();
        if (now >= deadline)
            return false;
        const auto ready = socket.waitUntilReady(true, static_cast<int>(deadline - now));
        if (ready <= 0)
            return false;
        const auto read = socket.read(buffer.data(), static_cast<int>(buffer.size()), false);
        if (read <= 0)
            return false;
        incoming.append(buffer.data(), static_cast<std::size_t>(read));
    }
    const auto newline = incoming.find('\n');
    if (newline == std::string::npos)
        return false;
    const auto line = incoming.substr(0, newline);
    incoming.erase(0, newline + 1);

    const auto parsed = domain::json::read(line);
    if (!parsed)
        return false;
    const auto method = parsed.value().stringAt("method");
    const auto* params = parsed.value().find("params");
    if (!method || method.value() != "mcp.hello" || params == nullptr)
        return false;
    const auto token = params->stringAt("token");
    if (!token || token_.empty() || token.value() != token_)
        return false;
    const auto client = params->stringAt("client");
    const auto terminal = params->stringAt("terminal");
    const std::lock_guard<std::mutex> lock{mutex_};
    connection.client = client && !client.value().empty() ? client.value() : tr("L'IA");
    connection.terminal = terminal ? terminal.value() : std::string{};
    connection.here = true;
    return true;
}

void McpDoor::serve(const std::shared_ptr<Connection>& connection)
{
    // Raw bytes until a whole line: a character cut between two reads stays whole (review).
    std::string incoming;
    if (!greeted(*connection, incoming))
    {
        juce::Logger::writeToLog("mcp: a connection without the token, closed");
        connection->socket->close();
        connection->done = true;
        return;
    }
    juce::Logger::writeToLog("mcp: client connected");
    triggerAsyncUpdate();

    // The requests under way, by id: the client's rpc.cancel says it stopped waiting, and nothing of that
    // request is applied any more. Read and written by this thread alone.
    std::map<std::int64_t, std::weak_ptr<std::atomic<bool>>> waiting;
    std::array<char, 8192> buffer{};
    for (;;)
    {
        for (auto newline = incoming.find('\n'); newline != std::string::npos; newline = incoming.find('\n'))
        {
            const auto line = juce::String::fromUTF8(incoming.data(), static_cast<int>(newline)).trim();
            incoming.erase(0, newline + 1);
            auto parsed =
                line.isEmpty() ? domain::Result<Value>{Value{}} : domain::json::read(line.toStdString());
            if (!parsed || !parsed.value().contains("method"))
                continue; // the door answers; it asks nothing
            if (const auto method = parsed.value().stringAt("method");
                method && method.value() == "rpc.cancel")
            {
                const auto* params = parsed.value().find("params");
                if (const auto given = params != nullptr ? params->intAt("id") : parsed.value().intAt("id");
                    given && waiting.contains(given.value()))
                    if (const auto found = waiting[given.value()].lock(); found != nullptr)
                        found->store(true);
                continue;
            }
            auto abandoned = std::make_shared<std::atomic<bool>>(false);
            std::erase_if(waiting, [](const auto& one) { return one.second.expired(); });
            if (const auto id = parsed.value().intAt("id"); id)
                waiting[id.value()] = abandoned;
            ++connection->busy;
            // The job holds what it uses: one that outlives close() never reaches freed memory.
            workers_->addJob(
                [&bridge = bridge_,
                 queue = queue_,
                 connection,
                 message = std::move(parsed).value(),
                 abandoned = std::move(abandoned)]
                {
                    auto answered =
                        bridge.answer(message, abandoned, CopilotBridge::Asker::claude, queue.get());
                    if (!answered.isNull())
                        connection->send(answered);
                    --connection->busy;
                });
        }
        if (incoming.size() > mostLineBytes)
        {
            juce::Logger::writeToLog("mcp: a line too long, connection closed");
            break;
        }

        if (threadShouldExit() || !connection->socket->isConnected())
            break;
        const auto ready = connection->socket->waitUntilReady(true, readTimeoutMs);
        if (ready < 0)
            break;
        if (ready == 0)
            continue;
        const auto read = connection->socket->read(buffer.data(), static_cast<int>(buffer.size()), false);
        if (read <= 0)
            break;
        incoming.append(buffer.data(), static_cast<std::size_t>(read));
    }
    juce::Logger::writeToLog("mcp: client disconnected");
    {
        const std::lock_guard<std::mutex> lock{mutex_};
        connection->here = false;
    }
    connection->done = true;
    triggerAsyncUpdate();
}

void McpDoor::handleAsyncUpdate()
{
    if (queue_ != nullptr)
        static_cast<void>(queue_->drain(bus_, registry_));
    if (onClients)
        onClients();
}

} // namespace daw::app
