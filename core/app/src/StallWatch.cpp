// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "StallWatch.h"

#if JUCE_WINDOWS
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
// After windows.h, which it needs.
#include <dbghelp.h>
#include <tlhelp32.h>
#pragma comment(lib, "dbghelp.lib")
#endif

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>
#include <map>
#include <set>
#include <utility>

#if JUCE_WINDOWS
namespace juce
{
// Counted by docs/correctifs/juce-fermeture-carte.patch.
extern std::atomic<int> audioDevicesClosing;
extern std::atomic<int> audioDeviceSlowCloseMs;
} // namespace juce
#endif

namespace daw::app
{

namespace
{

constexpr int beatMs = 20;           // the message thread's heartbeat
constexpr int sampleMs = 100;        // between two stacks of one stop
constexpr int samplesMax = 6;        // stacks kept for one stop
constexpr int framesMax = 48;        // frames walked per stack
constexpr int framesShown = 30;      // frames written per stack
constexpr double ongoingMs = 3000.0; // a stop still going is said once past this
constexpr double namedMs = 2000.0;   // a stop this long is written with its stacks, named
constexpr std::size_t stopsMax = 4000;

// Shared by every watcher: one message thread.
std::atomic<bool> excused{false};
std::atomic<bool> announced{false};
std::atomic<bool> profiling{false};
std::atomic<double> resumedAtMs{0.0};
constexpr int profileMs = 5; // between two stacks of the opening's profile
// Written by the message thread, read by a watcher as a stop starts: a torn read mixes two step names
// at worst, the last byte is never written.
std::array<char, 160> contextText{};

struct Stop
{
    double ms{0.0};
    std::string context;
    std::vector<std::uint64_t> stack;
};
std::mutex stopsMutex;
std::vector<Stop> stops;
int stopsDropped = 0;

} // namespace

struct StallWatch::Native
{
#if JUCE_WINDOWS
    HANDLE thread{nullptr};
#endif
};

#if JUCE_WINDOWS
namespace
{

// The message thread's return addresses, walked while it is suspended:
// RtlVirtualUnwind allocates nothing, so a thread stopped holding the heap's
// lock cannot block the walk. Nor may the walk allocate: the room for the
// frames is taken before the thread stops. A push_back
// that grew the vector inside the suspension waited for the heap lock the
// stopped thread held, and froze the whole process with nothing in the log:
// in Debug every time against a thread that allocates (a test program, 2 runs
// out of 2), rarely in Release, whose heap seldom takes that lock.
// shortcut: RtlLookupFunctionEntry still runs inside the suspension; it takes
// the loader's function-table lock, held only while a DLL is mapped. Copy the
// stack and unwind after ResumeThread if a stop ever freezes there.
// The guard of a walk: the walk runs while the message thread is suspended, and
// RtlLookupFunctionEntry takes the loader's function-table lock. Had the message thread been stopped
// holding it, the walk would wait for ever and Proof would freeze with nothing in the log. At 2 s
// that was a rare walk; at 50 ms it is every stop. This thread gives the message thread back 100 ms
// after a walk began, whatever the walk is doing; the walk then ends on its own, its frames worth
// nothing, and an access fault of an unwinding gone astray on a running stack is caught.
class WalkGuard final : private juce::Thread
{
public:
    WalkGuard()
        : juce::Thread("DAW IA garde du guet")
    {
        startThread(juce::Thread::Priority::highest);
    }
    ~WalkGuard() override
    {
        signalThreadShouldExit();
        begun_.signal();
        stopThread(2000);
    }

    void begin(HANDLE thread) noexcept
    {
        target_.store(thread);
        done_.reset();
        begun_.signal();
    }
    void end() noexcept { done_.signal(); }
    [[nodiscard]] int forced() const noexcept { return forced_.load(); }
    // Never suspended by a walk: nothing would give the walked thread back.
    [[nodiscard]] DWORD id() const noexcept { return id_.load(); }

private:
    void run() override
    {
        id_.store(GetCurrentThreadId());
        while (!threadShouldExit())
        {
            begun_.wait(-1);
            if (threadShouldExit())
                return;
            if (!done_.wait(100))
            {
                ResumeThread(target_.load());
                ++forced_;
            }
        }
    }

