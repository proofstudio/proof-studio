// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "CopilotBridge.h"

#include <juce_events/juce_events.h>

#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace juce
{
class StreamingSocket;
class ThreadPool;
} // namespace juce

namespace daw::app
{

// Proof driven by Claude, without a key: the second door
// of the bridge, open with or without a key.
//
// The MCP server (`daw-services mcp`) is started by the Claude app, not by Proof: it finds this door by a
// file, `mcp.json`, which says the port and a token of 128 bits, new at each launch, removed when Proof
// closes. Its first line says the token, or the connection is closed. Then it asks the bridge's own methods,
// as Asker::claude: it reads, checks, applies one group per request, and never receives a key.
//
// Threads: the door listens on its own thread; each connection is read on a thread of its own; each request
// is answered on a worker. A group Claude applies goes to the door's queue, drained on the message thread.
class McpDoor final : private juce::Thread, private juce::AsyncUpdater
{
public:
    McpDoor(CopilotBridge& bridge, domain::CommandBus& bus, const domain::CommandRegistry& registry);
    ~McpDoor() override;

    McpDoor(const McpDoor&) = delete;
    McpDoor& operator=(const McpDoor&) = delete;
    McpDoor(McpDoor&&) = delete;
    McpDoor& operator=(McpDoor&&) = delete;

    // Listens on 127.0.0.1 and writes `file`. False when no port was free or the file could not be written.
    bool open(juce::File file);
    // Closes every connection, answers whoever waits, removes the file if it is still this door's.
    void close();

    // The mark of this Proof's terminal: an AI started there says it in its hello (daw_services/mcp), which
    // tells it from one started anywhere else. New at each launch of Proof, no secret.
    [[nodiscard]] const std::string& terminalMark() const noexcept { return terminalMark_; }
    // The name of the AI connected from the terminal (« Claude »), empty when there is none.
    [[nodiscard]] std::string terminalClient() const;
    // Told, on the message thread, when a client came or went.
    std::function<void()> onClients;

    // The file written by open(), empty once closed.
    [[nodiscard]] juce::File file() const { return token_.empty() ? juce::File{} : file_; }

    // The file the MCP server reads: %LOCALAPPDATA%\DAW IA\mcp.json.
    [[nodiscard]] static juce::File defaultFile();

private:
    struct Connection;

    void run() override;
    void handleAsyncUpdate() override;
    void serve(const std::shared_ptr<Connection>& connection);
    [[nodiscard]] bool greeted(Connection& connection, std::string& incoming) const;

    CopilotBridge& bridge_;
    domain::CommandBus& bus_;
    const domain::CommandRegistry& registry_;

    // Shared with the jobs: one still running after close() keeps what it uses alive.
    std::shared_ptr<domain::CommandQueue> queue_;
    std::unique_ptr<juce::StreamingSocket> listener_;
    std::unique_ptr<juce::ThreadPool> workers_;
    std::string token_;
    const std::string terminalMark_;
    juce::File file_;

    mutable std::mutex mutex_;
    std::vector<std::shared_ptr<Connection>> connections_;
};

} // namespace daw::app
