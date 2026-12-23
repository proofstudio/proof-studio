// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "CommandFuzz.h"
#include "daw/domain/command/CommandBus.h"
#include "daw/domain/command/CommandRegistry.h"
#include "daw/domain/project/ProjectState.h"
#include "daw/domain/serialization/Json.h"

#include <algorithm>
#include <cstdlib>
#include <map>
#include <string>
#include <vector>

#include <doctest/doctest.h>

// The game of chance: sequences of commands drawn from the registry against the state as it
// is, with undos and redos thrown in, and after every step what the bus promises:
//   - a refused command changes nothing;
//   - an undo gives back the state of before, to the byte, and a redo the state of after;
//   - the state survives its own serialization.
// Every seed is written; a sequence that breaks is cut down to the shortest that still breaks and printed,
// to become a test of its own.
//
//   DAW_FUZZ_SEEDS, DAW_FUZZ_STEPS, DAW_FUZZ_FIRST: more of them, for a night (100 x 2000 is the
//   target); 20 x 400 by default, a few seconds.

using namespace daw::domain;
namespace fuzz = daw::testing::fuzz;

namespace
{

struct Step
{
    enum class Kind
    {
        execute,
        undo,
        redo
    };
    Kind kind{Kind::execute};
    std::string type;
    std::string payload; // JSON
};

std::string describe(const std::vector<Step>& steps)
{
    std::string text;
    for (const auto& step : steps)
        text += step.kind == Step::Kind::undo   ? "\n  undo"
                : step.kind == Step::Kind::redo ? "\n  redo"
                                                : "\n  " + step.type + " " + step.payload;
    return text;
}

struct Session
{
    ProjectState state;
    CommandRegistry registry{CommandRegistry::withBuiltinCommands()};
    CommandBus bus{state, registry};

    [[nodiscard]] std::string snapshot() const { return json::write(state.toValue()); }
};

// One step against the session; what it broke, empty when every promise held.
std::string play(Session& session, const Step& step, std::map<std::string, int>* accepted = nullptr)
{
    const auto before = session.snapshot();
    if (step.kind == Step::Kind::undo)
    {
        if (session.bus.canUndo() && !session.bus.undo().ok())
            return "an undo the bus offered was refused";
        return {};
    }
    if (step.kind == Step::Kind::redo)
    {
        if (session.bus.canRedo() && !session.bus.redo().ok())
            return "a redo the bus offered was refused";
        return {};
    }

    const auto payload = json::read(step.payload);
    if (!payload.ok())
        return "the drawn payload is not JSON";
    auto command = session.registry.create(step.type, payload.value());
    if (!command.ok())
        return session.snapshot() == before ? std::string{}
                                            : "a payload refused by its factory changed the state";
    const bool transient = command.value()->historyPolicy() == HistoryPolicy::transient;
    if (!session.bus.execute(std::move(command).value()).ok())
        return session.snapshot() == before ? std::string{} : "a refused command changed the state";
    if (accepted != nullptr)
        ++(*accepted)[step.type];
    if (transient)
        return {};

    const auto after = session.snapshot();
    if (!session.bus.undo().ok())
        return "the command just applied cannot be undone";
    if (session.snapshot() != before)
        return "undo does not give back the state of before";
    if (!session.bus.redo().ok())
        return "the command just undone cannot be redone";
    if (session.snapshot() != after)
        return "redo does not give back the state of after";

    const auto read = ProjectState::fromValue(session.state.toValue());
    if (!read.ok())
        return "the state does not read back from its own value: " + read.error().message;
    if (json::write(read.value().toValue()) != after)
        return "the state read back from its own value is another state";
    return {};
}

std::string replay(const std::vector<Step>& steps)
{
    Session session;
    for (const auto& step : steps)
        if (auto broken = play(session, step); !broken.empty())
            return broken;
    return {};
}

// The shortest sequence that still breaks the same way: chunks removed, halved until one step.
std::vector<Step> reduce(std::vector<Step> steps, const std::string& broken)
{
    for (auto chunk = steps.size() / 2; chunk >= 1; chunk /= 2)
    {
        for (std::size_t from = 0; from + chunk <= steps.size();)
        {
            auto shorter = steps;
            shorter.erase(shorter.begin() + static_cast<std::ptrdiff_t>(from),
                          shorter.begin() + static_cast<std::ptrdiff_t>(from + chunk));
            if (replay(shorter) == broken)
                steps = std::move(shorter);
            else
                from += chunk;
        }
        if (chunk == 1)
            break;
    }
    return steps;
}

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

} // namespace

TEST_CASE("the fuzz knows every command of the registry")
{
    const auto registry = CommandRegistry::withBuiltinCommands();
    const auto& known = fuzz::knownTypes();
    for (const auto& type : registry.types())
        CHECK_MESSAGE(std::find(known.begin(), known.end(), type) != known.end(), type);
    CHECK(known.size() == registry.types().size());
}

