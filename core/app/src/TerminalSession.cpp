// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "TerminalSession.h"

#include "ApiKey.h"
#include "RunPodKey.h"
#include "daw/domain/Tr.h"
#include "daw/ui/model/Assistants.h"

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
#include <condition_variable>
#include <cstddef>
#include <deque>
#include <mutex>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace daw::app
{

#if JUCE_WINDOWS
namespace
{

// The pseudo-console's three calls, found at run time: their header asks for a Windows version JUCE does not
// declare, and a Windows without them gets a sentence rather than a program that does not start.
using PseudoConsole = void*;
using CreateCall = HRESULT(WINAPI*)(COORD, HANDLE, HANDLE, DWORD, PseudoConsole*);
using ResizeCall = HRESULT(WINAPI*)(PseudoConsole, COORD);
using CloseCall = void(WINAPI*)(PseudoConsole);
// PROC_THREAD_ATTRIBUTE_PSEUDOCONSOLE, from the same header.
constexpr DWORD_PTR pseudoConsoleAttribute = 0x00020016;

struct Calls
{
    CreateCall create{nullptr};
    ResizeCall resize{nullptr};
    CloseCall close{nullptr};
};

const Calls& calls()
{
    static const Calls found = []
    {
        Calls made;
        if (auto* kernel = GetModuleHandleW(L"kernel32.dll"); kernel != nullptr)
        {
            made.create = reinterpret_cast<CreateCall>(GetProcAddress(kernel, "CreatePseudoConsole"));
            made.resize = reinterpret_cast<ResizeCall>(GetProcAddress(kernel, "ResizePseudoConsole"));
            made.close = reinterpret_cast<CloseCall>(GetProcAddress(kernel, "ClosePseudoConsole"));
        }
        return made;
    }();
    return found;
}

COORD sizeOf(int rows, int columns)
{
    return COORD{static_cast<SHORT>(std::clamp(columns, 1, 32767)),
                 static_cast<SHORT>(std::clamp(rows, 1, 32767))};
}

// What the shell reads, when the page does not drain it: the reader waits past this, and so does the shell.
constexpr std::size_t heldMost = 4 * 1024 * 1024;

// The shell: PowerShell 7 when it is installed, else Windows PowerShell.
std::wstring shellCommand()
{
    // On PATH only: never a pwsh.exe left in Proof's folder or the current one.
    std::wstring path(32767, L'\0');
    path.resize(GetEnvironmentVariableW(L"PATH", path.data(), static_cast<DWORD>(path.size())));
    std::wstring found(MAX_PATH, L'\0');
    const auto length =
        path.empty() ? 0 : SearchPathW(path.c_str(), L"pwsh.exe", nullptr, MAX_PATH, found.data(), nullptr);
    if (length > 0 && length < MAX_PATH)
    {
        found.resize(length);
        return L"\"" + found + L"\" -NoLogo";
    }
    std::wstring system(MAX_PATH, L'\0');
    const auto systemLength = GetSystemDirectoryW(system.data(), MAX_PATH);
    system.resize(systemLength > 0 && systemLength < MAX_PATH ? systemLength : 0);
    return L"\"" + system + L"\\WindowsPowerShell\\v1.0\\powershell.exe\" -NoLogo";
}

bool sameName(std::wstring_view entry, std::wstring_view name)
{
    if (entry.size() <= name.size() || entry[name.size()] != L'=')
        return false;
    return CompareStringOrdinal(entry.data(),
                                static_cast<int>(name.size()),
                                name.data(),
                                static_cast<int>(name.size()),
                                TRUE) == CSTR_EQUAL;
}

// The name of an entry « NAME=value »; a hidden « =C:=C:\ » keeps its first « = ».
std::wstring_view nameOf(std::wstring_view entry)
{
    const auto equals = entry.find(L'=', 1);
    return entry.substr(0, equals == std::wstring_view::npos ? entry.size() : equals);
}

std::wstring wide(std::string_view utf8)
{
    return juce::String::fromUTF8(utf8.data(), static_cast<int>(utf8.size())).toWideCharPointer();
}

// Proof's environment for the shell, without what no other process may inherit nor what Proof sets for its
// own Python (Installed.cpp), with COLORTERM so that a program knows it may draw in 24-bit colour, and with
// what the AI's launcher reads (Assistants.h).
std::vector<wchar_t>
environmentBlock(const std::vector<std::pair<std::string_view, std::string>>& forLauncher)
{
    std::vector<std::wstring> withheld{L"DAW_IA_COPILOT_JETON",
                                       juce::String{ApiKey::variable}.toWideCharPointer(),
                                       juce::String{RunPodKey::variable}.toWideCharPointer(),
                                       juce::String{RunPodKey::toolsVariable}.toWideCharPointer(),
                                       L"UV_PYTHON",
                                       L"UV_PYTHON_DOWNLOADS",
                                       L"UV_CACHE_DIR",
                                       L"UV_FROZEN",
                                       L"UV_NO_DEV",
                                       L"UV_NO_CONFIG",
                                       L"UV_OFFLINE",
                                       L"COLORTERM"};
    // A Proof started from a terminal of Proof has another's: never passed on.
    for (const auto name : {ui::terminal::programVariable,
                            ui::terminal::pythonVariable,
                            ui::terminal::launcherVariable,
                            ui::terminal::commandVariable,
                            ui::terminal::doorVariable,
                            ui::terminal::terminalVariable})
        withheld.push_back(wide(name));

    std::vector<std::wstring> entries;
    if (auto* strings = GetEnvironmentStringsW(); strings != nullptr)
    {
        for (const wchar_t* entry = strings; *entry != L'\0'; entry += wcslen(entry) + 1)
        {
            const std::wstring_view read{entry};
            if (std::any_of(withheld.begin(),
                            withheld.end(),
                            [&read](const std::wstring& name) { return sameName(read, name); }))
                continue;
            entries.emplace_back(read);
        }
        FreeEnvironmentStringsW(strings);
    }
    entries.emplace_back(L"COLORTERM=truecolor");
    for (const auto& [name, value] : forLauncher)
        entries.push_back(wide(name) + L"=" + wide(value));
    // Sorted by name, as Windows keeps them; the hidden « =C: » entries first.
    std::stable_sort(entries.begin(),
                     entries.end(),
                     [](const std::wstring& left, const std::wstring& right)
                     {
                         const auto hiddenLeft = !left.empty() && left.front() == L'=';
                         const auto hiddenRight = !right.empty() && right.front() == L'=';
                         if (hiddenLeft != hiddenRight)
                             return hiddenLeft;
                         const auto a = nameOf(left);
                         const auto b = nameOf(right);
                         return CompareStringOrdinal(a.data(),
                                                     static_cast<int>(a.size()),
                                                     b.data(),
                                                     static_cast<int>(b.size()),
                                                     TRUE) == CSTR_LESS_THAN;
                     });

    std::vector<wchar_t> block;
    for (const auto& entry : entries)
    {
        block.insert(block.end(), entry.begin(), entry.end());
        block.push_back(L'\0');
    }
    block.push_back(L'\0');
    return block;
}

} // namespace

struct TerminalSession::Pty
{
    PseudoConsole console{nullptr};
    HANDLE toShell{INVALID_HANDLE_VALUE};
    HANDLE fromShell{INVALID_HANDLE_VALUE};
    HANDLE process{nullptr};
    HANDLE stop{nullptr};
    // What the shell starts (claude, node) ends with it when Proof lets it go: closing the job ends them all.
    HANDLE job{nullptr};
    DWORD id{0};

    std::mutex mutex;
    std::condition_variable moved;
    std::string read;
    std::deque<std::string> writes;
    bool closing{false};
    bool ended{false};
    std::function<void()> wake;

    Pty() = default;
    Pty(const Pty&) = delete;
    Pty& operator=(const Pty&) = delete;
    Pty(Pty&&) = delete;
    Pty& operator=(Pty&&) = delete;

    ~Pty()
    {
        for (auto* handle : {toShell, fromShell})
            if (handle != INVALID_HANDLE_VALUE)
                CloseHandle(handle);
        for (auto* handle : {process, stop, job})
            if (handle != nullptr)
                CloseHandle(handle);
    }

    void tell()
    {
        const std::scoped_lock hold{mutex};
        if (wake)
            wake();
    }

    static void reading(const std::shared_ptr<Pty>& pty)
    {
        std::vector<char> buffer(64 * 1024);
        for (;;)
        {
            DWORD got = 0;
            if (ReadFile(pty->fromShell, buffer.data(), static_cast<DWORD>(buffer.size()), &got, nullptr) ==
                    FALSE ||
                got == 0)
                break;
            {
                std::unique_lock hold{pty->mutex};
                pty->moved.wait(hold, [&pty] { return pty->closing || pty->read.size() < heldMost; });
                // Closing, the shell's last lines are still kept while there is room; past it they are
                // drained for the close, which waits on them.
                if (pty->read.size() >= heldMost)
                    continue;
                pty->read.append(buffer.data(), got);
                if (pty->wake)
                    pty->wake();
            }
        }
    }

    static void writing(const std::shared_ptr<Pty>& pty)
    {
        for (;;)
        {
            std::string bytes;
            {
                std::unique_lock hold{pty->mutex};
                pty->moved.wait(hold, [&pty] { return pty->closing || !pty->writes.empty(); });
                if (pty->closing)
                    return;
                bytes = std::move(pty->writes.front());
                pty->writes.pop_front();
            }
            for (std::size_t done = 0; done < bytes.size();)
            {
                DWORD wrote = 0;
                if (WriteFile(pty->toShell,
                              bytes.data() + done,
                              static_cast<DWORD>(bytes.size() - done),
                              &wrote,
                              nullptr) == FALSE)
                    return;
                done += wrote;
            }
        }
    }

    static void watching(const std::shared_ptr<Pty>& pty)
    {
        const HANDLE either[] = {pty->process, pty->stop};
        WaitForMultipleObjects(2, either, FALSE, INFINITE);
        PseudoConsole console = nullptr;
        {
            const std::scoped_lock hold{pty->mutex};
            pty->closing = true;
            console = std::exchange(pty->console, nullptr);
        }
        pty->moved.notify_all();
        // Ends the shell if it still runs; on Windows 10, returns once the reader has drained the output.
        if (console != nullptr && calls().close != nullptr)
            calls().close(console);
        {
            const std::scoped_lock hold{pty->mutex};
            pty->ended = true;
        }
        pty->tell();
    }
};

TerminalSession::TerminalSession(Wiring wiring)
    : wiring_(std::move(wiring))
{
    look();
}

TerminalSession::~TerminalSession()
{
    letGo();
    cancelPendingUpdate();
}

void TerminalSession::letGo()
{
    if (pty_ == nullptr)
        return;
    {
        const std::scoped_lock hold{pty_->mutex};
        pty_->wake = nullptr;
    }
    SetEvent(pty_->stop);
    pty_.reset();
}

bool TerminalSession::open(int rows, int columns)
{
    if (running())
    {
        resize(rows, columns);
        return true;
    }
    if (!wiring_.allowed)
    {
        failure_ = tr("Pas de terminal pendant une vérification.");
        return false;
    }
    look();
    if (const auto state = assistant(); state == Assistant::noServices || state == Assistant::missing)
    {
        screen_.reset(); // the panel says what to do in its place
        return false;
    }
    const auto& found = calls();
    if (found.create == nullptr || found.resize == nullptr || found.close == nullptr)
    {
        failure_ =
            tr("Ce Windows n'a pas de pseudo-console : il faut Windows 10 version 1809 ou plus récent.");
        return false;
    }
    letGo();
    // The old screen goes too: a shell that fails to start says why, not that the last one stopped.
    screen_.reset();

    HANDLE inRead = INVALID_HANDLE_VALUE;
    HANDLE inWrite = INVALID_HANDLE_VALUE;
    HANDLE outRead = INVALID_HANDLE_VALUE;
    HANDLE outWrite = INVALID_HANDLE_VALUE;
    if (CreatePipe(&inRead, &inWrite, nullptr, 0) == FALSE)
    {
        failure_ = tr("Windows refuse d'ouvrir un terminal (les tuyaux).");
        return false;
    }
    if (CreatePipe(&outRead, &outWrite, nullptr, 0) == FALSE)
    {
        CloseHandle(inRead);
        CloseHandle(inWrite);
        failure_ = tr("Windows refuse d'ouvrir un terminal (les tuyaux).");
        return false;
    }

    auto pty = std::make_shared<Pty>();
    pty->toShell = inWrite;
    pty->fromShell = outRead;
    const auto made = found.create(sizeOf(rows, columns), inRead, outWrite, 0, &pty->console);
    // The pseudo-console keeps its own copies of its ends.
    CloseHandle(inRead);
    CloseHandle(outWrite);
    if (FAILED(made))
    {
        failure_ = tr("Windows refuse d'ouvrir un terminal (la pseudo-console).");
        return false;
    }

    STARTUPINFOEXW start{};
    start.StartupInfo.cb = sizeof(start);
    // The shell's standard handles are the pseudo-console's, never Proof's own.
    start.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    SIZE_T listBytes = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &listBytes);
    std::vector<std::byte> list(listBytes);
    start.lpAttributeList = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(list.data());
    // The AI, started by its launcher in the shell, which goes on once it leaves.
    started_ = chosen();
    wasPlugged_ = false;
    // The shell's own prompt says the folder's name alone: the whole path wraps in a narrow panel, and once
    // F4 lays it back on one line, PSReadLine 2.0 writes the next key in the middle of it. A
    // prompt the person made is left as it is.
    auto command = shellCommand() + L" -NoExit -Command \"if ((Get-Content function:prompt) -like "
                                    L"'*PS $($executionContext.SessionState.Path.CurrentLocation)*') "
                                    L"{ function global:prompt { 'PS ' + (Split-Path -Leaf $PWD) + '> ' } }";
    std::vector<std::pair<std::string_view, std::string>> forLauncher;
    if (const auto* row = ui::terminal::assistant(started_); row != nullptr)
    {
        command += L"; & $env:" + wide(ui::terminal::launcherVariable);
        forLauncher = {{ui::terminal::launcherVariable,
                        folder_.getChildFile(juce::String{row->launcher}).getFullPathName().toStdString()},
                       {ui::terminal::programVariable, program_},
                       {ui::terminal::pythonVariable, wiring_.python.getFullPathName().toStdString()},
                       {ui::terminal::doorVariable, doorFile_},
                       {ui::terminal::terminalVariable, mark_}};
    }
    else if (started_ == ui::terminal::ownCommand)
    {
        command += L"; Invoke-Expression $env:" + wide(ui::terminal::commandVariable);
        forLauncher = {{ui::terminal::commandVariable, ownCommand()}};
    }
    command += L"\"";
    auto environment = environmentBlock(forLauncher);
    const auto folder =
        (folder_.isDirectory() ? folder_ : juce::File::getSpecialLocation(juce::File::userHomeDirectory))
            .getFullPathName();
    const std::wstring home{folder.toWideCharPointer()};
    PROCESS_INFORMATION started{};
    const auto ready = InitializeProcThreadAttributeList(start.lpAttributeList, 1, 0, &listBytes) != FALSE &&
                       UpdateProcThreadAttribute(start.lpAttributeList,
                                                 0,
                                                 pseudoConsoleAttribute,
                                                 pty->console,
                                                 sizeof(pty->console),
                                                 nullptr,
                                                 nullptr) != FALSE;
    pty->stop = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    pty->job = CreateJobObjectW(nullptr, nullptr);
    if (pty->job != nullptr)
    {
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
        limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        SetInformationJobObject(pty->job, JobObjectExtendedLimitInformation, &limits, sizeof(limits));
    }
    const auto launched =
        ready && pty->stop != nullptr &&
        CreateProcessW(nullptr,
                       command.data(),
                       nullptr,
                       nullptr,
                       FALSE,
                       EXTENDED_STARTUPINFO_PRESENT | CREATE_UNICODE_ENVIRONMENT | CREATE_SUSPENDED,
                       environment.data(),
                       home.c_str(),
                       &start.StartupInfo,
                       &started) != FALSE;
    if (ready)
        DeleteProcThreadAttributeList(start.lpAttributeList);
    if (!launched)
    {
        // Nobody reads the console's output: its end closed first, so the close does not wait on it.
        CloseHandle(std::exchange(pty->fromShell, INVALID_HANDLE_VALUE));
        found.close(pty->console);
        pty->console = nullptr;
        failure_ = tr("PowerShell ne démarre pas sur cette machine.");
        return false;
    }
    // In its job before its first instruction, so nothing it starts escapes it.
    if (pty->job != nullptr)
        AssignProcessToJobObject(pty->job, started.hProcess);
    ResumeThread(started.hThread);
    CloseHandle(started.hThread);
    pty->process = started.hProcess;
    pty->id = started.dwProcessId;
    pty->wake = [this] { triggerAsyncUpdate(); };

    screen_ = std::make_unique<ui::TerminalScreen>(rows, columns);
    screen_->onOutput = [weak = std::weak_ptr<Pty>{pty}](std::string_view bytes)
    {
        if (auto shell = weak.lock(); shell != nullptr)
        {
            {
                const std::scoped_lock hold{shell->mutex};
                if (shell->closing)
                    return;
                shell->writes.emplace_back(bytes);
            }
            shell->moved.notify_all();
        }
    };
    failure_.clear();
    pty_ = pty;
    std::thread{&Pty::reading, pty}.detach();
    std::thread{&Pty::writing, pty}.detach();
    std::thread{&Pty::watching, pty}.detach();
    juce::Logger::writeToLog("terminal: shell started, " + juce::String{started_});
    return true;
}