    juce::WaitableEvent begun_;
    juce::WaitableEvent done_{true};
    std::atomic<HANDLE> target_{nullptr};
    std::atomic<int> forced_{0};
    std::atomic<DWORD> id_{0};
};

// For --verify-qualite only: a walk that stays this long inside the suspension, as one waiting for a lock.
std::atomic<int> walkHeldMs{0};

// No C++ object in here: a structured exception handler does not unwind them.
int unwind(HANDLE thread, std::uint64_t* frames, int most) noexcept
{
    int count = 0;
    __try
    {
        CONTEXT context{};
        context.ContextFlags = CONTEXT_FULL;
        if (GetThreadContext(thread, &context) == FALSE)
            return 0;
        if (const auto held = walkHeldMs.load(); held > 0)
            Sleep(static_cast<DWORD>(held));
        while (count < most && context.Rip != 0)
        {
            frames[count++] = context.Rip;
            DWORD64 base = 0;
            auto* function = RtlLookupFunctionEntry(context.Rip, &base, nullptr);
            if (function == nullptr)
            {
                // A leaf: its return address is where the stack points.
                context.Rip = *reinterpret_cast<DWORD64*>(context.Rsp);
                context.Rsp += 8;
                continue;
            }
            void* handlerData = nullptr;
            DWORD64 establisher = 0;
            RtlVirtualUnwind(UNW_FLAG_NHANDLER,
                             base,
                             context.Rip,
                             function,
                             &context,
                             &handlerData,
                             &establisher,
                             nullptr);
        }
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
    }
    return count;
}

// The message thread's return addresses, walked while it is suspended: RtlVirtualUnwind allocates
// nothing, so a thread stopped holding the heap's lock cannot block the walk. Nor may the walk allocate:
// the room for the frames is taken before the thread stops.
std::vector<std::uint64_t> walk(HANDLE thread, WalkGuard& guard, int depth = framesMax)
{
    std::vector<std::uint64_t> frames(static_cast<std::size_t>(depth));
    guard.begin(thread);
    if (SuspendThread(thread) == static_cast<DWORD>(-1))
    {
        guard.end();
        return {};
    }
    const auto count = unwind(thread, frames.data(), depth);
    ResumeThread(thread);
    guard.end();
    frames.resize(static_cast<std::size_t>(count));
    return frames;
}

struct ThreadStack
{
    DWORD id{0};
    std::vector<std::uint64_t> frames;
};

// Every other thread of the process, one at a time, as walk() does the message thread: a
// stop that never ends waits for something, and the message thread's stack says only that it waits.
// The freeze of a Bluetooth headset stood in AudioSes, waiting for an object another thread held.
std::vector<ThreadStack> walkOthers(HANDLE messageThread, WalkGuard& guard)
{
    std::vector<ThreadStack> out;
    const auto snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (snapshot == INVALID_HANDLE_VALUE)
        return out;
    std::vector<DWORD> ids;
    THREADENTRY32 entry{};
    entry.dwSize = sizeof(entry);
    for (auto more = Thread32First(snapshot, &entry); more != FALSE; more = Thread32Next(snapshot, &entry))
        if (entry.th32OwnerProcessID == GetCurrentProcessId())
            ids.push_back(entry.th32ThreadID);
    CloseHandle(snapshot);

    const auto skipped = {GetCurrentThreadId(), GetThreadId(messageThread), guard.id()};
    for (const auto id : ids)
    {
        if (std::find(skipped.begin(), skipped.end(), id) != skipped.end())
            continue;
        const auto thread =
            OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, id);
        if (thread == nullptr)
            continue;
        out.push_back({id, walk(thread, guard)});
        CloseHandle(thread);
    }
    return out;
}

std::string nameOf(std::uint64_t address)
{
    const auto process = GetCurrentProcess();
    alignas(SYMBOL_INFO) char buffer[sizeof(SYMBOL_INFO) + MAX_SYM_NAME]{};
    auto* symbol = reinterpret_cast<SYMBOL_INFO*>(buffer);
    symbol->SizeOfStruct = sizeof(SYMBOL_INFO);
    symbol->MaxNameLen = MAX_SYM_NAME;
    DWORD64 displacement = 0;
    std::string name = SymFromAddr(process, address, &displacement, symbol) != FALSE
                           ? std::string{symbol->Name}
                           : std::string{"?"};
    IMAGEHLP_LINE64 line{};
    line.SizeOfStruct = sizeof(line);
    DWORD column = 0;
    if (SymGetLineFromAddr64(process, address, &column, &line) != FALSE && line.FileName != nullptr)
    {
        std::string file{line.FileName};
        if (const auto slash = file.find_last_of("\\/"); slash != std::string::npos)
            file = file.substr(slash + 1);
        name += " (" + file + ":" + std::to_string(line.LineNumber) + ")";
    }
    else
    {
        HMODULE module = nullptr;
        char path[MAX_PATH]{};
        if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                                   GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                               reinterpret_cast<LPCSTR>(address),
                               &module) != FALSE &&
            GetModuleFileNameA(module, path, MAX_PATH) > 0)
        {
            std::string file{path};
            if (const auto slash = file.find_last_of("\\/"); slash != std::string::npos)
                file = file.substr(slash + 1);
            char offset[24]{};
            std::snprintf(offset,
                          sizeof(offset),
                          "+0x%llx",
                          static_cast<unsigned long long>(address - reinterpret_cast<std::uint64_t>(module)));
            name += " [" + file + offset + "]";
        }
    }
    return name;
}

