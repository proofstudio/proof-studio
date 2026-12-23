// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "PluginRack.h"
#include "StallWatch.h"
#include "StemSession.h"
#include "Verification.h"
#include "daw/domain/command/CommandRegistry.h"
#include "daw/domain/commands/PluginCommands.h"
#include "daw/domain/commands/TransportCommands.h"
#include "daw/engine/Isolation.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <tuple>
#include <vector>

#include "../../tests/CommandFuzzRun.h"

#if JUCE_WINDOWS
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
// After windows.h, which they need.
#include <psapi.h>
#include <tlhelp32.h>
#pragma comment(lib, "psapi.lib")
#endif

// --verify-endurance <folder> --heures <h> --graine <n>: hours of
// use of the project it is given (the demonstration), off the screen, in cycles
// of a minute: play, edit by the game of chance and undo, change page, and now
// and then an isolated plugin put and removed, the song separated and refused.
//
// What it proves, from a reading of the process at the end of each cycle:
//   - what grows per hour, by least squares past the warm-up: the private
//     memory, the handles, the GDI objects, the threads;
//   - no plugin host outlives its plugin;
//   - how many blocks the card played late and the hosts lost, per hour.
// What it does not prove: that the project is the same after the game (the
// tests of the game do); the picture on a screen, which this run never takes;
// the transcription, whose model comes from the network. The stops of the
// message thread it counts include its own thirty commands in one go.
// Nothing here is on the audio thread.

namespace daw::app
{
namespace
{

constexpr double cycleSeconds = 60.0;
constexpr double playSeconds = 15.0;
constexpr int editSteps = 30;
constexpr double separationTimeoutMs = 10.0 * 60.0 * 1000.0; // the first one is not in the cache
constexpr double judgedFromMinutes = 30.0;
constexpr double memoryMbPerHour = 5.0;
constexpr double handlesPerHour = 50.0;
constexpr double gdiPerHour = 10.0;

std::string fixed(double value, int decimals = 0)
{
    return juce::String(value, decimals).toStdString();
}

struct Reading
{
    double minutes{0.0};
    double privateMb{0.0};
    int handles{0};
    int gdi{0};
    int user{0};
    int threads{0};
    int hosts{0};
    std::int64_t blocks{0};
    std::int64_t late{0};
    std::int64_t lost{0};
    int over50{0};
    int over250{0};
    // What Tracktion's own UndoManager holds: Proof never uses it, and the projection
    // passes it on every change Tracktion records; one cause looked for in the memory that grows.
    int tracktionUndoUnits{0};
    // Where the memory goes: Proof's own undo stack, what the process heaps commit, and how
    // big the game of chance left the project (its undo does not take everything back).
    std::size_t undoDepth{0};
    double heapsMb{0.0};
    std::size_t tracks{0};
    std::size_t patterns{0};
    std::size_t clips{0};
    // The nodes of the engine's tree (the Edit's ValueTree): what the projection leaves behind.
    int editNodes{0};
};

int nodesOf(const juce::ValueTree& tree)
{
    int count = 1;
    for (const auto& child : tree)
        count += nodesOf(child);
    return count;
}

// The blocks in use in every heap of the process, by size (rounded) : how many, and their bytes. Slow
// (the heaps are locked while walked): only with --endurance-gestes …,tas, a diagnosis, never a measure.
// With the totals that say whether what grows is in use at all: the bytes in use, the free bytes the
// heaps keep committed, what their regions commit, and the private memory the process commits in all.
struct HeapCensus
{
    std::map<std::size_t, std::pair<std::int64_t, std::int64_t>> bySize;
    std::int64_t busy{0};
    std::int64_t free{0};
    std::int64_t freeLarge{0}; // in free blocks of 64 KB or more

