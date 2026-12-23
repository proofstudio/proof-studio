// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "ApiKey.h"
#include "CopilotBridge.h"
#include "RunPodKey.h"
#include "StallWatch.h"
#include "TerminalSession.h"
#include "Verification.h"
#include "daw/domain/commands/PatternCommands.h"
#include "daw/domain/commands/TrackCommands.h"
#include "daw/domain/serialization/Json.h"
#include "daw/ui/PageWindow.h"
#include "daw/ui/Typing.h"
#include "daw/ui/WorkspaceView.h"
#include "daw/ui/model/Assistants.h"
#include "daw/ui/model/TerminalFolder.h"
#include "daw/ui/panels/CanvasPanel.h"
#include "daw/ui/panels/CopilotPanel.h"
#include "daw/ui/panels/TerminalPanel.h"

#include <juce_core/juce_core.h>

#if JUCE_WINDOWS
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

#include <algorithm>
#include <array>
#include <memory>
#include <string>

// --verify-terminal: the terminal at the foot of the Proof panel as a person uses it,
// without Claude Code. The panel shows its doors and the terminal, whose shell waits for a click or F4; the
// folder of the terminal holds CLAUDE.md, AGENTS.md and .mcp.json; F4 lays the panel on the right half of the
// desktop and starts PowerShell in that folder; the keys typed reach the shell, and what it writes is read
// from the grid, colour included; the keys Proof keeps (F1 to F12, Ctrl+Z) are not taken; none of the secrets
// of Proof's environment reaches the shell; a test MCP client typed in the terminal starts the server as
// .mcp.json writes it and reads the project open through the door, without a setting; a smaller panel is a
// smaller grid; sixty thousand lines written never stop the message thread for 250 ms; the panel closed
// leaves the shell running; « exit » ends it, and Entrée opens another. No model, no key, no network.

