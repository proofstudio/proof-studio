// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "daw/ui/model/TerminalHost.h"

#include <juce_data_structures/juce_data_structures.h>
#include <juce_events/juce_events.h>

#include <cstdint>
#include <functional>
#include <memory>
#include <string>

namespace daw::app
{

// The shell of the « Terminal » page: PowerShell in the
// person's folder, on a Windows pseudo-console (ConPTY), read by libvterm into the page's screen.
//
// The shell starts the person's AI (daw/ui/model/
// Assistants.h) by a launcher of the terminal's folder, visible, on the person's account; once it leaves, the
// shell goes on. Proof writes to it the person's keys, the terminal's replies, and a phrase laid in the AI's
// field, never sent; it reads nothing of what it shows (no journal, no report, no project). It knows the AI
// is plugged by the MCP door alone, and that a field waits by the mode of the terminal.
// The shell inherits Proof's environment, from which the API key, the RunPod key and the copilot's token are
// gone; they are taken out of the shell's block again here.
//
// Threads: one reads the shell, one writes to it, one waits for its end and closes the pseudo-console (on
// Windows 10 the close waits until the output is drained, so never on the message thread). The message thread
// only feeds the screen, a bounded share at a time, and is never made to wait. A shell given up (Proof
// closing, a new one started) is let go: its threads end on their own.
class TerminalSession final : public ui::TerminalHost, private juce::AsyncUpdater
{
public:
    struct Wiring
    {
        // False: a verification that is not one of the terminal's starts no shell.
        bool allowed{false};
        // The machine's settings: terminal.ia, terminal.commande.
        std::function<juce::PropertiesFile*()> settings;
        // The Python that runs the MCP server; a file that is not there: no AI could see the project.
        juce::File python;
        // The AI of this terminal at the door (McpDoor::terminalClient), empty when there is none.
        std::function<std::string()> client;
        // The environment read to find an AI's program; a verification gives its own.
        std::function<std::string(const std::string&)> variable;
    };
    explicit TerminalSession(Wiring wiring);
    ~TerminalSession() override;
    TerminalSession(const TerminalSession&) = delete;
    TerminalSession& operator=(const TerminalSession&) = delete;
    TerminalSession(TerminalSession&&) = delete;
    TerminalSession& operator=(TerminalSession&&) = delete;

    bool open(int rows, int columns) override;
    [[nodiscard]] bool running() const override;
    [[nodiscard]] std::string failure() const override { return failure_; }
    [[nodiscard]] ui::TerminalScreen* screen() override { return screen_.get(); }
    void resize(int rows, int columns) override;
    [[nodiscard]] bool typed() const override { return typed_; }
    void markTyped() override { typed_ = true; }
    void listen(std::function<void()> changed) override { changed_ = std::move(changed); }

    [[nodiscard]] Assistant assistant() const override;
    [[nodiscard]] std::string assistantName() const override;
    [[nodiscard]] std::vector<Choice> choices() override;
    [[nodiscard]] std::string ownCommand() const override;
    void choose(const std::string& id, const std::string& command) override;
    void end() override;
    bool lay(const std::string& phrase) override;
    [[nodiscard]] bool phraseWaits() const override { return !waiting_.empty(); }

    // The door's file and the mark of this terminal, for the launchers; before the first open().
    void setDoor(std::string file, std::string mark)
    {
        doorFile_ = std::move(file);
        mark_ = std::move(mark);
    }
    // A client came to the door, or left it.
    void clientsChanged();

    // The folder the next shell starts in: Proof's, with CLAUDE.md and .mcp.json. The person's
    // own folder while it is not there.
    void setFolder(juce::File folder) { folder_ = std::move(folder); }

    // The shell's process, for --verify-terminal; zero when none was started.
    [[nodiscard]] std::uint32_t processId() const;

    // What the screen is fed at most per turn of the message thread.
    static constexpr std::size_t feedShare = 128 * 1024;

private:
    struct Pty;

    void handleAsyncUpdate() override;
    void letGo();
    [[nodiscard]] std::string chosen() const;
    void look();
    void layWaiting();

    const Wiring wiring_;
    std::string program_; // of the AI chosen, found by look(); empty when it is not there
    std::string started_; // the choice the shell was started with
    bool wasPlugged_{false};
    std::string waiting_; // a phrase laid once the AI is there
    std::string doorFile_;
    std::string mark_;
    juce::File folder_;
    std::shared_ptr<Pty> pty_;
    std::unique_ptr<ui::TerminalScreen> screen_;
    std::function<void()> changed_;
    std::string failure_;
    bool typed_{false};
};

} // namespace daw::app