// DbgHelp is shared by the process: two watchers (the one of the application,
// the one of --verify-lecture) take it in turns. The PDB is loaded for one stop
// only, unless a watcher holds it: kept, it is 200 MB for the whole session,
// and loading it takes about 500 ms.
std::mutex symbolsMutex;
int symbolHolders = 0;

// symbolsMutex held. The PDB beside the executable.
bool loadSymbols()
{
    const auto folder = juce::File::getSpecialLocation(juce::File::currentExecutableFile)
                            .getParentDirectory()
                            .getFullPathName();
    SymSetOptions(SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS | SYMOPT_LOAD_LINES);
    return SymInitialize(GetCurrentProcess(), folder.toRawUTF8(), TRUE) != FALSE;
}

void holdSymbols()
{
    const std::lock_guard<std::mutex> lock{symbolsMutex};
    if (symbolHolders++ == 0)
        static_cast<void>(loadSymbols());
}

void releaseSymbols()
{
    const std::lock_guard<std::mutex> lock{symbolsMutex};
    if (--symbolHolders == 0)
        SymCleanup(GetCurrentProcess());
}

// The stacks of one stop, named; the frames every stack shares marked.
std::string describe(const std::vector<std::vector<std::uint64_t>>& stacks)
{
    std::string text;
    std::map<std::uint64_t, int> seen;
    for (const auto& stack : stacks)
        for (const auto address : stack)
            ++seen[address];
    int index = 0;
    const std::lock_guard<std::mutex> lock{symbolsMutex};
    // Loaded here, nothing is suspended any more.
    const bool loaded = symbolHolders == 0 && loadSymbols();
    for (const auto& stack : stacks)
    {
        text += "\n  pile " + std::to_string(++index) + " :";
        int shown = 0;
        for (const auto address : stack)
        {
            if (shown++ >= framesShown)
                break;
            text +=
                "\n    " + nameOf(address) + (seen[address] == static_cast<int>(stacks.size()) ? " *" : "");
        }
    }
    if (loaded)
        SymCleanup(GetCurrentProcess());
    return text;
}

