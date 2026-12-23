// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "daw/ui/model/TerminalScreen.h"

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace daw::ui
{

// The shell behind the « Terminal » page, as the page is allowed to see it: a screen to draw,
// a size to give, the keys that go to it through the screen. The process, ConPTY and their threads stop at
// the application. It outlives the page: a page closed or a workspace changed leaves the shell running.
class TerminalHost
{
public:
    TerminalHost() = default;
    virtual ~TerminalHost() = default;
    TerminalHost(const TerminalHost&) = delete;
    TerminalHost& operator=(const TerminalHost&) = delete;
    TerminalHost(TerminalHost&&) = delete;
    TerminalHost& operator=(TerminalHost&&) = delete;

    // Starts the shell at this size when none runs, with the AI chosen in it: at a click, F4 or a card, and
    // on Entrée after it stopped. False when it could not start: `assistant()` says what is missing, or
    // `failure()` why, in words.
    virtual bool open(int rows, int columns) = 0;
    [[nodiscard]] virtual bool running() const = 0;
    [[nodiscard]] virtual std::string failure() const = 0;

    // Null before the first open. Its keys go to the shell; what the shell writes is fed in on the message
    // thread.
    [[nodiscard]] virtual TerminalScreen* screen() = 0;
    virtual void resize(int rows, int columns) = 0;

    // The line over an empty terminal stays until the first key.
    [[nodiscard]] virtual bool typed() const = 0;
    virtual void markTyped() = 0;

    // The AI of the terminal.
    enum class Assistant : std::uint8_t
    {
        none,       // PowerShell alone, by choice
        noServices, // Proof's own services not found: no AI could see the project
        missing,    // the AI chosen is not on this machine
        ready,      // there, nothing started yet
        starting,   // started, not at Proof's door yet: a folder to trust, an account to sign in
        plugged,    // at the door: it sees the project
        ended,      // it was plugged and left; the shell goes on
        own         // the person's own line: Proof knows nothing of it
    };
    struct Choice
    {
        std::string id;
        std::string name;
        std::string limits; // what it may do besides Proof's tools
        std::string page;   // where its maker gives it
        bool found{false};
        bool chosen{false};
    };
    [[nodiscard]] virtual Assistant assistant() const = 0;
    // « Claude Code »; « ton IA » for the person's own line; empty for PowerShell alone.
    [[nodiscard]] virtual std::string assistantName() const = 0;
    // The AIs Proof knows, looked for again on the machine.
    [[nodiscard]] virtual std::vector<Choice> choices() = 0;
    // The person's own line, empty when they gave none.
    [[nodiscard]] virtual std::string ownCommand() const = 0;
    // An AI, `terminal::ownCommand` with its line, or `terminal::shellOnly`: kept on the machine. What runs
    // is ended; the next open() starts the choice.
    virtual void choose(const std::string& id, const std::string& command) = 0;
    // Ends what runs, for another start.
    virtual void end() = 0;

    // A phrase for the AI's field, which the person sends themselves with Entrée: laid there when
    // the AI is plugged, else kept until it is. False when no AI can receive it.
    virtual bool lay(const std::string& phrase) = 0;
    [[nodiscard]] virtual bool phraseWaits() const = 0;

    // Told, on the message thread, when the screen changed or the shell stopped. {} to stop being told.
    virtual void listen(std::function<void()> changed) = 0;
};

} // namespace daw::ui