    std::int64_t regions{0};
    std::int64_t privateCommitted{0};
};

HeapCensus heapCensus()
{
    HeapCensus census;
#if JUCE_WINDOWS
    std::vector<HANDLE> heaps(256);
    const auto count = std::min<DWORD>(GetProcessHeaps(static_cast<DWORD>(heaps.size()), heaps.data()),
                                       static_cast<DWORD>(heaps.size()));
    for (DWORD at = 0; at < count; ++at)
    {
        if (HeapLock(heaps[at]) == FALSE)
            continue;
        PROCESS_HEAP_ENTRY entry{};
        while (HeapWalk(heaps[at], &entry) != FALSE)
        {
            if ((entry.wFlags & PROCESS_HEAP_REGION) != 0)
            {
                census.regions += static_cast<std::int64_t>(entry.Region.dwCommittedSize);
                continue;
            }
            if ((entry.wFlags & PROCESS_HEAP_UNCOMMITTED_RANGE) != 0)
                continue;
            if ((entry.wFlags & PROCESS_HEAP_ENTRY_BUSY) == 0)
            {
                census.free += static_cast<std::int64_t>(entry.cbData);
                if (entry.cbData >= 65536)
                    census.freeLarge += static_cast<std::int64_t>(entry.cbData);
                continue;
            }
            census.busy += static_cast<std::int64_t>(entry.cbData);
            const auto size = static_cast<std::size_t>(entry.cbData);
            const auto rounded = size <= 1024 ? (size + 15) / 16 * 16
                                 : size <= 65536
                                     ? (size + 255) / 256 * 256
                                     : std::size_t{1} << static_cast<int>(std::ceil(std::log2(size)));
            auto& [blocks, bytes] = census.bySize[rounded];
            ++blocks;
            bytes += static_cast<std::int64_t>(size);
        }
        HeapUnlock(heaps[at]);
    }
    MEMORY_BASIC_INFORMATION region{};
    for (auto* address = static_cast<const char*>(nullptr);
         VirtualQuery(address, &region, sizeof(region)) == sizeof(region);
         address = static_cast<const char*>(region.BaseAddress) + region.RegionSize)
        if (region.State == MEM_COMMIT && region.Type == MEM_PRIVATE)
            census.privateCommitted += static_cast<std::int64_t>(region.RegionSize);
#endif
    return census;
}

// What the heaps of the process commit, the C runtime's among them; the rest of the private memory is
// mapped or allocated outside a heap (images, the graphics driver, the audio buffers).
double heapsCommittedMb()
{
#if JUCE_WINDOWS
    std::vector<HANDLE> heaps(256);
    const auto count = GetProcessHeaps(static_cast<DWORD>(heaps.size()), heaps.data());
    double total = 0.0;
    for (DWORD at = 0; at < std::min<DWORD>(count, static_cast<DWORD>(heaps.size())); ++at)
    {
        HEAP_SUMMARY summary{};
        summary.cb = sizeof(summary);
        if (HeapSummary(heaps[at], 0, &summary) != FALSE)
            total += static_cast<double>(summary.cbCommitted);
    }
    return total / (1024.0 * 1024.0);
#else
    return 0.0;
#endif
}

// What Windows counts for this process, and its plugin hosts alive.
void measureProcess(Reading& reading)
{
#if JUCE_WINDOWS
    const auto self = GetCurrentProcess();
    PROCESS_MEMORY_COUNTERS_EX memory{};
    memory.cb = sizeof(memory);
    if (GetProcessMemoryInfo(self, reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&memory), sizeof(memory)) !=
        FALSE)
        reading.privateMb = static_cast<double>(memory.PrivateUsage) / (1024.0 * 1024.0);
    DWORD handles = 0;
    if (GetProcessHandleCount(self, &handles) != FALSE)
        reading.handles = static_cast<int>(handles);
    reading.gdi = static_cast<int>(GetGuiResources(self, GR_GDIOBJECTS));
    reading.user = static_cast<int>(GetGuiResources(self, GR_USEROBJECTS));

    const auto listed = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD | TH32CS_SNAPPROCESS, 0);
    if (listed == INVALID_HANDLE_VALUE)
        return;
    const auto id = GetCurrentProcessId();
    THREADENTRY32 thread{};
    thread.dwSize = sizeof(thread);
    for (auto more = Thread32First(listed, &thread); more != FALSE; more = Thread32Next(listed, &thread))
        if (thread.th32OwnerProcessID == id)
            ++reading.threads;
    PROCESSENTRY32W process{};
    process.dwSize = sizeof(process);
    for (auto more = Process32FirstW(listed, &process); more != FALSE;
         more = Process32NextW(listed, &process))
        if (process.th32ParentProcessID == id &&
            juce::String(process.szExeFile).equalsIgnoreCase("daw-plugin-host.exe"))
            ++reading.hosts;
    CloseHandle(listed);
#else
    juce::ignoreUnused(reading);
#endif
}

