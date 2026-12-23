// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#ifdef _WIN32 // runChildProcessKilled kills there only; elsewhere the child would end by itself

#include "PersistenceTestSupport.h"
#include "daw/domain/serialization/Json.h"
#include "daw/persistence/ProjectStore.h"

#include <cstdlib>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>

#include "../../tests/CommandFuzzRun.h"
#include <doctest/doctest.h>

// A process killed at a drawn instant while it plays the game of chance on a project, a save now and
// then. Whenever the kill falls, the project reopens, and it is the project of the last step
// the process said it had finished, or of the one after: never a damaged one, never more than the last
// action lost.
//
//   DAW_FUZZ_KILLS, DAW_FUZZ_FIRST: more of them (300 is the target); 8 by default.

using namespace daw::domain;
namespace fuzz = daw::testing::fuzz;
using daw::persistence::ProjectFolder;
using daw::persistence::ProjectStore;
using daw::testing::runChildProcessKilled;
using daw::testing::TemporaryFolder;

namespace
{

struct Session
{
    ProjectState state;
    CommandRegistry registry{CommandRegistry::withBuiltinCommands()};
    CommandBus bus{state, registry};

    [[nodiscard]] std::string snapshot() const { return json::write(state.toValue()); }
};

int fromEnvironment(const char* name, int otherwise)
{
#if defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable : 4996)
#endif
    const auto* text = std::getenv(name);
#if defined(_MSC_VER)
#pragma warning(pop)
#endif
    return text != nullptr && std::atoi(text) > 0 ? std::atoi(text) : otherwise;
}

// The last step the child wrote down in full: a line cut by the kill does not count.
int lastStepSaid(const std::filesystem::path& progress)
{
    std::ifstream file{progress, std::ios::binary};
    const std::string text{std::istreambuf_iterator<char>{file}, std::istreambuf_iterator<char>{}};
    const auto end = text.find_last_of('\n');
    if (end == std::string::npos || end == 0)
        return 0;
    const auto before = text.find_last_of('\n', end - 1);
    return std::atoi(text.substr(before == std::string::npos ? 0 : before + 1).c_str());
}

} // namespace

TEST_CASE("a process killed at any instant leaves a project that reopens with at most the last step lost")
{
    const auto kills = fromEnvironment("DAW_FUZZ_KILLS", 8);
    const auto first = fromEnvironment("DAW_FUZZ_FIRST", 1);
    const int steps = 20000;

    for (int seed = first; seed < first + kills; ++seed)
    {
        CAPTURE(seed);
        TemporaryFolder temporary{"crashfuzz"};
        const auto project = temporary.child("Projet.dawproj");
        const auto progress = temporary.child("progress.txt");

        // From the child's first finished step, 0 to 1.4 s more: the first transactions, then a project
        // that has grown, saves included. Counted from its first step, not from its launch: a loaded
        // machine had not let it take one.
        fuzz::Rng timing{static_cast<std::uint64_t>(seed) * 7919U};
        const auto afterMs = static_cast<int>(timing() % 1400);
        const auto killed = runChildProcessKilled({"--child",
                                                   "fuzz",
                                                   project.string(),
                                                   std::to_string(seed),
                                                   std::to_string(steps),
                                                   progress.string()},
                                                  afterMs,
                                                  progress);
        const auto said = lastStepSaid(progress);
        CAPTURE(afterMs);
        CAPTURE(killed);
        CAPTURE(said);

        Session reopened;
        auto store = ProjectStore::open(ProjectFolder{project});
        REQUIRE_MESSAGE(store.ok(), "the project does not open after the kill");
        const auto report = store.value()->replayInto(reopened.bus);
        REQUIRE_MESSAGE(report.ok(), "the journal does not replay after the kill");
        const auto found = reopened.snapshot();

        // The same steps, here, up to the one the child said, then one more.
        Session expected;
        fuzz::Rng rng{static_cast<std::uint64_t>(seed)};
        const auto types = expected.registry.types();
        for (int step = 0; step < said; ++step)
            fuzz::advance(expected.bus, expected.state, expected.registry, types, rng);
        auto matches = expected.snapshot() == found && expected.bus.undoDepth() == reopened.bus.undoDepth();
        if (!matches)
        {
            fuzz::advance(expected.bus, expected.state, expected.registry, types, rng);
            matches = expected.snapshot() == found && expected.bus.undoDepth() == reopened.bus.undoDepth();
        }
        CHECK_MESSAGE(matches,
                      "the reopened project is neither the one of step "
                          << said << " nor of the next: " << report.value().rows << " rows");
        // A run that did nothing proves nothing; a child that ended by itself was not killed, and one that
        // stopped on an error left a project that reopens for the wrong reason.
        CHECK(said > 0);
        CHECK(killed);
    }
}

#endif