// The other threads of a stop that never ends, named, a few frames each: where each one waits.
std::string describe(const std::vector<ThreadStack>& threads)
{
    constexpr int framesOfOther = 16;
    std::string text;
    const std::lock_guard<std::mutex> lock{symbolsMutex};
    const bool loaded = symbolHolders == 0 && loadSymbols();
    for (const auto& thread : threads)
    {
        text += "\n  fil " + std::to_string(thread.id) + " :";
        int shown = 0;
        for (const auto address : thread.frames)
        {
            if (shown++ >= framesOfOther)
                break;
            text += "\n    " + nameOf(address);
        }
    }
    if (loaded)
        SymCleanup(GetCurrentProcess());
    return text;
}

bool inExecutable(std::uint64_t address)
{
    HMODULE module = nullptr;
    return GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                                  GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                              reinterpret_cast<LPCSTR>(address),
                              &module) != FALSE &&
           module == GetModuleHandleA(nullptr);
}

// The innermost frame of the executable, by offset: no symbols, a few microseconds.
std::string placeOf(const std::vector<std::uint64_t>& stack)
{
    const auto base = reinterpret_cast<std::uint64_t>(GetModuleHandleA(nullptr));
    for (const auto address : stack)
        if (inExecutable(address))
        {
            char text[48]{};
            std::snprintf(text, sizeof(text), "exe+0x%llx", static_cast<unsigned long long>(address - base));
            return text;
        }
    return "hors de l'exécutable";
}

// The innermost frame of the executable, after the frames of Windows above it, by module and offset:
// the stops of ~100 ms all stood at the dispatch of messages, the place in Windows
// unwritten. No symbols, a few microseconds a frame.
std::string placeWithSystemOf(const std::vector<std::uint64_t>& stack)
{
    constexpr int systemShown = 4;
    std::string text;
    int shown = 0;
    for (const auto address : stack)
    {
        if (inExecutable(address))
            break;
        if (shown++ >= systemShown)
        {
            text += "... < "; // frames left out: the next one is not the direct caller
            break;
        }
        HMODULE module = nullptr;
        char path[MAX_PATH]{};
        const auto length = GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                                                   GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                               reinterpret_cast<LPCSTR>(address),
                                               &module) != FALSE
                                ? GetModuleFileNameA(module, path, MAX_PATH)
                                : 0;
        if (length == 0 || length >= MAX_PATH) // MAX_PATH: the path was cut, its file name wrong
        {
            text += "? < ";
            continue;
        }
        const std::string name{path};
        char offset[24]{};
        std::snprintf(offset,
                      sizeof(offset),
                      "+0x%llx",
                      static_cast<unsigned long long>(address - reinterpret_cast<std::uint64_t>(module)));
        text += name.substr(name.find_last_of("\\/") + 1) + offset + " < ";
    }
    return text + placeOf(stack);
}

// The first frames of a stack, by offset in their module: what a PDB names afterwards.
std::string placesOf(const std::vector<std::uint64_t>& stack, int count)
{
    if (count <= 1)
        return placeWithSystemOf(stack);
    const auto base = reinterpret_cast<std::uint64_t>(GetModuleHandleA(nullptr));
    std::string text;
    for (std::size_t index = 0; index < stack.size() && static_cast<int>(index) < count; ++index)
    {
        char place[48]{};
        if (inExecutable(stack[index]))
            std::snprintf(
                place, sizeof(place), " exe+0x%llx", static_cast<unsigned long long>(stack[index] - base));
        else
            std::snprintf(place, sizeof(place), " 0x%llx", static_cast<unsigned long long>(stack[index]));
        text += place;
    }
    return text;
}

bool symbolsBeside()
{
    return juce::File::getSpecialLocation(juce::File::currentExecutableFile)
        .withFileExtension("pdb")
        .existsAsFile();
}

} // namespace
#endif

void StallWatch::excuse(bool nowExcused) noexcept
{
    if (!nowExcused)
        resumedAtMs.store(juce::Time::getMillisecondCounterHiRes());
    excused.store(nowExcused);
}