bool processGone(std::uint32_t id)
{
#if JUCE_WINDOWS
    const auto process = OpenProcess(SYNCHRONIZE, FALSE, id);
    if (process == nullptr)
        return true;
    // Exited, its handle still held by someone, it still opens.
    const auto gone = WaitForSingleObject(process, 0) == WAIT_OBJECT_0;
    CloseHandle(process);
    return gone;
#else
    juce::ignoreUnused(id);
    return true;
#endif
}

// Least squares: what `of` gains in an hour over these readings.
double perHour(const std::vector<Reading>& kept, double (*of)(const Reading&))
{
    if (kept.size() < 2)
        return 0.0;
    double meanHours = 0.0;
    double meanValue = 0.0;
    for (const auto& reading : kept)
    {
        meanHours += reading.minutes / 60.0 / static_cast<double>(kept.size());
        meanValue += of(reading) / static_cast<double>(kept.size());
    }
    double covariance = 0.0;
    double variance = 0.0;
    for (const auto& reading : kept)
    {
        const auto hours = reading.minutes / 60.0 - meanHours;
        covariance += hours * (of(reading) - meanValue);
        variance += hours * hours;
    }
    return variance > 0.0 ? covariance / variance : 0.0;
}

struct EnduranceRun
{
    explicit EnduranceRun(std::uint64_t seed)
        : rng{seed}
    {
    }

    domain::CommandRegistry registry{domain::CommandRegistry::withBuiltinCommands()};
    std::vector<std::string> types = registry.types();
    testing::fuzz::Rng rng;

    double startedMs{0.0};
    double cycleFromMs{0.0};

    domain::PluginId hosted{};
    std::vector<domain::PluginId> posed;
    std::uint32_t hostProcess{0};
    bool noEffectSaid{false};

    bool separating{false};
    bool noClipSaid{false};

    std::int64_t lostSeen{0};
    std::vector<Reading> readings;
    std::optional<HeapCensus> censusFrom; // the tenth reading's, past the warm-up
    HeapCensus censusLast;
};

} // namespace

