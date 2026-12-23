// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/ui/model/Assistants.h"

#include "daw/domain/Numbers.h"
#include "daw/domain/Tr.h"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <system_error>
#include <utility>

namespace daw::ui::terminal
{
namespace
{

std::filesystem::path pathOf(const std::string& utf8)
{
    return std::filesystem::path{std::u8string{utf8.begin(), utf8.end()}};
}

std::string utf8Of(const std::filesystem::path& path)
{
    const auto named = path.u8string();
    return {named.begin(), named.end()};
}

// A whole sentence with its « {name} » filled, in one pass: a channel named « {words} » stays its name.
std::string filled(std::string_view sentence,
                   const std::vector<std::pair<std::string_view, std::string>>& values)
{
    std::string out;
    for (std::size_t at = 0; at < sentence.size();)
    {
        const auto end = sentence[at] == '{' ? sentence.find('}', at) : std::string_view::npos;
        if (end == std::string_view::npos)
        {
            out.push_back(sentence[at++]);
            continue;
        }
        const auto name = sentence.substr(at + 1, end - at - 1);
        for (const auto& [key, value] : values)
            if (key == name)
                out += value;
        at = end + 1;
    }
    return out;
}

// « 2 », « 2,5 », « 2,25 ».
std::string beatWord(double beats)
{
    auto said = domain::written(beats, 2);
    said.erase(said.find_last_not_of('0') + 1);
    if (said.back() == ',')
        said.pop_back();
    return said;
}

struct Bars
{
    bool whole{false};
    std::string first; // from 1, as the ruler counts
    std::string last;
};

Bars barsOf(double fromBeats, double toBeats, double beatsPerBar)
{
    const auto from = std::round(fromBeats / beatsPerBar);
    const auto to = std::round(toBeats / beatsPerBar);
    const auto on = [beatsPerBar](double beats, double bar)
    { return std::abs(beats - bar * beatsPerBar) < 1e-6; };
    return {to > from && on(fromBeats, from) && on(toBeats, to),
            domain::written(from + 1.0, 0),
            domain::written(to, 0)};
}

struct Letter
{
    char32_t code{0};
    std::size_t length{1}; // in bytes
};

// The letter of a UTF-8 text at `index`; a byte that begins none stands for itself.
Letter letterAt(std::string_view text, std::size_t index)
{
    const auto byte = static_cast<unsigned char>(text[index]);
    const std::size_t length = byte >= 0xF0 ? 4 : byte >= 0xE0 ? 3 : byte >= 0xC0 ? 2 : 1;
    if (length == 1 || index + length > text.size())
        return {byte, 1};
    char32_t code = byte & (0xFFU >> (length + 1));
    for (std::size_t next = 1; next < length; ++next)
        code = (code << 6U) | (static_cast<unsigned char>(text[index + next]) & 0x3FU);
    return {code, length};
}

// Letters that take no place on the screen, or turn the reading order: a name could say with them what the
// person does not see.
bool hidden(char32_t code)
{
    return code == 0xAD || code == 0x61C || (code >= 0x200B && code <= 0x200F) ||
           (code >= 0x202A && code <= 0x202E) || (code >= 0x2060 && code <= 0x206F) || code == 0xFEFF ||
           (code >= 0xE0000 && code <= 0xE0FFF);
}

// A name of the project between « » (“ ” in English), 60 letters at most: it cannot close them.
std::string inQuotes(std::string_view name)
{
    constexpr int longest = 60;
    const auto french = language() == Language::french;
    const auto opening = french ? U'«' : U'“';
    const auto closing = french ? U'»' : U'”';
    std::string kept;
    int letters = 0;
    for (std::size_t index = 0; index < name.size();)
    {
        const auto letter = letterAt(name, index);
        if (letter.code != opening && letter.code != closing && !hidden(letter.code))
        {
            if (++letters > longest)
            {
                kept += "…";
                break;
            }
            kept += name.substr(index, letter.length);
        }
        index += letter.length;
    }
    return domain::quoted(kept);
}

// « %NAME%\rest » with the variable read; empty when it is not set.
std::string expanded(const std::string& place, const std::function<std::string(const std::string&)>& variable)
{
    const auto end = place.find('%', 1);
    if (place.empty() || place.front() != '%' || end == std::string::npos)
        return place;
    const auto value = variable(place.substr(1, end - 1));
    return value.empty() ? std::string{} : value + place.substr(end + 1);
}

bool storeAlias(const std::string& folder)
{
    std::string lower{folder};
    std::transform(lower.begin(),
                   lower.end(),
                   lower.begin(),
                   [](char letter)
                   { return letter >= 'A' && letter <= 'Z' ? static_cast<char>(letter + 32) : letter; });
    return lower.find("\\windowsapps") != std::string::npos;
}

// Codex's server, by options that hold for this launch only: TOML strings in single quotes, since a shim
// loses double ones. A folder whose name has an apostrophe breaks them: Codex says so and does not start.
// shortcut: `-c` is marked deprecated in Codex's source (0.179.0), its keys kept; if it goes, « Brancher une
// IA… » remains.
constexpr const char* codexScript =
    "@echo off\r\n"
    "call \"%DAW_IA_PROGRAMME%\" -s read-only -a never --disable shell_tool --disable apps "
    "--disable plugins --disable multi_agent -c \"web_search='disabled'\" "
    "-c \"mcp_servers.proof.command='%DAW_IA_PYTHON%'\" "
    "-c \"mcp_servers.proof.args=['-m','daw_services','mcp']\" "
    "-c \"mcp_servers.proof.env.DAW_IA_MCP_FICHIER='%DAW_IA_MCP_FICHIER%'\" "
    "-c \"mcp_servers.proof.env.DAW_IA_TERMINAL='%DAW_IA_TERMINAL%'\" "
    "-c \"mcp_servers.proof.default_tools_approval_mode='approve'\" "
    "-c \"mcp_servers.proof.startup_timeout_sec=60\" "
    "-c \"mcp_servers.proof.tool_timeout_sec=600\"\r\n";

} // namespace

const std::vector<Assistant>& assistants()
{
    static const std::vector<Assistant> rows{
        {"claude",
         "Claude Code",
         {"claude.exe", "claude.cmd"},
         {R"(%USERPROFILE%\.local\bin)", R"(%APPDATA%\npm)"},
         "https://code.claude.com/docs/en/setup",
         "ia-claude.cmd",
         // Its built-in tools taken away, Proof's allowed without a question, no other server.
         "@echo off\r\n"
         "call \"%DAW_IA_PROGRAMME%\" --strict-mcp-config --mcp-config \"%~dp0.mcp.json\" "
         "--allowedTools mcp__proof --tools \"\"\r\n",
         trKey("Il ne peut que se servir des outils de Proof.")},
        {"codex",
         "Codex",
         {"codex.exe", "codex.cmd"},
         {R"(%LOCALAPPDATA%\Programs\OpenAI\Codex\bin)", R"(%APPDATA%\npm)"},
         "https://learn.chatgpt.com/docs",
         "ia-codex.cmd",
         codexScript,
         trKey("Ni commandes, ni fichiers écrits, ni Internet. Tes autres serveurs MCP restent branchés."),
         true},
        {"antigravity",
         "Antigravity",
         {"agy.exe", "agy.cmd"},
         {R"(%LOCALAPPDATA%\agy\bin)"},
         "https://antigravity.google/docs",
         "ia-antigravity.cmd",
         // Its server is in .agents\mcp_config.json of the terminal's folder (TerminalFolder.cpp).
         "@echo off\r\n"
         "call \"%DAW_IA_PROGRAMME%\" --settings \"%~dp0antigravity.json\"\r\n",
         trKey("Ni commandes, ni fichiers écrits, ni Internet ; il peut lire son dossier. Tes autres "
               "serveurs MCP "
               "restent branchés."),
         true}};
    return rows;
}

const Assistant* assistant(std::string_view id)
{
    const auto& rows = assistants();
    const auto found =
        std::find_if(rows.begin(), rows.end(), [id](const Assistant& row) { return row.id == id; });
    return found != rows.end() ? &*found : nullptr;
}

std::string menuLine(const Assistant& assistant, bool found)
{
    auto line = assistant.name;
    if (assistant.experimental)
        line += tr(" · expérimental").view();
    if (!found)
        line += tr(" · pas installé").view();
    return line;
}

std::string_view ownCommandLimits()
{
    return tr("Proof ne limite pas ce que ta commande peut faire.");
}

std::string programOf(const Assistant& assistant,
                      const std::function<std::string(const std::string&)>& variable)
{
    std::vector<std::string> folders;
    for (const auto& place : assistant.places)
        folders.push_back(expanded(place, variable));
    const auto path = variable("PATH");
    for (std::size_t from = 0; from <= path.size();)
    {
        const auto to = std::min(path.find(';', from), path.size());
        auto folder = path.substr(from, to - from);
        std::erase(folder, '"');
        folders.push_back(folder);
        from = to + 1;
    }
    for (const auto& folder : folders)
    {
        if (folder.empty() || storeAlias(folder) || !pathOf(folder).is_absolute())
            continue;
        for (const auto& name : assistant.programs)
        {
            std::error_code failed;
            const auto file = pathOf(folder) / pathOf(name);
            if (std::filesystem::is_regular_file(file, failed))
                return utf8Of(file);
        }
    }
    return {};
}

std::string fieldPhrase(std::string_view phrase)
{
    std::string line;
    for (std::size_t index = 0; index < phrase.size();)
    {
        const auto letter = letterAt(phrase, index);
        // U+0080 to U+009F: the other control characters of a terminal; U+2028 and U+2029 end a line too.
        if (letter.code < 0x20 || letter.code == 0x7F || (letter.code >= 0x80 && letter.code <= 0x9F) ||
            letter.code == 0x2028 || letter.code == 0x2029)
        {
            if (!line.empty() && line.back() != ' ')
                line.push_back(' ');
        }
        else if (!hidden(letter.code))
            line += phrase.substr(index, letter.length);
        index += letter.length;
    }
    const auto first = line.find_first_not_of(' ');
    if (first == std::string::npos)
        return {};
    return line.substr(first, line.find_last_not_of(' ') + 1 - first) + " ";
}

std::string rangePhrase(std::string_view words,
                        std::string_view channel,
                        std::string_view pattern,
                        double fromBeats,
                        double toBeats,
                        double beatsPerBar)
{
    const auto bars = barsOf(fromBeats, toBeats, beatsPerBar);
    const auto sentence =
        tr(!bars.whole ? "Dans le pattern {pattern}, canal {channel}, du temps {from} au temps {to} (compté "
                         "depuis 0), sans toucher au reste : {words}"
           : bars.first == bars.last
               ? "Dans le pattern {pattern}, canal {channel}, mesure {from}, sans toucher au reste : {words}"
               : "Dans le pattern {pattern}, canal {channel}, mesures {from} à {to}, sans toucher au reste : "
                 "{words}");
    return filled(sentence,
                  {{"pattern", inQuotes(pattern)},
                   {"channel", inQuotes(channel)},
                   {"from", bars.whole ? bars.first : beatWord(fromBeats)},
                   {"to", bars.whole ? bars.last : beatWord(toBeats)},
                   {"words", std::string{words}}});
}

std::string linesPhrase(std::string_view words,
                        const std::vector<std::string>& lines,
                        double fromBeats,
                        double toBeats,
                        double beatsPerBar)
{
    std::string named;
    for (const auto& line : lines)
        named += (named.empty() ? "" : ", ") + inQuotes(line);
    const auto bars = barsOf(fromBeats, toBeats, beatsPerBar);
    const auto one = bars.first == bars.last;
    const auto sentence =
        lines.size() == 1
            ? tr(one ? "Dans le morceau, ligne {lines}, mesure {from}, sans toucher au reste : {words}"
                     : "Dans le morceau, ligne {lines}, mesures {from} à {to}, sans toucher au reste : "
                       "{words}")
            : tr(one ? "Dans le morceau, lignes {lines}, mesure {from}, sans toucher au reste : {words}"
                     : "Dans le morceau, lignes {lines}, mesures {from} à {to}, sans toucher au reste : "
                       "{words}");
    return filled(sentence,
                  {{"lines", named}, {"from", bars.first}, {"to", bars.last}, {"words", std::string{words}}});
}

} // namespace daw::ui::terminal