void StallWatch::holdWalkForTest(int milliseconds) noexcept
{
#if JUCE_WINDOWS
    walkHeldMs.store(milliseconds);
#else
    static_cast<void>(milliseconds);
#endif
}

void StallWatch::announce(bool nowAnnounced) noexcept
{
    // The wait ends here, whatever the thread does next: without it, a stop that follows the opening
    // in the same turn of the message loop was one stop with it (the first run of --verify-qualite).
    if (!nowAnnounced)
        resumedAtMs.store(juce::Time::getMillisecondCounterHiRes());
    announced.store(nowAnnounced);
}

void StallWatch::profileOpening() noexcept
{
    profiling.store(true);
}

namespace
{
// The opening's profile: each function by the stacks it is in (once per stack), the time they stand for,
// and the functions the thread was in itself.
std::string profileOf(const std::vector<std::vector<std::uint64_t>>& stacks, double spanMs)
{
#if JUCE_WINDOWS
    std::map<std::uint64_t, std::string> names;
    std::map<std::string, int> within;
    std::map<std::string, int> own;
    {
        const std::lock_guard<std::mutex> lock{symbolsMutex};
        const bool loaded = symbolHolders == 0 && loadSymbols();
        for (const auto& stack : stacks)
        {
            std::set<std::string> once;
            for (const auto address : stack)
            {
                auto [found, fresh] = names.try_emplace(address);
                if (fresh)
                {
                    found->second = nameOf(address);
                    if (const auto line = found->second.find(" ("); line != std::string::npos)
                        found->second.resize(line);
                }
                once.insert(found->second);
            }
            for (const auto& name : once)
                ++within[name];
            if (!stack.empty())
                ++own[names[stack.front()]];
        }
        if (loaded)
            SymCleanup(GetCurrentProcess());
    }
    const auto perStack = stacks.empty() ? 0.0 : spanMs / static_cast<double>(stacks.size());
    const auto ranked = [perStack](const std::map<std::string, int>& counts, std::size_t top)
    {
        std::vector<std::pair<int, std::string>> order;
        for (const auto& [name, count] : counts)
            order.emplace_back(count, name);
        std::sort(order.begin(), order.end(), std::greater<>{});
        std::string text;
        for (std::size_t at = 0; at < std::min(top, order.size()); ++at)
            text += "\n  " + std::to_string(static_cast<int>(order[at].first * perStack)) + " ms  " +
                    order[at].second;
        return text;
    };
    return "le profil de l'ouverture, " + std::to_string(stacks.size()) + " piles en " +
           std::to_string(static_cast<int>(spanMs)) + " ms ; dedans :" + ranked(within, 60) +
           "\n le fil lui-même dans :" + ranked(own, 20);
#else
    static_cast<void>(stacks);
    static_cast<void>(spanMs);
    return {};
#endif
}
} // namespace

namespace
{
// Message thread only.
std::array<char, 100> stepText{};
} // namespace

void StallWatch::context(std::string_view what) noexcept
{
    std::snprintf(stepText.data(), stepText.size(), "%.*s", static_cast<int>(what.size()), what.data());
    std::snprintf(contextText.data(), contextText.size(), "%s", stepText.data());
}

void StallWatch::command(std::string_view type) noexcept
{
    std::snprintf(contextText.data(),
                  contextText.size(),
                  "%s%s%.*s",
                  stepText.data(),
                  stepText[0] != '\0' ? " ; " : "",
                  static_cast<int>(type.size()),
                  type.data());
}

StallWatch::Counts StallWatch::counts()
{
    Counts result;
    const std::lock_guard<std::mutex> lock{stopsMutex};
    result.over50 = stopsDropped;
    for (const auto& stop : stops)
    {
        ++result.over50;
        if (stop.ms > 250.0)
            ++result.over250;
        if (stop.ms > result.worstMs)
        {
            result.worstMs = stop.ms;
            result.worstContext = stop.context;
        }
    }
    if (!stops.empty())
    {
        result.lastMs = stops.back().ms;
        result.lastContext = stops.back().context;
    }
    return result;
}

