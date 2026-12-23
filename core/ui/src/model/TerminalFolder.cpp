// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/ui/model/TerminalFolder.h"

#include "daw/domain/Tr.h"
#include "daw/domain/serialization/Json.h"
#include "daw/ui/model/Assistants.h"

#include <cstdint>
#include <filesystem>
#include <system_error>
#include <utility>

namespace daw::ui::terminal
{

const std::string& instructions()
{
    static const std::string words =
        "# Proof Studio\n"
        "\n"
        "Tu es dans le terminal de Proof Studio, un logiciel de musique ouvert sur cette machine. Quand la "
        "personne parle de son morceau, d'une piste, de drums, de notes, du mixage ou du tempo, il s'agit du "
        "projet ouvert dans Proof.\n"
        "\n"
        "- Passe par les outils du serveur MCP « proof ». À la première demande, appelle ensemble, dans le "
        "même tour, `consignes`, `lire_projet` et `commandes`. Le projet ouvert est ce que rend "
        "`lire_projet`, aucun fichier de ce dossier.\n"
        "- Une demande vague, ou qui se comprend de deux façons (sur quoi ? dans quel sens ? combien ?) : "
        "pose une question courte et n'applique rien. Ne devine pas à sa place. Une demande claire se fait "
        "sans rien redemander.\n"
        "- « Comment je fais… ? » est une question : lis `gestes` et réponds avec le geste exact. `montrer` "
        "seulement quand la personne demande qu'on lui montre, lui apprenne ou la guide.\n"
        "- N'ouvre ni ne modifie aucun fichier de projet de Proof, et ne lance aucun autre logiciel "
        "(un autre DAW, Blender) pour une demande de musique.\n"
        "- Tu réponds dans une fenêtre étroite, à côté du morceau : une phrase ou deux, sans tableau. Proof "
        "écrit lui-même ce qui a été fait.\n"
        "- Si les outils « proof » manquent : dis à la personne de te relancer par le menu au-dessus du "
        "terminal, dans Proof. Si Proof répond qu'il n'est pas ouvert, dis-lui de l'ouvrir.\n"
        "\n"
        "Proof réécrit ce fichier à chaque lancement.\n";
    static const std::string english =
        "# Proof Studio\n"
        "\n"
        "You are in the terminal of Proof Studio, a music program open on this machine. When the person "
        "speaks of their song, a track, drums, notes, the mix or the tempo, they mean the project open in "
        "Proof. Answer in English.\n"
        "\n"
        "- Go through the tools of the MCP server “proof”. At the first request, call together, in the same "
        "turn, `instructions`, `read_project` and `commands`. The open project is what `read_project` "
        "returns, not a file of this folder.\n"
        "- A vague request, or one that can be understood in two ways (on what? which way? how much?): ask "
        "one short question and apply nothing. Do not guess for them. A clear request is done without asking "
        "again.\n"
        "- “How do I…?” is a question: read `gestures` and answer with the exact gesture. `show` only when "
        "the person asks to be shown, taught or guided.\n"
        "- Do not open or change any Proof project file, and do not start any other program (another DAW, "
        "Blender) for a music request.\n"
        "- You answer in a narrow window, beside the song: a sentence or two, no table. Proof itself writes "
        "what was done.\n"
        "- If the “proof” tools are missing: tell the person to start you again from the menu above the "
        "terminal, in Proof. If Proof answers that it is not open, tell them to open it.\n"
        "\n"
        "Proof writes this file again at each launch.\n";
    return language() == Language::english ? english : words;
}

std::vector<FolderFile>
folderFiles(const std::string& services, const std::string& doorFile, const std::string& terminal)
{
    using domain::Value;
    // UTF-8 both ways: a narrow path would be read in the ANSI code page, and « é » in a folder lost.
    const std::filesystem::path folder{std::u8string{services.begin(), services.end()}};
    std::error_code failed;
    if (services.empty() || !std::filesystem::is_regular_file(folder / "pyproject.toml", failed))
        return {{"CLAUDE.md", instructions()}, {"AGENTS.md", instructions()}};
    const auto named = (folder / ".venv" / "Scripts" / "python.exe").u8string();
    const std::string python{named.begin(), named.end()};
    const auto text = [](const char* words) { return Value{std::string{words}}; };
    // An English Proof says it to the server, which may be started without Proof (mcp/anglais.py).
    const auto english = language() == Language::english;
    Value::Array arguments{text("-m"), text("daw_services"), text("mcp")};
    if (english)
        arguments.insert(arguments.end(), {text("--langue"), text("en")});
    const Value::Object server{{"command", Value{python}},
                               {"args", Value::array(std::move(arguments))},
                               {"env",
                                Value::object({{std::string{doorVariable}, Value{doorFile}},
                                               {std::string{terminalVariable}, Value{terminal}}})}};
    const auto servers = [](Value::Object proof)
    {
        return domain::json::write(Value::object(
                   {{"mcpServers", Value::object({{"proof", Value::object(std::move(proof))}})}})) +
               "\n";
    };
    auto stdio = server;
    stdio.insert(stdio.begin(), {"type", text("stdio")});
    // A removal waits for the person's answer in Proof: past the three minutes Antigravity gives a tool.
    auto patient = server;
    patient.emplace_back("timeoutSeconds", Value{static_cast<std::int64_t>(600)});

    std::vector<FolderFile> files{
        {"CLAUDE.md", instructions()},
        {"AGENTS.md", instructions()},
        {".mcp.json", servers(std::move(stdio))},
        {".agents/mcp_config.json", servers(std::move(patient))},
        {"antigravity.json",
         domain::json::write(Value::object({{"agentMode", text("")},
                                            {"toolPermission", text("request-review")},
                                            {"permissions",
                                             Value::object({{"allow", Value::array({text("mcp(proof/*)")})},
                                                            {"deny",
                                                             Value::array({text("command(*)"),
                                                                           text("write_file(*)"),
                                                                           text("read_url(*)"),
                                                                           text("execute_url(*)")})}})}})) +
             "\n"}};
    for (const auto& row : assistants())
    {
        std::string script{row.script};
        if (const auto at = script.find("'mcp']"); english && at != std::string::npos)
            script.replace(at, 6, "'mcp','--langue','en']");
        files.push_back({row.launcher, std::move(script)});
    }
    return files;
}

} // namespace daw::ui::terminal