bool TerminalSession::running() const
{
    if (pty_ == nullptr)
        return false;
    const std::scoped_lock hold{pty_->mutex};
    return !pty_->ended;
}

void TerminalSession::resize(int rows, int columns)
{
    if (screen_ != nullptr)
        screen_->resize(rows, columns);
    if (pty_ == nullptr)
        return;
    // Under the lock: the watcher takes the console away under it before closing it.
    const std::scoped_lock hold{pty_->mutex};
    if (pty_->console != nullptr && !pty_->closing)
        calls().resize(pty_->console, sizeOf(rows, columns));
}

std::uint32_t TerminalSession::processId() const
{
    return pty_ != nullptr ? static_cast<std::uint32_t>(pty_->id) : 0U;
}

void TerminalSession::handleAsyncUpdate()
{
    if (pty_ == nullptr)
        return;
    std::string taken;
    bool more = false;
    {
        const std::scoped_lock hold{pty_->mutex};
        const auto share = std::min(pty_->read.size(), feedShare);
        taken.assign(pty_->read, 0, share);
        pty_->read.erase(0, share);
        more = !pty_->read.empty();
    }
    pty_->moved.notify_all();
    if (screen_ != nullptr)
        screen_->feed(taken);
    if (more)
        triggerAsyncUpdate(); // the rest at the next turn, so the message thread is never held long
    layWaiting();             // the AI may just have shown its field
    if (changed_)
        changed_();
}

