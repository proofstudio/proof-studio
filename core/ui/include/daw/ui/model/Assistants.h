// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace daw::ui::terminal
{

// The AIs Proof knows how to start in its terminal:
// one row each, nothing about one of them anywhere else. An AI is the person's own program, installed and
// signed in by them: Proof starts it as they would, gives it the MCP server `proof` for that launch only, and
// writes nothing into its configuration. It never installs one: it opens the maker's page.
//
// What each row says of an AI's options was read in its maker's documentation; only
// Claude Code was tried for real on this machine.
struct Assistant
{
    std::string id;   // the machine's setting `terminal.ia`
    std::string name; // on screen
    // The program: its file names, looked for in `places` then on PATH.
    std::vector<std::string> programs;
    std::vector<std::string> places; // its installers' folders, « %NAME% » for a variable
    std::string page;                // the maker's own page to install it
    // The file of the terminal's folder that starts it, and its text: ASCII, the paths taken from the
    // variables Proof gives the shell.
    std::string launcher;
    std::string script;
    std::string limits; // what it may do besides Proof's tools, said to the person
    // Tried with a fake AI only, never with the maker's own: its line says
    // so.
    bool experimental{false};
};

[[nodiscard]] const std::vector<Assistant>& assistants();
[[nodiscard]] const Assistant* assistant(std::string_view id);
// Its line in the terminal's menu: « Codex · expérimental · pas installé ».
[[nodiscard]] std::string menuLine(const Assistant& assistant, bool found);

// The two other values of the setting: a line of the person's, and PowerShell alone.
inline constexpr std::string_view ownCommand = "commande";
inline constexpr std::string_view shellOnly = "powershell";
[[nodiscard]] std::string_view ownCommandLimits();

// The variables a launcher reads, in the shell's environment.
inline constexpr std::string_view programVariable = "DAW_IA_PROGRAMME";
inline constexpr std::string_view pythonVariable = "DAW_IA_PYTHON";
inline constexpr std::string_view launcherVariable = "DAW_IA_LANCEUR";
inline constexpr std::string_view commandVariable = "DAW_IA_COMMANDE";
inline constexpr std::string_view doorVariable = "DAW_IA_MCP_FICHIER";
inline constexpr std::string_view terminalVariable = "DAW_IA_TERMINAL";

// The program of an AI on this machine, empty when it is not there. `variable` reads the environment. Only
// whole paths: never a program left in Proof's folder or the current one, nor an alias of the Microsoft Store
// (the desktop applications take the same names).
[[nodiscard]] std::string programOf(const Assistant& assistant,
                                    const std::function<std::string(const std::string&)>& variable);

// A phrase as it is laid in the AI's field: one line, no control character (none may end it, nor leave the
// paste), none that does not show (the person reads all they send), a space after it so that a second one
// does not stick to it. Empty for an empty phrase.
[[nodiscard]] std::string fieldPhrase(std::string_view phrase);

// « Demander à ton IA », in the window of Ctrl+G: the words, after the place they are for, in the terms of
// the project's state that the AI reads. A range of a channel's row in a pattern: bars when it holds whole
// ones, else beats counted from 0, as the door's tools count them. A name of the project, which may come from
// someone else, is cut short and cannot close its quotes.
[[nodiscard]] std::string rangePhrase(std::string_view words,
                                      std::string_view channel,
                                      std::string_view pattern,
                                      double fromBeats,
                                      double toBeats,
                                      double beatsPerBar);
// Lines of the canvas, over whole bars of the song.
[[nodiscard]] std::string linesPhrase(std::string_view words,
                                      const std::vector<std::string>& lines,
                                      double fromBeats,
                                      double toBeats,
                                      double beatsPerBar);

} // namespace daw::ui::terminal