namespace daw::app
{
namespace
{

// What stands in for each secret: never a real one, set in Proof's environment for the time of the check.
constexpr const char* fakeSecret = "PROOF-FAUX-SECRET";
constexpr const char* tokenVariable = "DAW_IA_COPILOT_JETON";
constexpr const char* floodLines = "60000";

// The rows on screen, a newline before each: read at every poll of a wait, so never the 10 000 lines above,
// whose reading would stop the very thread the flood measures.
std::string screenText(ui::TerminalScreen* shown)
{
    if (shown == nullptr)
        return "aucun terminal";
    auto& screen = *shown;
    std::string text;
    for (int line = 0; line < screen.rows(); ++line)
        text += "\n" + screen.line(line) + "\n";
    return text;
}

// A phrase longer than a row is on two of them, its space at the edge gone: read without spaces nor rows.
std::string squeezed(std::string text)
{
    text.erase(
        std::remove_if(text.begin(), text.end(), [](char letter) { return letter == ' ' || letter == '\n'; }),
        text.end());
    return text;
}

// The text of the row that begins with `start`: what a command wrote, not the command echoed after the
// prompt. Empty when no row does.
std::string rowStarting(ui::TerminalScreen& screen, const std::string& start)
{
    for (int line = -screen.scrollback(); line < screen.rows(); ++line)
        if (auto text = screen.line(line); text.rfind(start, 0) == 0)
            return text;
    return {};
}

// The colour of the first cell of the row that begins with `start`.
ui::TerminalScreen::Colour colourStarting(ui::TerminalScreen& screen, const std::string& start)
{
    for (int line = -screen.scrollback(); line < screen.rows(); ++line)
        if (screen.line(line).rfind(start, 0) == 0)
            return screen.cell(line, 0).foreground;
    return {};
}

// Typed in the terminal, key by key, as the keyboard would, then Entrée.
void typeLine(ui::TerminalPanel& page, const juce::String& line)
{
    for (const auto character : line)
        static_cast<void>(page.keyPressed(juce::KeyPress{static_cast<int>(character), {}, character}));
    static_cast<void>(page.keyPressed(juce::KeyPress{juce::KeyPress::returnKey}));
}

bool processGone(std::uint32_t id)
{
#if JUCE_WINDOWS
    auto* process = OpenProcess(SYNCHRONIZE, FALSE, static_cast<DWORD>(id));
    if (process == nullptr)
        return true;
    const auto ended = WaitForSingleObject(process, 0) == WAIT_OBJECT_0;
    CloseHandle(process);
    return ended;
#else
    return id == 0;
#endif
}

} // namespace

void Verification::buildTerminal()
{
    struct Shared
    {
        int over250{0};
        int over50{0};
        int columnsBefore{0};
        int rowsBefore{0};
        double since{0.0};
        std::uint32_t process{0};
        juce::Rectangle<int> placed; // the panel at its place, before F4
    };
    auto shared = std::make_shared<Shared>();
    const auto proof = [this] { return dynamic_cast<ui::CopilotPanel*>(panel("copilot")); };
    const auto page = [proof]() -> ui::TerminalPanel*
    { return proof() != nullptr ? &proof()->terminal() : nullptr; };
    const auto window = [this] { return view_.pageWindow("copilot"); };
    const auto shows = [this](const std::string& text)
    {
        auto* screen = terminal_ != nullptr ? terminal_->screen() : nullptr;
        return screen != nullptr && screenText(screen).find(text) != std::string::npos;
    };
    const auto folder = [this] { return mcpFile_ ? mcpFile_().getSiblingFile("Terminal") : juce::File{}; };
    // On the right half of the desktop: its right edge on the view's, half its width, give or take the gaps.
    const auto halved = [this, window]
    {
        const auto* shown = window();
        if (shown == nullptr)
            return false;
        const auto share = static_cast<double>(shown->getWidth()) / std::max(1, view_.getWidth());
        return share > 0.45 && share < 0.55 && view_.getWidth() - shown->getRight() < view_.getWidth() / 50;
    };
    const auto pressF4 = [this]
    { static_cast<void>(view_.keyPressed(juce::KeyPress{juce::KeyPress::F4Key})); };

    add("des secrets factices dans l'environnement de Proof ; le panneau montre ses portes et le terminal, "
        "rien de démarré",
        [this, proof, page, window, shared]
        {
            // PowerShell alone: the AI is --verify-ia's.
            terminal_->choose(std::string{ui::terminal::shellOnly}, {});
            check(terminal_ != nullptr && terminal_->screen() == nullptr, "aucun terminal avant un geste");
            for (const auto* name :
                 {ApiKey::variable, RunPodKey::variable, RunPodKey::toolsVariable, tokenVariable})
                ApiKey::setVariable(name, fakeSecret);
            auto* panel = proof();
            check(panel != nullptr && panel->isShowing(), "le panneau Proof ouvert");
            if (panel == nullptr || panel->actionsShown().empty())
            {
                check(false, "le panneau a des portes");
                return;
            }
            check(page()->isShowing(), "le terminal au bas du panneau");
            const auto* door = panel->actionButton(panel->actionsShown().front());
            check(door != nullptr && door->isShowing(), "ses portes au-dessus");
            check(door != nullptr && page()->getY() > door->getBottom(), "le terminal sous les portes");
            check(page()->notice().contains("Clique ici"), "« " + page()->notice().toStdString() + " »");
            shared->placed = window()->getBounds();
        });

    add("le dossier du terminal : CLAUDE.md, AGENTS.md et .mcp.json, à l'octet",
        [this, folder]
        {
            const auto there = folder();
            check(there.isDirectory(), there.getFullPathName().toStdString());
            const auto& words = ui::terminal::instructions();
            for (const auto* name : {"CLAUDE.md", "AGENTS.md"})
            {
                juce::MemoryBlock bytes;
                static_cast<void>(there.getChildFile(name).loadFileAsData(bytes));
                check(bytes.toString().toStdString() == words, std::string{name} + " : les mots de Proof");
            }
            const auto told =
                domain::json::read(there.getChildFile(".mcp.json").loadFileAsString().toStdString());
            const auto* proofServer = told && told.value().find("mcpServers") != nullptr
                                          ? told.value().find("mcpServers")->find("proof")
                                          : nullptr;
            check(proofServer != nullptr, ".mcp.json nomme le serveur proof");
            if (proofServer == nullptr)
                return;
            const auto command = proofServer->stringAt("command");
            check(command && juce::File{juce::String::fromUTF8(command.value().c_str())}.existsAsFile(),
                  "son Python existe : " + (command ? command.value() : std::string{}));
            const auto* env = proofServer->find("env");
            const auto door =
                env != nullptr ? env->stringAt("DAW_IA_MCP_FICHIER") : domain::Result<std::string>{""};
            check(door && mcpFile_ && door.value() == mcpFile_().getFullPathName().toStdString(),
                  "la porte de ce Proof : " + (door ? door.value() : std::string{}));
        });

    add(
        "un clic de la main dans le terminal l'ouvre, le panneau à sa place",
        [this, page] { handClick(*page(), page()->getLocalBounds().getCentre()); },
        [this, page, halved, shows]
        { return page() != nullptr && !halved() && terminal_->running() && shows("PS "); },
        30000.0);
    add("le clic donne la main au terminal",
        [this, page, window, shared]
        {
            check(page()->hasKeyboardFocus(true), "le terminal a les touches");
            check(window()->getBounds() == shared->placed, "le panneau n'a pas bougé");
            shared->process = terminal_->processId();
            check(shared->process != 0, "le processus du terminal");
            check(page()->notice().isEmpty(), "« " + page()->notice().toStdString() + " »");
        });

    // PSReadLine 2.0 fell over at the first key, the grid having
    // grown by the line of invitation while it drew. One key alone, as a hand types it, before any F4 (its
    // own step, below), then the time to fall.
    add(
        "la première touche seule, comme la main la tape",
        [page, shared]
        {
            shared->rowsBefore = page()->rows();
            static_cast<void>(page()->keyPressed(juce::KeyPress{'c', {}, 'c'}));
        },
        [shows] { return shows("> c") || shows("Exception") || shows("Oops"); },
        15000.0);
    // A step that waits rather than a dispatch loop inside a check, which would run the next steps in it.
    add(
        "le temps de tomber",
        [shared] { shared->since = juce::Time::getMillisecondCounterHiRes(); },
        [shared] { return juce::Time::getMillisecondCounterHiRes() - shared->since > 1500.0; },
        5000.0);
    add("la grille garde sa taille ; PowerShell ne tombe pas",
        [this, page, shows, shared]
        {
            check(page()->rows() == shared->rowsBefore,
                  std::to_string(page()->rows()) + " rangées, " + std::to_string(shared->rowsBefore) +
                      " avant");
            check(!shows("Exception") && !shows("Oops"),
                  "PowerShell est tombé : " + screenText(terminal_->screen()));
            check(shows("> c"), "la touche tapée après l'invite");
        });
    add(
        "la touche effacée",
        [page] { static_cast<void>(page()->keyPressed(juce::KeyPress{juce::KeyPress::backspaceKey})); },
        [shows] { return !shows("> c") && !shows("Exception") && !shows("Oops"); },
        15000.0);
    add(
        "F4 pose le panneau sur la moitié droite, le même PowerShell",
        [pressF4] { pressF4(); },
        [this, page, halved] { return page() != nullptr && halved() && terminal_->running(); },
        30000.0);
    // The prompt, wrapped in the narrow panel, was laid back on one line by F4,
    // and the key landed in the middle of it.
    add(
        "le temps que la console prenne sa taille",
        [shared] { shared->since = juce::Time::getMillisecondCounterHiRes(); },
        [shared] { return juce::Time::getMillisecondCounterHiRes() - shared->since > 1000.0; },
        5000.0);
    add(
        "après F4, une touche s'écrit au bout de l'invite, jamais au milieu",
        [page] { static_cast<void>(page()->keyPressed(juce::KeyPress{'c', {}, 'c'})); },
        [shows] { return shows("\nPS Terminal> c"); },
        15000.0);
    add(
        "la touche effacée après F4",
        [page] { static_cast<void>(page()->keyPressed(juce::KeyPress{juce::KeyPress::backspaceKey})); },
        [shows] { return !shows("> c"); },
        15000.0);
    add("la ligne d'invitation, le terminal qui tape, les touches gardées par Proof",
        [this, page, shared]
        {
            auto* shown = page();
            check(terminal_->processId() == shared->process, "F4 garde le terminal ouvert au clic");
            check(shown->hasKeyboardFocus(true), "F4 donne la main au terminal");
            check(ui::typesText(shown),
                  "le terminal tape : le clavier ne joue aucune note, Tab n'ouvre aucune roue");
            check(!shown->keyPressed(juce::KeyPress{juce::KeyPress::F5Key}), "F5 reste à Proof");
            check(!shown->keyPressed(juce::KeyPress{'z', juce::ModifierKeys::ctrlModifier, 'z'}),
                  "Ctrl+Z reste à Proof");
            check(!shown->keyPressed(juce::KeyPress{'y', juce::ModifierKeys::ctrlModifier, 'y'}),
                  "Ctrl+Y reste à Proof");
        });

    add(
        "une ligne tapée : la couleur, le dossier, et l'environnement que le terminal a reçu",
        [page]
        {
            typeLine(*page(),
                     "Write-Host -ForegroundColor Green ('PROOF-' + 'VERT'); Write-Host ('DOS' + 'SIER=' + "
                     "(Get-Location).Path); Write-Host ('EN' + 'V=' + $env:" +
                         juce::String{ApiKey::variable} + " + '|' + $env:" + RunPodKey::variable +
                         " + '|' + $env:" + RunPodKey::toolsVariable + " + '|' + $env:" + tokenVariable +
                         " + '|' + $env:COLORTERM)");
        },
        [shows] { return shows("\nENV="); },
        15000.0);
    add("PROOF-VERT écrit en vert ; le shell dans le dossier de Proof ; aucun secret, COLORTERM donné",
        [this, page, folder]
        {
            auto& screen = *terminal_->screen();
            const auto colour = colourStarting(screen, "PROOF-VERT");
            check(colour.kind == ui::TerminalScreen::Colour::Kind::indexed &&
                      (colour.index == 2 || colour.index == 10),
                  "le vert de la console, en couleur " + std::to_string(colour.index));
            // A long folder wraps: the grid's row holds its start at least.
            const auto where = rowStarting(screen, "DOSSIER=").substr(std::string{"DOSSIER="}.size());
            const auto wanted = folder().getFullPathName().toStdString();
            check(!where.empty() && wanted.rfind(where, 0) == 0, "« " + where + " »");
            const auto said = rowStarting(screen, "ENV=");
            check(said == "ENV=||||truecolor", "« " + said + " »");
        });

    // Claude Code's part, played by a test client: .mcp.json read from the folder, the server started as it
    // is written there, the project read through Proof's door.
    add(
        "un client MCP de test, tapé dans le terminal, voit la porte de Proof sans réglage",
        [page, folder]
        {
            const auto told =
                domain::json::read(folder().getChildFile(".mcp.json").loadFileAsString().toStdString());
            const auto* servers = told ? told.value().find("mcpServers") : nullptr;
            const auto* server = servers != nullptr ? servers->find("proof") : nullptr;
            const auto command =
                server != nullptr ? server->stringAt("command") : domain::Result<std::string>{""};
            const auto python = command ? command.value() : std::string{};
            const auto client =
                CopilotBridge::servicesFolder().getChildFile("tools").getChildFile("essai_mcp_dossier.py");
            typeLine(*page(),
                     "& '" + juce::String::fromUTF8(python.c_str()) + "' '" + client.getFullPathName() + "'");
        },
        [shows] { return shows("\nMCP-PROJET="); },
        60000.0);
    add("ses outils listés, le projet ouvert lu par lire_projet",
        [this]
        {
            auto& screen = *terminal_->screen();
            const auto tools = rowStarting(screen, "MCP-OUTILS=");
            const auto count = tools.size() > std::string{"MCP-OUTILS="}.size()
                                   ? std::atoi(tools.c_str() + std::string{"MCP-OUTILS="}.size())
                                   : 0;
            check(count > 0, "« " + tools + " »");
            const auto read = rowStarting(screen, "MCP-PROJET=");
            check(read == "MCP-PROJET=lu", "« " + read + " »");
        });

    add(
        "le panneau plus petit : la grille aussi, et le terminal la connaît",
        [page, window, shared]
        {
            shared->columnsBefore = page()->columns();
            if (auto* shown = window(); shown != nullptr)
                shown->setSize(shown->getWidth() / 2, shown->getHeight());
            // Each marker cut in two in the command: only what the shell wrote shows it whole.
            typeLine(*page(), "Write-Host ('LARG' + 'EUR=' + $Host.UI.RawUI.WindowSize.Width)");
        },
        [page, shows] { return shows("\nLARGEUR=" + std::to_string(page()->columns()) + "\n"); },
        15000.0);
    add("la largeur dite par PowerShell est celle de la grille, plus petite qu'avant",
        [this, page, shared]
        {
            check(page()->columns() < shared->columnsBefore,
                  std::to_string(page()->columns()) + " colonnes, " + std::to_string(shared->columnsBefore) +
                      " avant");
        });

    add(
        "60 000 lignes écrites d'un coup : le fil des messages jamais arrêté 250 ms",
        [page, shared]
        {
            const auto counts = StallWatch::counts();
            shared->over250 = counts.over250;
            shared->over50 = counts.over50;
            typeLine(*page(), juce::String{"1.."} + floodLines + " | ForEach-Object { \"ligne $_\" }");
        },
        [shows] { return shows(std::string{"\nligne "} + floodLines + "\n"); },
        120000.0);
    add("aucun arrêt de 250 ms, les lignes gardées bornées",
        [this, shared]
        {
            const auto counts = StallWatch::counts();
            check(counts.over250 == shared->over250,
                  std::to_string(counts.over250 - shared->over250) + " arrêts de plus de 250 ms");
            juce::Logger::writeToLog("verify: terminal flood, " +
                                     juce::String{counts.over50 - shared->over50} + " stops past 50 ms");
            check(terminal_->screen()->scrollback() == ui::TerminalScreen::scrollbackLines,
                  std::to_string(terminal_->screen()->scrollback()) + " lignes gardées au-dessus");
        });

    add(
        "× ferme le panneau ; le terminal continue",
        [this] { static_cast<void>(view_.showPage("copilot", false)); },
        [page] { return page() == nullptr || !page()->isShowing(); });
    add(
        "F4 le rouvre sur la moitié droite, sur le même terminal",
        [pressF4] { pressF4(); },
        [page, halved] { return page() != nullptr && page()->isShowing() && halved(); });
    add("le même processus, toujours là",
        [this, shared]
        {
            check(terminal_->running() && terminal_->processId() == shared->process, "le même terminal");
            check(!processGone(shared->process), "son processus vit");
        });
    // The effect, not only the answer of keyPressed: F4 typed in the terminal goes by the window, as a key
    // does, and comes back to Proof, which gives the panel back its place.
    add(
        "F4 tapé dans le terminal revient à Proof : le panneau reprend sa place",
        [page]
        {
            auto* shown = page();
            shown->grabKeyboardFocus();
            if (auto* peer = shown->getPeer(); peer != nullptr)
                static_cast<void>(peer->handleKeyPress(juce::KeyPress{juce::KeyPress::F4Key}));
        },
        [page, window, shared]
        { return page() != nullptr && page()->isShowing() && window()->getBounds() == shared->placed; });

    add(
        "« exit » : le terminal s'arrête, et le panneau le dit",
        [page] { typeLine(*page(), "exit"); },
        [this] { return !terminal_->running(); },
        15000.0);
    add("son processus est parti",
        [this, page, shared]
        {
            check(processGone(shared->process), "le processus " + std::to_string(shared->process));
            check(page()->notice().contains(juce::String::fromUTF8("arrêté")),
                  "« " + page()->notice().toStdString() + " »");
        });
    add(
        "Entrée en ouvre un autre",
        [page] { static_cast<void>(page()->keyPressed(juce::KeyPress{juce::KeyPress::returnKey})); },
        [this, shows] { return terminal_->running() && shows("PS "); },
        30000.0);
    add(
        "un autre processus ; « exit » le ferme aussi",
        [this, page, shared]
        {
            check(terminal_->processId() != shared->process, "un processus neuf");
            shared->process = terminal_->processId();
            typeLine(*page(), "exit");
        },
        [this] { return !terminal_->running(); },
        15000.0);
    add("les secrets factices retirés de l'environnement de Proof",
        [this, shared]
        {
            check(processGone(shared->process), "le second processus parti");
            for (const auto* name :
                 {ApiKey::variable, RunPodKey::variable, RunPodKey::toolsVariable, tokenVariable})
                ApiKey::setVariable(name, {});
        });
}

bool Verification::terminalShows(const std::string& text) const
{
    auto* screen = terminal_ != nullptr ? terminal_->screen() : nullptr;
    return screen != nullptr && screenText(screen).find(text) != std::string::npos;
}

// A program of the person's, as its installer would leave it: only the file, in this check's folder.
void Verification::installAssistant(const juce::String& name, const juce::String& kind)
{
    const auto folder = mcpFile_().getSiblingFile("ia factice");
    static_cast<void>(folder.createDirectory());
    const auto services = CopilotBridge::servicesFolder();
    const auto python = services.getChildFile(".venv").getChildFile("Scripts").getChildFile("python.exe");
    const auto fake = services.getChildFile("tools").getChildFile("ia_factice.py");
    check(folder.getChildFile(name).replaceWithText("@echo off\r\n\"" + python.getFullPathName() + "\" \"" +
                                                        fake.getFullPathName() + "\" " + kind + " %*\r\n",
                                                    false,
                                                    false,
                                                    nullptr),
          ("un faux " + kind + " posé").toStdString());
}

// --verify-ia: the AI of the terminal, played by services/tools/ia_factice.py under the names
// of the real programs, looked for in one folder of this check. Absent, the page says where to get one;
// there, a click starts it with what its launcher gives it, and Proof knows it is plugged without reading the
// screen; a phrase of Proof's waits for its field, and leaves only at the person's Entrée; its request is
// one group, one Ctrl+Z, to the byte; it leaves, PowerShell stays, « Relancer » starts it again. Then the
// same for Codex and Antigravity, and PowerShell alone. No model, no account, no network.
void Verification::buildAssistant()
{
    struct Shared
    {
        std::string before;
        std::size_t depth{0};
        std::size_t lines{0};
        std::uint32_t process{0};
    };
    auto shared = std::make_shared<Shared>();
    using State = ui::TerminalHost::Assistant;
    const auto page = [this]() -> ui::TerminalPanel*
    {
        auto* proof = dynamic_cast<ui::CopilotPanel*>(panel("copilot"));
        return proof != nullptr ? &proof->terminal() : nullptr;
    };
    const auto shows = [this](const std::string& text) { return terminalShows(text); };
    const auto enter = [page]
    { static_cast<void>(page()->keyPressed(juce::KeyPress{juce::KeyPress::returnKey})); };
    const auto project = [this] { return domain::json::write(state_.toValue()); };
    const auto install = [this](const juce::String& name, const juce::String& kind)
    { installAssistant(name, kind); };
    // Started, trusted with Entrée, plugged: what is asked of each AI of the table.
    const auto plug = [this, page, shows, enter](const std::string& name)
    {
        add(
            name + " : ses options reçues du lanceur, son dossier à accepter, le serveur pas encore lancé",
            [this, page] { check(page() != nullptr, "le terminal"); },
            [shows] { return shows("\nFAUX-CONFIANCE"); },
            60000.0);
        add(name + " démarre, pas encore branché, et Proof le dit",
            [this, page, shows]
            {
                check(shows("\nFAUX-ARGS=ok\n"), "ses options : " + screenText(terminal_->screen()));
                check(terminal_->assistant() == State::starting, "Proof sait qu'il n'est pas branché");
                check(page()->notice().contains("accepte ce dossier"),
                      "« " + page()->notice().toStdString() + " »");
            });
        add(
            name + " : la personne accepte, il se branche à la porte de Proof",
            enter,
            [this, shows] { return terminal_->assistant() == State::plugged && shows("\nFAUX-PRET\n"); },
            60000.0);
        add(name + " branché, dit par son nom",
            [this, page, name]
            {
                check(page()->notice().contains(juce::String::fromUTF8("est branché à Proof")) &&
                          page()->notice().startsWith(juce::String::fromUTF8(name.c_str())),
                      "« " + page()->notice().toStdString() + " »");
            });
    };
    // A track asked of the AI: nothing leaves before Entrée, then one group in its name, one Ctrl+Z.
    const auto askTrack =
        [this, page, shows, enter, project, shared](const std::string& client, bool refuse = false)
    {
        // Other words for the one that is refused: the first stay on the screen.
        const std::string phrase = refuse ? "ajoute une piste d'essai" : "ajoute une piste à moi";
        add(
            client + " : une phrase de Proof écrite dans son champ, pas envoyée",
            [this, page, project, shared, phrase]
            {
                shared->before = project();
                shared->depth = depth();
                shared->lines = copilot_.transcript().size();
                page()->lay(juce::String::fromUTF8(phrase.c_str()));
            },
            [shows, phrase] { return shows("\n> " + phrase); },
            15000.0);
        add(client + " : rien ne part sans la personne",
            [this, page, shows, project, shared, phrase]
            {
                check(!shows("FAUX-ENVOI=" + phrase), "rien d'envoyé");
                check(project() == shared->before, "le projet à l'octet");
                check(page()->hasKeyboardFocus(true), "les touches au terminal, pour Entrée");
            });
        add(
            client + " : Entrée l'envoie",
            enter,
            [this, shared, shows]
            { return copilot_.transcript().size() > shared->lines + 1 && shows("\nFAUX-FAIT="); },
            60000.0);
        add(client + " : la demande appliquée en une action, à son nom",
            [this, shows, shared, client, phrase]
            {
                check(shows("\nFAUX-ENVOI=" + phrase + "\n"), "la phrase reçue entière");
                check(shows("\nFAUX-FAIT=oui\n"), screenText(terminal_->screen()));
                check(depth() == shared->depth + 1, "une seule entrée d'historique");
                const auto lines = copilot_.transcript();
                check(lines.size() >= 2 && lines[lines.size() - 2].text == client + " : " + phrase,
                      "le panneau dit la demande à son nom");
                // The panel itself, not only the lines it reads: the receipt and its two buttons.
                auto* proof = dynamic_cast<ui::CopilotPanel*>(panel("copilot"));
                check(proof != nullptr && proof->doneLine().startsWith("Fait : ") &&
                          proof->doneLine().toStdString() == lines.back().text,
                      "le reçu : « " + (proof != nullptr ? proof->doneLine().toStdString() : std::string{}) +
                          " »");
                check(proof != nullptr && proof->keepAnswerButton().isShowing() &&
                          proof->refuseAnswerButton().isShowing(),
                      "« Garder » et « Refuser » au-dessus du terminal");
            });
        if (refuse)
        {
            add(
                client + " : « Refuser » la défait, à l'octet",
                [this]
                {
                    auto& button = dynamic_cast<ui::CopilotPanel&>(*panel("copilot")).refuseAnswerButton();
                    handClick(button, button.getLocalBounds().getCentre());
                },
                [project, shared] { return project() == shared->before; });
            return;
        }
        add(
            client + " : un Ctrl+Z la défait, à l'octet",
            [this] { key(juce::KeyPress{'z', juce::ModifierKeys::ctrlModifier, 0}); },
            [project, shared] { return project() == shared->before; });
    };

    add("aucune IA sur la machine : une ligne le dit, les cartes gardent leur place",
        [this, page]
        {
            auto* shown = page();
            auto* panel = dynamic_cast<ui::CopilotPanel*>(this->panel("copilot"));
            check(shown != nullptr && shown->isShowing() && shown->notice().contains("Il manque une IA"),
                  "la ligne : « " + (shown != nullptr ? shown->notice().toStdString() : std::string{}) +
                      " »");
            check(terminal_->assistant() == State::missing && terminal_->screen() == nullptr,
                  "rien de démarré");
            check(panel != nullptr && !panel->actionsShown().empty(), "les cartes au-dessus");
            if (panel != nullptr)
                for (const auto action : panel->actionsShown())
                {
                    const auto* card = panel->actionButton(action);
                    check(card != nullptr && card->isShowing(), "chaque carte à l'écran");
                }
            if (shown != nullptr)
                handClick(*shown, {shown->getWidth() / 3, shown->getHeight() / 2});
        });
    add("un clic sur la ligne : la page dit quoi installer",
        [this, page]
        {
            auto* shown = page();
            check(terminal_->assistant() == State::missing && terminal_->screen() == nullptr,
                  "toujours rien de démarré");
            for (const auto* words : {"Installer Claude Code…", "Je l'ai installé", "Une autre IA…"})
            {
                const auto* button = shown->offer(juce::String::fromUTF8(words));
                check(button != nullptr && button->isShowing() && button->getHeight() >= 22 &&
                          shown->getLocalBounds().contains(button->getBounds()),
                      std::string{"« "} + words + " »");
            }
        });
    add(
        "installée, « Je l'ai installé » la lance",
        [this, page, install]
        {
            install("claude.cmd", "claude");
            auto* button = page()->offer(juce::String::fromUTF8("Je l'ai installé"));
            if (button != nullptr)
                handClick(*button, button->getLocalBounds().getCentre());
        },
        [this] { return terminal_->running(); },
        30000.0);
    plug("Claude Code");
    askTrack("Claude", true);
    askTrack("Claude");

    add(
        "elle travaille : une phrase posée pendant ce temps attend dans son champ",
        [page] { typeLine(*page(), "attends un peu"); },
        [shows] { return shows("\nFAUX-ENVOI=attends un peu\n"); },
        15000.0);
    add(
        "la phrase est dans le champ avant la fin de la réponse",
        [page] { page()->lay(juce::String::fromUTF8("puis une basse")); },
        [shows] { return shows("> puis une basse"); },
        2500.0);
    add(
        "la réponse finie, la phrase attend toujours, pas partie",
        [] {},
        [shows] { return shows("\nFAUX-FAIT=rien\n"); },
        15000.0);
    add("elle ne part qu'à Entrée",
        [this, shows]
        {
            check(shows("\n> puis une basse"), screenText(terminal_->screen()));
            check(!shows("FAUX-ENVOI=puis"), "rien d'envoyé");
        });
    add("Entrée la vide", enter, [shows] { return shows("\nFAUX-ENVOI=puis une basse\n"); }, 15000.0);

    // « Demander à ton IA », in the window of Ctrl+G: the words and their place, in the AI's field.
    const auto canvas = [this] { return dynamic_cast<ui::CanvasPanel*>(panel("canvas")); };
    const auto showsWrapped = [this](const std::string& text)
    { return squeezed(screenText(terminal_->screen())).find(squeezed(text)) != std::string::npos; };
    const auto askFromWindow = [this, canvas](const char* words)
    {
        auto& bar = canvas()->generationBar();
        bar.field().setText(juce::String::fromUTF8(words), false);
        auto& button = bar.assistantButton();
        const auto font = button.getLookAndFeel().getTextButtonFont(button, button.getHeight());
        check(button.isShowing() && button.getWidth() >= juce::GlyphArrangement::getStringWidthInt(
                                                             font, button.getButtonText()),
              "« Demander à ton IA » à l'écran, son texte entier");
        button.triggerClick();
    };
    const auto notSent = [this, page, project, shared, canvas, showsWrapped](const char* place)
    {
        check(!showsWrapped(std::string{"FAUX-ENVOI="} + place), "rien d'envoyé");
        check(project() == shared->before && depth() == shared->depth, "le projet à l'octet");
        check(!canvas()->generationOpen() && canvas()->ghostNotes().empty(),
              "la fenêtre fermée, rien en gris");
        check(page()->hasKeyboardFocus(true), "les touches au terminal, pour Entrée");
    };
    const std::string inPattern =
        "Dans le pattern « Couplet », canal « Lead », mesure 1, sans toucher au reste : une basse sombre";
    const std::string inSong =
        "Dans le morceau, ligne « Couplet », mesures 3 à 4, sans toucher au reste : un break";
    add(
        "Ctrl+G sur la première mesure du Lead, « Demander à ton IA » : la phrase et sa place dans le champ",
        [this, canvas, project, shared, askFromWindow]
        {
            const auto lead = domain::TrackId::generate();
            const auto pattern = domain::PatternId::generate();
            std::vector<std::unique_ptr<domain::Command>> commands;
            commands.push_back(
                std::make_unique<domain::AddTrack>(lead, "Lead", 0.0, domain::TrackId::generate()));
            commands.push_back(std::make_unique<domain::CreatePattern>(pattern, "Couplet", 8.0));
            commands.push_back(
                std::make_unique<domain::AddPatternTrack>(pattern, domain::ClipId::generate(), lead));
            commands.push_back(
                std::make_unique<domain::PlacePattern>(domain::PlacementId::generate(), pattern, 0.0));
            domain::GroupOptions group;
            group.label = "le Lead de --verify-ia";
            check(bus_.executeGroup(std::move(commands), group).ok(), "un canal, un pattern, posé");
            static_cast<void>(view_.showPage("canvas", true));
            press("PAT");
            selection_.selectPattern(pattern);
            selection_.selectTrack(lead);
            settle();
            shared->before = project();
            shared->depth = depth();
            auto* view = canvas();
            check(view != nullptr && takeBandRange(*view, lead, 0.0, 4.0), "la zone : la première mesure");
            static_cast<void>(view->keyPressed(juce::KeyPress{'g', juce::ModifierKeys::ctrlModifier, 0}));
            snapshot("s11-ctrl-g");
            askFromWindow("une basse sombre");
        },
        [showsWrapped, inPattern] { return showsWrapped("> " + inPattern); },
        15000.0);
    add("la phrase attend l'Entrée de la personne, la fenêtre est fermée",
        [notSent] { notSent("Dans le pattern"); });
    add(
        "Entrée l'envoie entière",
        enter,
        [showsWrapped, inPattern] { return showsWrapped("FAUX-ENVOI=" + inPattern); },
        15000.0);
    add(
        "la même porte sur une zone du morceau, tracée dans le vide : sa ligne et ses mesures",
        [this, canvas, project, shared, askFromWindow]
        {
            static_cast<void>(view_.showPage("canvas", true));
            press("SONG");
            settle();
            auto* view = canvas();
            shared->before = project();
            shared->depth = depth();
            drag(*view, view->pointFor(0, 8.5), view->pointFor(0, 15.5), false, false, false, true);
            check(view->hasZone(), "une zone de deux mesures est tracée");
            static_cast<void>(view->keyPressed(juce::KeyPress{'g', juce::ModifierKeys::ctrlModifier, 0}));
            askFromWindow("un break");
        },
        [showsWrapped, inSong] { return showsWrapped("> " + inSong); },
        15000.0);
    add("elle attend aussi, la zone est fermée", [notSent] { notSent("Dans le morceau"); });
    add(
        "Entrée la vide aussi",
        enter,
        [showsWrapped, inSong] { return showsWrapped("FAUX-ENVOI=" + inSong); },
        15000.0);

    add(
        "elle s'arrête : PowerShell reste, et Proof dit qu'elle n'est plus branchée",
        [page, shared, this]
        {
            shared->process = terminal_->processId();
            typeLine(*page(), "/exit");
        },
        [this, shows] { return terminal_->assistant() == State::ended && shows("\nPS "); },
        30000.0);
    add("le même terminal, « Relancer » à côté",
        [this, page, shared]
        {
            check(terminal_->running() && terminal_->processId() == shared->process, "le même PowerShell");
            check(page()->notice().contains(juce::String::fromUTF8("n'est plus branché")),
                  "« " + page()->notice().toStdString() + " »");
            check(page()->relaunchButton().isShowing(), "« Relancer »");
        });
    add(
        "« Relancer » la redémarre dans un terminal neuf",
        [this, page]
        {
            auto& button = page()->relaunchButton();
            handClick(button, button.getLocalBounds().getCentre());
        },
        [this, shared] { return terminal_->running() && terminal_->processId() != shared->process; },
        30000.0);
    // A phrase asked while it starts is kept until its field is there.
    add(
        "une phrase demandée pendant qu'elle démarre attend qu'elle soit branchée",
        [this, page]
        {
            page()->lay("un kick");
            check(terminal_->phraseWaits() && page()->notice().contains("Ta phrase attend"),
                  "« " + page()->notice().toStdString() + " »");
        },
        [shows] { return shows("\nFAUX-CONFIANCE"); },
        60000.0);
    add(
        "le dossier accepté, la phrase arrive dans le champ",
        enter,
        [this, shows] { return !terminal_->phraseWaits() && shows("\n> un kick"); },
        60000.0);

    for (const auto& [id, name, client, file] :
         {std::array<const char*, 4>{"codex", "Codex", "Codex", "codex.cmd"},
          std::array<const char*, 4>{"antigravity", "Antigravity", "Antigravity", "agy.cmd"}})
    {
        add(
            std::string{name} + " choisi à la place : le terminal repart avec lui",
            [this, page, install, id, file]
            {
                install(file, id);
                terminal_->choose(id, {});
                page()->openShell();
            },
            [this] { return terminal_->running(); },
            30000.0);
        plug(name);
        askTrack(client);
    }

    add(
        "PowerShell seul : aucune IA, et une phrase de Proof ne va nulle part",
        [this, page]
        {
            terminal_->choose(std::string{ui::terminal::shellOnly}, {});
            page()->openShell();
        },
        [shows] { return shows("PS "); },
        30000.0);
    add("rien n'y est écrit à la place de la personne",
        [this, shows]
        {
            check(terminal_->assistant() == State::none, "aucune IA");
            check(!terminal_->lay("ajoute une piste"), "la phrase est refusée");
            check(!terminal_->phraseWaits() && !shows("ajoute"), "rien dans le terminal");
        });
    add(
        "la phrase demandée là ouvre le menu des IA, et va à celle qu'on y prend",
        [this, page]
        {
            page()->lay("un hat");
            check(juce::PopupMenu::dismissAllActiveMenus(), "le menu des IA est ouvert");
            page()->useChoice(ui::terminal::assistants().front().id);
            check(terminal_->phraseWaits(), "la phrase attend l'IA choisie");
        },
        [shows] { return shows("\nFAUX-CONFIANCE"); },
        60000.0);
    add(
        "branchée, elle l'a dans son champ",
        enter,
        [this, shows] { return !terminal_->phraseWaits() && shows("\n> un hat"); },
        60000.0);
    add(
        "PowerShell seul, de nouveau",
        [this, page]
        {
            terminal_->choose(std::string{ui::terminal::shellOnly}, {});
            page()->openShell();
        },
        [shows] { return shows("PS "); },
        30000.0);
    add(
        "« exit » le ferme",
        [page] { typeLine(*page(), "exit"); },
        [this] { return !terminal_->running(); },
        15000.0);
}

} // namespace daw::app