std::string StallWatch::ranked(int top)
{
#if JUCE_WINDOWS
    std::vector<Stop> kept;
    {
        const std::lock_guard<std::mutex> lock{stopsMutex};
        kept = stops;
    }
    struct Held
    {
        int count{0};
        double totalMs{0.0};
        double worstMs{0.0};
        std::string worstContext;
        std::string worstPath; // who called the holder, innermost first
    };
    std::map<std::string, Held> held;
    {
        const std::lock_guard<std::mutex> lock{symbolsMutex};
        const bool named = symbolsBeside() && (symbolHolders > 0 || loadSymbols());
        std::map<std::uint64_t, std::string> names;
        for (const auto& stop : kept)
        {
            // Who holds the thread: the innermost function of Proof's own code; without symbols, the
            // innermost frame of the executable.
            auto holder = placeOf(stop.stack);
            bool innermost = named;
            if (named)
                for (const auto address : stop.stack)
                {
                    auto [found, fresh] = names.try_emplace(address);
                    if (fresh)
                    {
                        found->second = nameOf(address);
                        // Without its line: two stops in one function are one holder.
                        if (const auto line = found->second.find(" ("); line != std::string::npos)
                            found->second.resize(line);
                    }
                    if (found->second.find("daw::") != std::string::npos)
                    {
                        holder = found->second;
                        break;
                    }
                    // None of Proof's own on the stack: the innermost function of the executable.
                    if (innermost && inExecutable(address))
                    {
                        holder = found->second;
                        innermost = false;
                    }
                }
            auto& entry = held[holder];
            ++entry.count;
            entry.totalMs += stop.ms;
            if (stop.ms > entry.worstMs)
            {
                entry.worstMs = stop.ms;
                entry.worstContext = stop.context;
                // The path of its worst stop, Proof's own functions only: the holder alone says where
                // the thread stood, not what asked for it.
                entry.worstPath.clear();
                int shown = 0;
                if (named)
                    for (const auto address : stop.stack)
                    {
                        auto [found, fresh] = names.try_emplace(address);
                        if (fresh)
                        {
                            found->second = nameOf(address);
                            if (const auto line = found->second.find(" ("); line != std::string::npos)
                                found->second.resize(line);
                        }
                        const auto& name = found->second;
                        if (name.find("daw::") != std::string::npos && name != holder && shown < 8)
                            entry.worstPath += (shown++ == 0 ? "" : " < ") + name;
                    }
            }
        }
        if (named && symbolHolders == 0)
            SymCleanup(GetCurrentProcess());
    }
    std::vector<std::pair<std::string, Held>> order{held.begin(), held.end()};
    std::sort(order.begin(),
              order.end(),
              [](const auto& a, const auto& b) { return a.second.totalMs > b.second.totalMs; });
    std::string text;
    for (std::size_t index = 0; index < order.size() && static_cast<int>(index) < top; ++index)
    {
        const auto& [holder, entry] = order[index];
        text += "- " + std::to_string(static_cast<int>(entry.totalMs)) + " ms en " +
                std::to_string(entry.count) + " arrêts, le pire " +
                std::to_string(static_cast<int>(entry.worstMs)) + " ms (" +
                (entry.worstContext.empty() ? std::string{"sans contexte"} : entry.worstContext) + ") : `" +
                holder + "`" + (entry.worstPath.empty() ? std::string{} : " < " + entry.worstPath) + "\n";
    }
    return text;
#else
    static_cast<void>(top);
    return {};
#endif
}