#else

struct TerminalSession::Pty
{
};

TerminalSession::TerminalSession(Wiring wiring)
    : wiring_(std::move(wiring))
{
}

TerminalSession::~TerminalSession() = default;

void TerminalSession::letGo() {}

bool TerminalSession::open(int, int)
{
    failure_ = tr("Le terminal n'existe que sous Windows.");
    return false;
}

bool TerminalSession::running() const
{
    return false;
}

void TerminalSession::resize(int, int) {}

std::uint32_t TerminalSession::processId() const
{
    return 0;
}

void TerminalSession::handleAsyncUpdate() {}

#endif

// --- the AI of the terminal --------------------------------------------

namespace
{
constexpr const char* choiceKey = "terminal.ia";
constexpr const char* commandKey = "terminal.commande";
} // namespace

std::string TerminalSession::chosen() const
{
    auto* settings = wiring_.settings ? wiring_.settings() : nullptr;
    const auto kept = settings != nullptr ? settings->getValue(choiceKey).toStdString() : std::string{};
    const auto known = ui::terminal::assistant(kept) != nullptr || kept == ui::terminal::shellOnly ||
                       (kept == ui::terminal::ownCommand && !ownCommand().empty());
    return known ? kept : ui::terminal::assistants().front().id;
}

std::string TerminalSession::ownCommand() const
{
    auto* settings = wiring_.settings ? wiring_.settings() : nullptr;
    return settings != nullptr ? settings->getValue(commandKey).trim().toStdString() : std::string{};
}

