// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/domain/serialization/Json.h"
#include "daw/ui/model/Assistants.h"
#include "daw/ui/model/TerminalFolder.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <string>

#include <doctest/doctest.h>

namespace
{

// A services folder of its own, « é » and a space in its name, with a pyproject.toml or without.
struct Services
{
    std::filesystem::path folder;

    explicit Services(bool project)
        : folder{std::filesystem::temp_directory_path() /
                 (u8"proof-dossier-terminal é " + std::u8string{project ? u8"avec" : u8"sans"})}
    {
        std::filesystem::create_directories(folder);
        std::filesystem::remove(folder / "pyproject.toml");
        if (project)
            std::ofstream{folder / "pyproject.toml"} << "[project]\n";
    }
    ~Services() { std::filesystem::remove_all(folder); }
    Services(const Services&) = delete;
    Services& operator=(const Services&) = delete;

    [[nodiscard]] std::string utf8() const
    {
        const auto named = folder.u8string();
        return {named.begin(), named.end()};
    }
};

} // namespace

TEST_CASE("terminal folder: no .mcp.json names a folder without pyproject.toml")
{
    const std::string door = R"(C:\Users\Une Personne\AppData\Local\DAW IA\mcp.json)";
    const Services without{false};
    for (const auto& services : {without.utf8(), std::string{}})
    {
        const auto files = daw::ui::terminal::folderFiles(services, door, "marque");
        REQUIRE(files.size() == 2);
        CHECK(files[0].name == "CLAUDE.md");
        CHECK(files[1].name == "AGENTS.md");
    }
}

TEST_CASE("terminal folder: .mcp.json starts the proof server as written, on the door of this Proof")
{
    const Services services{true};
    const std::string slash{static_cast<char>(std::filesystem::path::preferred_separator)};
    const auto python = services.utf8() + slash + ".venv" + slash + "Scripts" + slash + "python.exe";
    const std::string door = R"(C:\Users\Une Personne\AppData\Local\DAW IA\mcp.json)";
    const auto files = daw::ui::terminal::folderFiles(services.utf8(), door, "marque");
    REQUIRE(files.size() > 3);
    CHECK(files[0].name == "CLAUDE.md");
    CHECK(files[1].name == "AGENTS.md");
    CHECK(files[1].text == files[0].text);
    REQUIRE(files[2].name == ".mcp.json");

    const auto read = daw::domain::json::read(files[2].text);
    REQUIRE(read);
    const auto* servers = read.value().find("mcpServers");
    REQUIRE(servers != nullptr);
    const auto* proof = servers->find("proof");
    REQUIRE(proof != nullptr);
    CHECK(proof->stringAt("type").value() == "stdio");
    CHECK(proof->stringAt("command").value() == python);
    const auto* args = proof->find("args") != nullptr ? proof->find("args")->asArray() : nullptr;
    REQUIRE(args != nullptr);
    REQUIRE(args->size() == 3);
    CHECK((*args)[0].asString().value() == "-m");
    CHECK((*args)[1].asString().value() == "daw_services");
    CHECK((*args)[2].asString().value() == "mcp");
    const auto* env = proof->find("env");
    REQUIRE(env != nullptr);
    CHECK(env->stringAt("DAW_IA_MCP_FICHIER").value() == door);
    CHECK(env->stringAt("DAW_IA_TERMINAL").value() == "marque");
}

TEST_CASE("terminal folder: a launcher per AI, and every JSON file reads back with the proof server")
{
    const Services services{true};
    const auto files = daw::ui::terminal::folderFiles(services.utf8(), "porte", "marque");
    for (const auto& row : daw::ui::terminal::assistants())
        CHECK(std::any_of(files.begin(),
                          files.end(),
                          [&row](const auto& file)
                          { return file.name == row.launcher && file.text == row.script; }));
    int servers = 0;
    for (const auto& file : files)
    {
        CAPTURE(file.name);
        if (!file.name.ends_with(".json"))
            continue;
        const auto read = daw::domain::json::read(file.text);
        REQUIRE(read);
        if (const auto* told = read.value().find("mcpServers"); told != nullptr)
        {
            ++servers;
            REQUIRE(told->find("proof") != nullptr);
            CHECK(told->find("proof")->find("env")->stringAt("DAW_IA_TERMINAL").value() == "marque");
        }
    }
    CHECK(servers == 2);
}

TEST_CASE("terminal folder: the words send Claude to the proof server, and name no project")
{
    const auto& words = daw::ui::terminal::instructions();
    CHECK(words.find("Proof Studio") != std::string::npos);
    CHECK(words.find("`consignes`") != std::string::npos);
    CHECK(words.find("`lire_projet`") != std::string::npos);

    CHECK(words.find(".dawproj") == std::string::npos);
}