StallWatch::StallWatch(double thresholdMs, bool holdSymbolsWhileAlive, bool keepsStops)
    : juce::Thread("DAW IA guet du fil des messages")
    , native_(std::make_unique<Native>())
    , thresholdMs_(thresholdMs)
    , holdsSymbols_(holdSymbolsWhileAlive)
    , keepsStops_(keepsStops)
{
#if JUCE_WINDOWS
    DuplicateHandle(GetCurrentProcess(),
                    GetCurrentThread(),
                    GetCurrentProcess(),
                    &native_->thread,
                    THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION,
                    FALSE,
                    0);
    if (holdsSymbols_)
        holdSymbols();
#endif
    lastBeatMs_.store(juce::Time::getMillisecondCounterHiRes());
    startTimer(beatMs);
    startThread();
}

StallWatch::~StallWatch()
{
    stopTimer();
    stopThread(2000);
#if JUCE_WINDOWS
    if (holdsSymbols_)
        releaseSymbols();
    if (native_->thread != nullptr)
        CloseHandle(native_->thread);
#endif
}

std::vector<std::string> StallWatch::take()
{
    const std::lock_guard<std::mutex> lock{mutex_};
    return std::exchange(reports_, {});
}

void StallWatch::timerCallback()
{
    lastBeatMs_.store(juce::Time::getMillisecondCounterHiRes());
}