void TerminalSession::look()
{
    const auto* row = ui::terminal::assistant(chosen());
    program_ =
        row != nullptr && wiring_.variable ? ui::terminal::programOf(*row, wiring_.variable) : std::string{};
}

ui::TerminalHost::Assistant TerminalSession::assistant() const
{
    const auto running = this->running();
    const auto which = running ? started_ : chosen();
    if (which == ui::terminal::shellOnly)
        return Assistant::none;
    if (which == ui::terminal::ownCommand)
        return Assistant::own;
    if (running)
        return wiring_.client && !wiring_.client().empty() ? Assistant::plugged
               : wasPlugged_                               ? Assistant::ended
                                                           : Assistant::starting;
    if (!wiring_.python.existsAsFile())
        return Assistant::noServices;
    return program_.empty() ? Assistant::missing : Assistant::ready;
}

std::string TerminalSession::assistantName() const
{
    const auto which = running() ? started_ : chosen();
    if (const auto* row = ui::terminal::assistant(which); row != nullptr)
        return row->name;
    return which == ui::terminal::ownCommand ? tr("ton IA") : std::string{};
}

std::vector<ui::TerminalHost::Choice> TerminalSession::choices()
{
    look();
    const auto now = chosen();
    std::vector<Choice> rows;
    for (const auto& row : ui::terminal::assistants())
        rows.push_back({row.id,
                        row.name,
                        tr(row.limits),
                        row.page,
                        wiring_.variable && !ui::terminal::programOf(row, wiring_.variable).empty(),
                        row.id == now});
    return rows;
}

