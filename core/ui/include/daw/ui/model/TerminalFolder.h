// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include <string>
#include <vector>

namespace daw::ui::terminal
{

// The folder the terminal of the Proof panel starts in:
// one for the machine, kept by Proof. Claude Code reads CLAUDE.md there, Codex and the others AGENTS.md; the
// MCP server `proof` is in .mcp.json, and a launcher per AI (Assistants.h) starts it with that server.
// Proof's own files, in Proof's own folder: nothing in the configuration of any AI.
struct FolderFile
{
    std::string name;
    std::string text;
};

// The words that tell Claude it is in Proof: no project named, since they are read once, at Claude's start;
// the project open is what `lire_projet` answers.
[[nodiscard]] const std::string& instructions();

// CLAUDE.md, AGENTS.md (the same words) and, with services, .mcp.json: the MCP server `proof`, the Python of
// the services folder given running `-m daw_services mcp`, told the door's file this Proof wrote and the mark
// of its terminal, by which the door knows the AI started here (McpDoor.h). Then the launchers, and the two
// files Antigravity reads. No server when that folder holds no pyproject.toml: one that cannot start is worse
// than none.
[[nodiscard]] std::vector<FolderFile>
folderFiles(const std::string& services, const std::string& doorFile, const std::string& terminal);

} // namespace daw::ui::terminal