TEST_CASE("random sequences of commands keep every promise of the bus")
{
    const auto seeds = fromEnvironment("DAW_FUZZ_SEEDS", 20);
    const auto count = fromEnvironment("DAW_FUZZ_STEPS", 400);
    const auto first = fromEnvironment("DAW_FUZZ_FIRST", 1);
    const auto types = CommandRegistry::withBuiltinCommands().types();
    std::map<std::string, int> accepted;

    for (int seed = first; seed < first + seeds; ++seed)
    {
        CAPTURE(seed);
        fuzz::Rng rng{static_cast<std::uint64_t>(seed)};
        Session session;
        std::vector<Step> trace;
        std::string broken;
        for (int index = 0; index < count && broken.empty(); ++index)
        {
            Step step;
            const auto dice = rng() % 10;
            if (dice == 0)
                step.kind = Step::Kind::undo;
            else if (dice == 1)
                step.kind = Step::Kind::redo;
            else
            {
                step.type = types[static_cast<std::size_t>(rng() % types.size())];
                const auto payload = fuzz::payloadFor(step.type, session.state, rng);
                if (!payload.has_value())
                    continue;
                step.payload = json::write(*payload);
            }
            trace.push_back(step);
            broken = play(session, step, &accepted);
        }
        if (!broken.empty())
        {
            // The live run and its replay must agree, or the sequence does not depend on its steps alone.
            const auto again = replay(trace);
            const auto shortest = again == broken ? reduce(trace, broken) : trace;
            FAIL_CHECK("seed " << seed << ", " << trace.size() << " steps: " << broken
                               << (again == broken ? "" : " (the replay says: " + again + ")")
                               << "\nreduced to " << shortest.size() << " steps:" << describe(shortest));
        }
    }

    // A command the draw never gets accepted is a command the game does not play.
    for (const auto& type : types)
        CHECK_MESSAGE(accepted[type] > 0, type << " was never accepted in " << seeds << " seeds");
}

// --- what the game found, cut down to its shortest, kept as tests.

namespace
{

// Seed 6: a block cut to play the end of its pattern, then the pattern made shorter
// than where the block starts in it. The state held a block its own rules refused to put back.
std::vector<Step> blockPastItsShortenedPattern()
{
    const auto run = [](const char* type, const char* payload)
    { return Step{Step::Kind::execute, type, payload}; };
    return {
        run("track.add", R"({"name":"Pad","trackId":"46EBPBKNAF6FVG7ABX87FEAR3Y","volumeDb":-23.0})"),
        run("clip.create_midi",
            R"({"clipId":"4RF7X1W5E570K5SQRXV8N4BQK6","lengthBeats":15.5,"startBeats":11.25,)"
            R"("trackId":"46EBPBKNAF6FVG7ABX87FEAR3Y"})"),
        run("placement.trim",
            R"({"offsetBeats":15.0,"placementId":"4RF7X1W5E570K5SQRXV8N4BQK6","startBeats":10.349})"),
        run("pattern.set_length",
            R"({"fixed":false,"lengthBeats":13.25,"patternId":"4RF7X1W5E570K5SQRXV8N4BQK6"})"),
    };
}

} // namespace

TEST_CASE("a block that starts past its shortened pattern still reads back")
{
    CHECK(replay(blockPastItsShortenedPattern()) == "");
}

TEST_CASE("a block that starts past its shortened pattern comes back when its removal is undone")
{
    for (const auto* removal : {R"(placement.remove {"placementId":"4RF7X1W5E570K5SQRXV8N4BQK6"})",
                                R"(pattern.remove {"patternId":"4RF7X1W5E570K5SQRXV8N4BQK6"})"})
    {
        CAPTURE(removal);
        Session session;
        const auto run = [&session](const std::string& type, const std::string& payload) {
            return session.bus.execute(session.registry.create(type, json::read(payload).value()).value())
                .ok();
        };
        for (const auto& step : blockPastItsShortenedPattern())
            REQUIRE(run(step.type, step.payload));
        const auto before = session.snapshot();
        const std::string text{removal};
        REQUIRE(run(text.substr(0, text.find(' ')), text.substr(text.find(' ') + 1)));
        // The person presses Ctrl+Z: the block is back, and the history is not stuck on it.
        CHECK(session.bus.undo().ok());
        CHECK(session.snapshot() == before);
    }
}