void StallWatch::run()
{
#if JUCE_WINDOWS
    // A look every twentieth of the threshold: 10 ms for --verify-lecture's
    // 200, 100 ms for the application's 2 s.
    const auto lookMs = std::clamp(static_cast<int>(thresholdMs_ / 20.0), 10, 100);
    std::vector<std::vector<std::uint64_t>> stacks;
    double stoppedSince = 0.0;
    double lastSample = 0.0;
    bool saidOngoing = false;
    std::string doing;
    WalkGuard guard;
    double lastLook = juce::Time::getMillisecondCounterHiRes();
    double closingSince = 0.0;
    std::vector<std::vector<std::uint64_t>> profile;
    double profileFrom = 0.0;
    while (!threadShouldExit())
    {
        const auto profilingNow = keepsStops_ && profiling.load();
        wait(profilingNow ? profileMs : lookMs);
        if (profilingNow)
        {
            if (announced.load())
            {
                if (profile.empty())
                    profileFrom = juce::Time::getMillisecondCounterHiRes();
                profile.push_back(walk(native_->thread, guard, 160));
                lastLook = juce::Time::getMillisecondCounterHiRes();
                continue;
            }
            if (!profile.empty())
            {
                profiling.store(false);
                juce::Logger::writeToLog(juce::String::fromUTF8(
                    profileOf(profile, juce::Time::getMillisecondCounterHiRes() - profileFrom).c_str()));
                profile.clear();
                lastLook = juce::Time::getMillisecondCounterHiRes();
                continue;
            }
        }
        // The machine slept, or this thread was not run for a second: what the clock says of the message
        // thread is not a stop of the application (a « stop » of the length of the sleep).
        if (const auto looked = juce::Time::getMillisecondCounterHiRes();
            looked - std::exchange(lastLook, looked) > 1000.0)
        {
            resumedAtMs.store(looked);
            stacks.clear();
            saidOngoing = false;
            continue;
        }
        // Excused read first: excuse(false) sets the moment it resumed, so a beat read after it is the new
        // one.
        const auto isExcused = excused.load();
        const auto now = juce::Time::getMillisecondCounterHiRes();
        // A card's close that does not come back (docs/correctifs/juce-fermeture-carte.patch): the
        // message thread no longer waits for it, so it is no stop; where every thread waits is said once.
        if (keepsStops_)
        {
            if (const auto slow = juce::audioDeviceSlowCloseMs.exchange(0); slow > 0)
                juce::Logger::writeToLog(juce::String::fromUTF8(
                    ("l'ancienne carte fermée en " + std::to_string(slow) + " ms, hors du fil des messages")
                        .c_str()));
            if (juce::audioDevicesClosing.load() == 0)
                closingSince = 0.0;
            else if (closingSince == 0.0)
                closingSince = now;
            else if (now - closingSince > ongoingMs)
            {
                closingSince = std::numeric_limits<double>::max();
                const auto others = walkOthers(native_->thread, guard);
                juce::Logger::writeToLog(
                    juce::String::fromUTF8(("la fermeture de l'ancienne carte attend depuis 3 s, hors du fil "
                                            "des messages ; les fils, " +
                                            std::to_string(others.size()) + " :" + describe(others))
                                               .c_str()));
            }
        }
        // Announced read before the beat: announce(false) sets the beat it ends on.
        const auto threshold = announced.load() ? std::max(thresholdMs_, namedMs) : thresholdMs_;
        const auto beat = std::max(lastBeatMs_.load(), resumedAtMs.load());
        const bool stopped = armed_.load() && !isExcused && now - beat > threshold;
        if (stopped)
        {
            if (stacks.empty())
            {
                stoppedSince = beat;
                doing = contextText.data();
            }
            if (static_cast<int>(stacks.size()) < samplesMax && now - lastSample >= sampleMs)
            {
                stacks.push_back(walk(native_->thread, guard));
                lastSample = now;
            }
            // A stop that may never end (a teardown that hangs) is said while
            // it lasts: the log is all that is left of it.
            if (!saidOngoing && now - stoppedSince > threshold + ongoingMs)
            {
                saidOngoing = true;
                juce::Logger::writeToLog(juce::String::fromUTF8(
                    ("le fil des messages arrêté depuis " +
                     std::to_string(static_cast<int>(now - stoppedSince)) + " ms, toujours ; " +
                     std::to_string(stacks.size()) + " piles" + describe(stacks))
                        .c_str()));
                const auto others = walkOthers(native_->thread, guard);
                juce::Logger::writeToLog(
                    juce::String::fromUTF8(("les autres fils pendant cet arrêt, " +
                                            std::to_string(others.size()) + " :" + describe(others))
                                               .c_str()));
                // Naming loads the PDB, a second of this thread: its own time, not a sleep of the machine.
                lastLook = juce::Time::getMillisecondCounterHiRes();
            }
            continue;
        }
        if (stacks.empty())
            continue;

        // It answers again: the stop, and where it stood. Kept first, and written by offsets unless the
        // symbols are held: naming loads the PDB (500 ms), an installed machine has none, and a watcher busy
        // naming did not see the stop that followed (--verify-qualite). ranked() names.
        const auto lasted = beat - stoppedSince;
        // Excused or disarmed while it was being watched: not a stop.
        if (lasted < thresholdMs_)
        {
            stacks.clear();
            saidOngoing = false;
            continue;
        }
        const auto during = doing.empty() ? std::string{} : " pendant « " + doing + " »";
        if (holdsSymbols_)
        {
            auto text = "le fil des messages arrêté " + std::to_string(static_cast<int>(lasted)) + " ms" +
                        during + " ; " + std::to_string(stacks.size()) + " piles" + describe(stacks);
            juce::Logger::writeToLog(juce::String::fromUTF8(text.c_str()));
            const std::lock_guard<std::mutex> lock{mutex_};
            reports_.push_back(std::move(text));
        }
        else
        {
            juce::Logger::writeToLog(juce::String::fromUTF8(
                ("le fil des messages arrêté " + std::to_string(static_cast<int>(lasted)) + " ms" + during +
                 " ; " + placesOf(stacks.back(), lasted >= namedMs ? framesShown : 1))
                    .c_str()));
        }
        if (keepsStops_)
        {
            const std::lock_guard<std::mutex> lock{stopsMutex};
            // Past the limit the short ones are only counted; a long one is always kept, twice the limit
            // at most: the freeze of the third hour is the one to read.
            if (stops.size() < stopsMax || (lasted > 250.0 && stops.size() < 2 * stopsMax))
                stops.push_back({lasted, doing, stacks.back()});
            else
                ++stopsDropped;
        }
        stacks.clear();
        saidOngoing = false;
    }
#endif
}

} // namespace daw::app