void Verification::buildEndurance()
{
    const auto tokens =
        juce::StringArray::fromTokens(juce::JUCEApplication::getCommandLineParameters(), true);
    const auto after = [&tokens](const char* flag)
    {
        const auto at = tokens.indexOf(flag);
        return at >= 0 && at + 1 < tokens.size() ? tokens[at + 1] : juce::String{};
    };
    const auto asked = after("--heures").getDoubleValue();
    const auto hours = asked > 0.0 ? asked : 0.05;
    const auto seedText = after("--graine");
    const auto seed =
        seedText.isNotEmpty() ? static_cast<std::uint64_t>(seedText.getLargeIntValue()) : std::uint64_t{17};
    const auto cycles = std::max(1, static_cast<int>(std::lround(hours * 3600.0 / cycleSeconds)));
    // One gesture at a time, to find which one makes the memory grow: --endurance-gestes
    // jouer,editer,pages,plugin,stems ; all of them when it is not given.
    const auto gesturesText = after("--endurance-gestes");
    const auto gestures = juce::StringArray::fromTokens(gesturesText, ",", "");
    const auto doing = [&gesturesText, &gestures](const char* gesture)
    { return gesturesText.isEmpty() || gestures.contains(gesture); };

    auto run = std::make_shared<EnduranceRun>(seed);
    const auto sinceMs = [](double fromMs) { return juce::Time::getMillisecondCounterHiRes() - fromMs; };
    const auto hostOf = [this](const domain::PluginId& id) -> std::uint32_t
    {
        for (auto* plugin : edit_.getMasterPluginList().getPlugins())
            if (plugin != nullptr &&
                plugin->state.getProperty("dawDomainPluginId").toString() == juce::String(id.toString()))
                return engine::isolation::hostProcessOf(*plugin);
        return 0;
    };

    add("l'endurance commence",
        [this, run, hours, cycles, seed, gesturesText]
        {
            note(fixed(hours, 2) + " h demandées : " + std::to_string(cycles) + " cycles d'environ " +
                 fixed(cycleSeconds) + " s");
            note("graine du jeu au hasard (--graine) : " + std::to_string(seed));
            note(juce::String::fromUTF8("gestes (--endurance-gestes) : ").toStdString() +
                 (gesturesText.isEmpty() ? std::string{"tous"} : gesturesText.toStdString()));
            report_.add(juce::String::fromUTF8(
                "| min | mémoire privée (Mo) | handles | GDI | USER | fils | hôtes | blocs | en retard | "
                "perdus par les hôtes | arrêts de plus de 50 ms | de plus de 250 ms | "
                "l'annulation de Tracktion (unités) | l'annulation de Proof (entrées) | les tas (Mo) | "
                "pistes | patterns | clips audio | nœuds du moteur |"));
            report_.add("|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|");
            if (audio_ != nullptr)
                audio_->resetTiming();
            run->lostSeen = engine::isolation::lostBlocks();
            run->startedMs = juce::Time::getMillisecondCounterHiRes();
        });

    const auto playing = doing("jouer");
    const auto editing = doing("editer");
    const auto paging = doing("pages");
    const auto hosting = doing("plugin");
    const auto separating = doing("stems");
    // The card lost and reopened, as a Bluetooth headset that goes away does: not in the cycle by default
    // (the memory stepped up each time the card was reopened in an endurance).
    const auto losingCard = gestures.contains("carte");
    const auto census = gestures.contains("tas");
    const auto compacting = gestures.contains("compacter");
    const auto forgetting = gestures.contains("oubli");
    for (int cycle = 0; cycle < cycles; ++cycle)
    {
        const auto name = "cycle " + std::to_string(cycle + 1);

        add(
            name + " : jouer " + fixed(playSeconds) + " s en boucle",
            [this, run, playing]
            {
                run->cycleFromMs = juce::Time::getMillisecondCounterHiRes();
                if (!playing)
                    return;
                static_cast<void>(bus_.execute(std::make_unique<domain::TransportSetLoop>(true, 0.0, 16.0)));
                static_cast<void>(bus_.execute(std::make_unique<domain::TransportSetPosition>(0.0)));
                static_cast<void>(bus_.execute(std::make_unique<domain::TransportPlay>()));
            },
            [run, sinceMs] { return sinceMs(run->cycleFromMs) >= playSeconds * 1000.0; },
            playSeconds * 1000.0 + 5000.0);

        add(name + " : arrêt, puis éditer : " + std::to_string(editSteps) + " pas du jeu au hasard, défaits",
            [this, run, editing]
            {
                static_cast<void>(bus_.execute(std::make_unique<domain::TransportStop>()));
                if (!editing)
                    return;
                const auto before = bus_.undoDepth();
                for (int step = 0; step < editSteps; ++step)
                    testing::fuzz::advance(bus_, state_, run->registry, run->types, run->rng);
                const auto reached = bus_.undoDepth();
                for (auto left = reached > before ? reached - before : std::size_t{0};
                     left > 0 && bus_.canUndo();
                     --left)
                    static_cast<void>(bus_.undo());

                // The game's own undo can go under where the cycle began and bring back a plugin an
                // earlier cycle removed, its host with it.
                const auto& onMaster = state_.master().plugins;
                for (const auto& id : run->posed)
                    if (std::any_of(onMaster.begin(),
                                    onMaster.end(),
                                    [&id](const domain::PluginInstance& instance)
                                    { return instance.id == id; }))
                        static_cast<void>(bus_.execute(std::make_unique<domain::RemovePlugin>(id)));
            });

        for (const auto page : {juce::KeyPress::F10Key, juce::KeyPress::F5Key})
            if (paging)
                add(name + (page == juce::KeyPress::F10Key ? " : les pages, le Mixer (F10)"
                                                           : " : les pages, la toile (F5)"),
                    [this, page] { key(juce::KeyPress{page}); });

        if (hosting && cycle % 3 == 0)
        {
            add(
                name + " : un plugin isolé, un effet VST3 de la personne sur le Master",
                [this, run]
                {
                    run->hosted = domain::PluginId{};
                    std::optional<domain::PluginRef> found;
                    if (rack_ != nullptr)
                        for (const auto& ref : rack_->available())
                            if (ref.format == "VST3" && !rack_->isInstrument(ref) &&
                                (!found.has_value() || ref.name == "ValhallaSupermassive"))
                                found = ref;
                    if (!found.has_value())
                    {
                        if (!run->noEffectSaid)
                            note("aucun effet VST3 sur cette machine : aucun hôte posé ni retiré");
                        run->noEffectSaid = true;
                        return;
                    }
                    domain::PluginInstance instance{};
                    instance.id = domain::PluginId::generate();
                    instance.ref = *found;
                    if (!bus_.execute(
                                 std::make_unique<domain::InsertPlugin>(domain::ProjectState::masterTrackId(),
                                                                        instance,
                                                                        state_.master().plugins.size()))
                             .ok())
                    {
                        check(false, found->name + " sur le Master");
                        return;
                    }
                    run->hosted = instance.id;
                    run->posed.push_back(instance.id);
                },
                [run, hostOf] { return run->hosted.isNil() || hostOf(run->hosted) != 0; },
                30000.0);
            add(
                name + " : le plugin retiré, son hôte s'en va",
                [this, run, hostOf]
                {
                    run->hostProcess = 0;
                    if (run->hosted.isNil())
                        return;
                    run->hostProcess = hostOf(run->hosted);
                    static_cast<void>(bus_.execute(std::make_unique<domain::RemovePlugin>(run->hosted)));
                },
                [run] { return run->hostProcess == 0 || processGone(run->hostProcess); },
                10000.0);
            add(name + " : son hôte est parti",
                [this, run]
                {
                    if (run->hostProcess != 0)
                        check(processGone(run->hostProcess),
                              "le processus hôte " + std::to_string(run->hostProcess) + " n'est plus là");
                });
        }

        // The band filters every verification separates with (Main.cpp, --stems-model fake): no model.
        // Past the first, the stems come from the cache: what is exercised is their laying and its undo.
        if (losingCard)
            add(
                name + " : la carte son perdue, puis rouverte",
                [this]
                {
                    if (output_ != nullptr)
                        output_->loseOutputForTest();
                },
                [this] { return output_ == nullptr || output_->outputName().isNotEmpty(); },
                10000.0);

        if (separating && cycle % 10 == 0)
        {
            add(
                name + " : séparer le premier clip audio du projet",
                [this, run]
                {
                    run->separating = stems_ != nullptr && !state_.audioClips().empty();
                    if (run->separating)
                        stems_->separate(state_.audioClips().front().id, ui::StemHost::Quality::fast);
                    else if (!run->noClipSaid)
                        note("pas de séparateur ou pas de clip audio dans le projet : rien à séparer");
                    run->noClipSaid = run->noClipSaid || !run->separating;
                },
                [this, run] {
                    return !run->separating || stems_->laid() ||
                           stems_->stage() == ui::StemHost::Stage::failed;
                },
                separationTimeoutMs);
            add(name + " : les stems posés, puis refusés",
                [this, run]
                {
                    if (!run->separating)
                        return;
                    check(stems_->stage() != ui::StemHost::Stage::failed,
                          "la séparation aboutit : " + stems_->status());
                    check(stems_->refuse().empty(), "refusés sans phrase : ils étaient le dernier geste");
                });
        }

        add(
            name + " : au repos jusqu'à la minute",
            {},
            [run, sinceMs] { return sinceMs(run->cycleFromMs) >= cycleSeconds * 1000.0; },
            cycleSeconds * 1000.0);

        add(name + " : relevé",
            [this, run, sinceMs, census, compacting, forgetting]
            {
                // …,oubli: Tracktion's own history emptied before each reading. Proof never undoes through
                // it, and Tracktion records there what it changes itself; what it holds is kept alive.
                if (forgetting)
                    edit_.getUndoManager().clearUndoHistory();
#if JUCE_WINDOWS
                // …,compacter: the heaps give back what they hold free before each reading; what still
                // grows is in use, not the heaps' own keeping.
                if (compacting)
                {
                    std::vector<HANDLE> heaps(256);
                    const auto count = GetProcessHeaps(static_cast<DWORD>(heaps.size()), heaps.data());
                    for (DWORD at = 0; at < std::min<DWORD>(count, static_cast<DWORD>(heaps.size())); ++at)
                        static_cast<void>(HeapCompact(heaps[at], 0));
                }
#endif
                if (census)
                {
                    run->censusLast = heapCensus();
                    if (!run->censusFrom.has_value() && run->readings.size() == 9)
                        run->censusFrom = run->censusLast;
                }
                Reading reading{};
                reading.minutes = sinceMs(run->startedMs) / 60000.0;
                measureProcess(reading);
                if (audio_ != nullptr)
                {
                    const auto timing = audio_->timing();
                    reading.blocks = timing.blocks;
                    reading.late = timing.late;
                    audio_->resetTiming();
                }
                const auto lost = engine::isolation::lostBlocks();
                reading.lost = lost - run->lostSeen;
                run->lostSeen = lost;
                const auto stops = StallWatch::counts();
                reading.over50 = stops.over50;
                reading.over250 = stops.over250;
                reading.tracktionUndoUnits = edit_.getUndoManager().getNumberOfUnitsTakenUpByStoredCommands();
                reading.undoDepth = bus_.undoDepth();
                reading.heapsMb = heapsCommittedMb();
                reading.tracks = state_.tracks().size();
                reading.patterns = state_.patterns().size();
                reading.clips = state_.audioClips().size();
                reading.editNodes = nodesOf(edit_.state);
                run->readings.push_back(reading);
                report_.add("| " + juce::String(reading.minutes, 1) + " | " +
                            juce::String(reading.privateMb, 1) + " | " + juce::String(reading.handles) +
                            " | " + juce::String(reading.gdi) + " | " + juce::String(reading.user) + " | " +
                            juce::String(reading.threads) + " | " + juce::String(reading.hosts) + " | " +
                            juce::String(reading.blocks) + " | " + juce::String(reading.late) + " | " +
                            juce::String(reading.lost) + " | " + juce::String(reading.over50) + " | " +
                            juce::String(reading.over250) + " | " + juce::String(reading.tracktionUndoUnits) +
                            " | " + juce::String(static_cast<int>(reading.undoDepth)) + " | " +
                            juce::String(reading.heapsMb, 1) + " | " +
                            juce::String(static_cast<int>(reading.tracks)) + " | " +
                            juce::String(static_cast<int>(reading.patterns)) + " | " +
                            juce::String(static_cast<int>(reading.clips)) + " | " +
                            juce::String(reading.editNodes) + " |");
                // Written as it goes too: a run stopped before its end left nothing.
                static_cast<void>(folder_.getChildFile("releves.md")
                                      .appendText(juce::Time::getCurrentTime().toString(false, true) + " " +
                                                  report_[report_.size() - 1] + "\n"));
            });
    }

    add("la croissance par heure",
        [this, run]
        {
            const auto& all = run->readings;
            if (all.empty())
                return check(false, "au moins un relevé");

            // The warm-up left out: caches fill, pages open for the first time.
            const auto duration = all.back().minutes;
            const auto keptFrom = duration >= 90.0 ? 30.0 : duration / 3.0;
            std::vector<Reading> kept;
            std::copy_if(all.begin(),
                         all.end(),
                         std::back_inserter(kept),
                         [keptFrom](const Reading& reading) { return reading.minutes >= keptFrom; });
            const auto& first = kept.front();
            const auto& last = kept.back();
            const auto memory = perHour(kept, [](const Reading& reading) { return reading.privateMb; });
            const auto handles =
                perHour(kept, [](const Reading& reading) { return static_cast<double>(reading.handles); });
            const auto gdi =
                perHour(kept, [](const Reading& reading) { return static_cast<double>(reading.gdi); });
            const auto threads =
                perHour(kept, [](const Reading& reading) { return static_cast<double>(reading.threads); });

            note(std::to_string(kept.size()) + " relevés gardés sur " + std::to_string(all.size()) +
                 ", depuis la minute " + fixed(keptFrom, 1));
            report_.add(juce::String::fromUTF8(
                "| Mesure | premier relevé gardé | dernier relevé | pente par heure | au plus |"));
            report_.add("|---|---|---|---|---|");
            const auto row =
                [this](const char* what, double atFirst, double atLast, double slope, const char* atMost)
            {
                report_.add("| " + juce::String::fromUTF8(what) + " | " + juce::String(atFirst, 1) + " | " +
                            juce::String(atLast, 1) + " | " + juce::String(slope, 1) + " | " +
                            juce::String::fromUTF8(atMost) + " |");
            };
            row("mémoire privée (Mo)", first.privateMb, last.privateMb, memory, "+5 par heure");
            row("handles", first.handles, last.handles, handles, "+50 par heure");
            row("objets GDI", first.gdi, last.gdi, gdi, "+10 par heure");
            row("fils", first.threads, last.threads, threads, "le dernier ≤ le premier gardé");

            // What grew in the heaps, by size of block, from the tenth reading to the last (…,tas).
            if (run->censusFrom.has_value())
            {
                std::vector<std::tuple<std::int64_t, std::size_t, std::int64_t>> grown; // bytes, size, blocks
                const auto& from = run->censusFrom->bySize;
                for (const auto& [size, now] : run->censusLast.bySize)
                {
                    const auto before = from.find(size);
                    const auto blocks = now.first - (before == from.end() ? 0 : before->second.first);
                    const auto bytes = now.second - (before == from.end() ? 0 : before->second.second);
                    if (bytes > 0)
                        grown.emplace_back(bytes, size, blocks);
                }
                std::sort(grown.begin(), grown.end(), std::greater<>{});
                const auto mb = [](std::int64_t bytes)
                { return juce::String(static_cast<double>(bytes) / (1024.0 * 1024.0), 1); };
                const auto total = [this, &mb](const char* what, std::int64_t before, std::int64_t now)
                {
                    report_.add(juce::String::fromUTF8(what) + " : " + mb(before) + " Mo, puis " + mb(now) +
                                " Mo (" + mb(now - before) + ")");
                };
                const auto& atTenth = *run->censusFrom;
                const auto& atEnd = run->censusLast;
                total("- en usage dans les tas", atTenth.busy, atEnd.busy);
                total("- libre, gardé par les tas", atTenth.free, atEnd.free);
                total("- dont en blocs libres de 64 Ko ou plus", atTenth.freeLarge, atEnd.freeLarge);
                total("- ce que commettent les régions des tas", atTenth.regions, atEnd.regions);
                total("- la mémoire privée commise (VirtualQuery)",
                      atTenth.privateCommitted,
                      atEnd.privateCommitted);
                report_.add(juce::String::fromUTF8(
                    "\n| taille des blocs (octets) | blocs de plus | octets de plus |"));
                report_.add("|---|---|---|");
                for (std::size_t at = 0; at < std::min<std::size_t>(grown.size(), 16); ++at)
                    report_.add("| " + juce::String(static_cast<juce::int64>(std::get<1>(grown[at]))) +
                                " | " + juce::String(static_cast<juce::int64>(std::get<2>(grown[at]))) +
                                " | " + juce::String(static_cast<juce::int64>(std::get<0>(grown[at]))) +
                                " |");
            }

            const auto judged = duration >= judgedFromMinutes;
            const auto judge = [this, judged](bool within, const std::string& what)
            {
                if (judged)
                    check(within, what);
                else
                    note(what + " (moins de " + fixed(judgedFromMinutes) + " min : trop court pour juger)");
            };
            judge(memory <= memoryMbPerHour,
                  "mémoire privée : " + fixed(memory, 1) + " Mo par heure pour +" + fixed(memoryMbPerHour) +
                      " au plus");
            judge(handles <= handlesPerHour,
                  "handles : " + fixed(handles, 1) + " par heure pour +" + fixed(handlesPerHour) +
                      " au plus");
            judge(gdi <= gdiPerHour,
                  "objets GDI : " + fixed(gdi, 1) + " par heure pour +" + fixed(gdiPerHour) + " au plus");
            judge(last.threads <= first.threads,
                  "fils : " + std::to_string(last.threads) + " au dernier relevé pour " +
                      std::to_string(first.threads) + " au premier gardé");
            check(last.hosts == 0, std::to_string(last.hosts) + " hôte de plugin en vie au dernier relevé");

            std::int64_t blocks = 0;
            std::int64_t late = 0;
            std::int64_t lost = 0;
            for (const auto& reading : all)
            {
                blocks += reading.blocks;
                late += reading.late;
                lost += reading.lost;
            }
            const auto hoursRun = std::max(duration, 1.0) / 60.0;
            note("blocs de la carte : " + std::to_string(blocks) + " ; en retard : " + std::to_string(late) +
                 ", soit " + fixed(static_cast<double>(late) / hoursRun, 1) +
                 " par heure ; perdus par les hôtes : " + std::to_string(lost) + ", soit " +
                 fixed(static_cast<double>(lost) / hoursRun, 1) + " par heure");
        });
}

} // namespace daw::app