// Seed 129 of the long run: the same pattern made shorter, then the block trimmed
// again. The undo of that trim puts back a start past the pattern's end, and was refused.
TEST_CASE("a trim of a block whose pattern was shortened is undone")
{
    const auto run = [](const char* type, const char* payload)
    { return Step{Step::Kind::execute, type, payload}; };
    CHECK(replay({
              run("track.add", R"({"name":"Snare","trackId":"4KED1XQ3QHVRCGY059FV4MQSD2","volumeDb":-13.5})"),
              run("clip.create_midi",
                  R"({"clipId":"7F603VN0DKP9C4EMPM4B7RG7K0","lengthBeats":10.25,"startBeats":31.308,)"
                  R"("trackId":"4KED1XQ3QHVRCGY059FV4MQSD2"})"),
              run("pattern.place",
                  R"({"offsetBeats":5.5,"patternId":"7F603VN0DKP9C4EMPM4B7RG7K0",)"
                  R"("placementId":"6FAKAPTXPD50XMTM5MAG1DFKZJ","repeats":false,"startBeats":17.5})"),
              run("pattern.set_length", R"({"lengthBeats":1.75,"patternId":"7F603VN0DKP9C4EMPM4B7RG7K0"})"),
              run("placement.trim",
                  R"({"offsetBeats":0.75,"placementId":"6FAKAPTXPD50XMTM5MAG1DFKZJ","startBeats":6.75})"),
          }) == "");
}

// Seeds 2711 and 2821 of the long run: an audio clip moved onto the
// line of another track that already holds audio, a saved project that would not open again.
TEST_CASE("an audio clip moved onto the line of another audio track reads back")
{
    const auto run = [](const char* type, const char* payload)
    { return Step{Step::Kind::execute, type, payload}; };
    CHECK(replay({
              run("track.add", R"({"name":"Hats","trackId":"7RYCKD5D7WSRYDREHZ3WWPCBRB","volumeDb":-19.0})"),
              run("audio.place",
                  R"({"clipId":"4WMCXBFGEQKM802890CMW57SEJ","sample":{"blob":{"byteCount":29174,)"
                  R"("digest":"158c3028031e7fe12102fc62545ba4b59585ba9abcb8edc02d89c0b26743eba6"},)"
                  R"("format":"wav","name":"Essai.wav","seconds":0.25},"startBeats":0.0,)"
                  R"("trackId":"7RYCKD5D7WSRYDREHZ3WWPCBRB"})"),
              run("track.add",
                  R"({"insertId":"79W2HCW1AYYZMZVAFMZA0ET90P","name":"Pad",)"
                  R"("trackId":"6KAQB4DSP8X3E7XRJVV6ZP8XFM","volumeDb":-10.0})"),
              run("audio.place",
                  R"({"clipId":"7PCXJMN766P2C735YGD0KZ6BGT","sample":{"blob":{"byteCount":50434,)"
                  R"("digest":"4f138f73bd27e4e30bd9b495a601520dcc361891caaff58bd60abab945457f4b"},)"
                  R"("format":"wav","name":"Essai.wav","seconds":1.5},"startBeats":63.0,)"
                  R"("trackId":"6KAQB4DSP8X3E7XRJVV6ZP8XFM"})"),
              run("audio.move",
                  R"({"clipId":"4WMCXBFGEQKM802890CMW57SEJ","laneId":"6KAQB4DSP8X3E7XRJVV6ZP8XFM",)"
                  R"("startBeats":29.25})"),
          }) == "");
}

// Seed 176: a block moved onto the line of a track that holds audio. The lines are
// not written while they are the ones an old project showed, and the state read its blocks before the
// audio that rebuilds that line.
TEST_CASE("a block on the line of an audio track reads back")
{
    const auto run = [](const char* type, const char* payload)
    { return Step{Step::Kind::execute, type, payload}; };
    CHECK(replay({
              run("track.add",
                  R"({"insertId":"5Q4GDA47EX2NQ85SC2X3DY1T14","name":"Kick",)"
                  R"("trackId":"6E2PF0SJYQ5QV4QVVJBCKR9JWV","volumeDb":-13.0})"),
              run("track.add", R"({"name":"Kick","trackId":"6N758SNHBCHAC5CZ9TC8E6AJD0","volumeDb":-6.5})"),
              run("clip.create_midi",
                  R"({"clipId":"5781Y8XG4DBC1470EDSE5ZYBDH","lengthBeats":7.25,"startBeats":51.0,)"
                  R"("trackId":"6N758SNHBCHAC5CZ9TC8E6AJD0"})"),
              run("audio.place",
                  R"({"clipId":"7HPD96W5P1TRXC9EG1CB5DAMJH","sample":{"blob":{"byteCount":6754,)"
                  R"("digest":"732751ace78777fddabd4bb846248f2dfa67ba48fb587bea29a07b45ea7b9ae7"},)"
                  R"("format":"flac","name":"Essai.flac","seconds":1.75},"startBeats":7.5,)"
                  R"("trackId":"6E2PF0SJYQ5QV4QVVJBCKR9JWV"})"),
              run("placement.move",
                  R"({"laneId":"6E2PF0SJYQ5QV4QVVJBCKR9JWV","placementId":"5781Y8XG4DBC1470EDSE5ZYBDH",)"
                  R"("startBeats":54.75})"),
          }) == "");
}