void TerminalSession::choose(const std::string& id, const std::string& command)
{
    if (auto* settings = wiring_.settings ? wiring_.settings() : nullptr; settings != nullptr)
    {
        settings->setValue(choiceKey, juce::String{id});
        if (id == ui::terminal::ownCommand)
            settings->setValue(commandKey, juce::String::fromUTF8(command.c_str()));
        settings->saveIfNeeded();
    }
    if (id == ui::terminal::shellOnly)
        waiting_.clear();
    end();
}

void TerminalSession::end()
{
    letGo();
    screen_.reset();
    failure_.clear();
    typed_ = false;
    wasPlugged_ = false;
    look();
    if (changed_)
        changed_();
}

bool TerminalSession::lay(const std::string& phrase)
{
    const auto line = ui::terminal::fieldPhrase(phrase);
    const auto state = assistant();
    if (line.empty() || state == Assistant::none || state == Assistant::noServices)
        return false;
    waiting_ = line; // the last one asked, when none could be laid yet; kept for an AI still to install
    layWaiting();
    return state != Assistant::missing;
}

void TerminalSession::layWaiting()
{
    if (waiting_.empty() || screen_ == nullptr || !running())
        return;
    const auto state = assistant();
    // Only into a field that waits: the program asked for pastes, and is at Proof's door when Proof knows it.
    if ((state != Assistant::plugged && state != Assistant::own) || !screen_->bracketedPaste())
        return;
    typed_ = true;
    screen_->paste(std::exchange(waiting_, {}));
}

void TerminalSession::clientsChanged()
{
    if (running() && wiring_.client && !wiring_.client().empty())
        wasPlugged_ = true;
    layWaiting();
    if (changed_)
        changed_();
}

} // namespace daw::app
