// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "PersistenceTestSupport.h"
#include "daw/domain/Tr.h"
#include "daw/domain/command/CommandBus.h"
#include "daw/domain/command/CommandRegistry.h"
#include "daw/domain/commands/CreateMidiClip.h"
#include "daw/domain/commands/LaneCommands.h"
#include "daw/domain/commands/PatternCommands.h"
#include "daw/domain/commands/SampleCommands.h"
#include "daw/domain/commands/TrackCommands.h"
#include "daw/domain/project/ProjectState.h"
#include "daw/domain/serialization/Json.h"
#include "daw/persistence/Database.h"
#include "daw/persistence/ProjectStore.h"

#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include <doctest/doctest.h>

using namespace daw::domain;
using daw::persistence::Database;
using daw::persistence::ProjectFolder;
using daw::persistence::ProjectStore;
using daw::testing::readTextFile;
using daw::testing::runChildProcess;
using daw::testing::TemporaryFolder;

namespace
{

// A project reopened the way the application reopens one: fresh state, fresh
// registry, fresh bus, and the journal replayed into them.
struct Reopened
{
    ProjectState state;
    CommandRegistry registry{CommandRegistry::withBuiltinCommands()};
    CommandBus bus{state, registry};
    std::unique_ptr<ProjectStore> store;

    [[nodiscard]] std::string stateJson() const { return json::write(state.toValue()); }
};

[[nodiscard]] Result<ProjectStore::ReplayReport> reopen(Reopened& session,
                                                        const std::filesystem::path& folder)
{
    auto store = ProjectStore::open(ProjectFolder{folder});
    if (!store)
        return store.error();

    session.store = std::move(store).value();
    return session.store->replayInto(session.bus);
}

} // namespace

TEST_CASE("a project written by another process reopens identical")
{
    TemporaryFolder temporary{"roundtrip"};
    const auto project = temporary.child("Projet.dawproj");
    const auto expectedFile = temporary.child("expected.json");

    REQUIRE(runChildProcess({"--child", "write", project.string(), expectedFile.string()}) == 0);

    // The writing process is gone. Everything from here comes off the disk.
    const auto expected = readTextFile(expectedFile);
    REQUIRE(!expected.empty());

    Reopened session;
    auto report = reopen(session, project);
    REQUIRE(report.ok());
    CHECK(report.value().commands > 0);
    CHECK(report.value().undone == 1);

    CHECK(session.stateJson() == expected);

    // The direction too: written by the other process, read back here.
    REQUIRE(session.state.direction().references.size() == 1);
    CHECK(session.state.direction().references.front().reading.bpm == 121.5);
    CHECK(session.state.direction().corrections.bpm == 120.0);
    CHECK(session.state.direction().amount == 0.8);
}

TEST_CASE("the identifiers come back, not just the shape")
{
    TemporaryFolder temporary{"identifiers"};
    const auto project = temporary.child("Projet.dawproj");
    const auto expectedFile = temporary.child("expected.json");
    REQUIRE(runChildProcess({"--child", "write", project.string(), expectedFile.string()}) == 0);

    Reopened session;
    REQUIRE(reopen(session, project).ok());

    const auto trackId = TrackId::parse("01JBWQ7Z0000000000000TRACK");
    REQUIRE(trackId.ok());
    REQUIRE(session.state.findTrack(trackId.value()) != nullptr);

    const auto clipId = ClipId::parse("01JBWQ7Z0000000000000CL1P0");
    REQUIRE(clipId.ok());
    const auto* clip = session.state.findClip(clipId.value());
    REQUIRE(clip != nullptr);
    CHECK(clip->notes.size() == 4);
}

TEST_CASE("the history still undoes after a reload")
{
    TemporaryFolder temporary{"undo-after-reload"};
    const auto project = temporary.child("Projet.dawproj");
    const auto expectedFile = temporary.child("expected.json");
    REQUIRE(runChildProcess({"--child", "write", project.string(), expectedFile.string()}) == 0);

    Reopened session;
    REQUIRE(reopen(session, project).ok());

    // The last entry of the writing session was a track added by the copilot.
    const auto copilotTrack = TrackId::parse("01JBWQ7Z000000000000TRACK2");
    REQUIRE(copilotTrack.ok());
    REQUIRE(session.state.findTrack(copilotTrack.value()) != nullptr);

    REQUIRE(session.bus.canUndo());
    REQUIRE(session.bus.undo().ok());
    CHECK(session.state.findTrack(copilotTrack.value()) == nullptr);

    REQUIRE(session.bus.redo().ok());
    CHECK(session.state.findTrack(copilotTrack.value()) != nullptr);

    // And the fader sweep is still one entry, not twenty.
    std::size_t undone = 0;
    while (session.bus.canUndo())
    {
        REQUIRE(session.bus.undo().ok());
        ++undone;
    }
    // Two tracks, one clip, four notes, the fader sweep — one entry, not the
    // twenty commands it took — the direction, and a sample with its
    // edit, a kick and a compressor that listens to it.
    // The limiter, the reverb and the echo; the lyrics of three notes; a channel and its piano,
    // one entry. A line silenced. A note that glides.
    CHECK(undone == 21);
}

TEST_CASE("a command that was undone stays in the journal and stays undone")
{
    TemporaryFolder temporary{"undone-stays-undone"};
    const auto project = temporary.child("Projet.dawproj");
    const auto expectedFile = temporary.child("expected.json");
    REQUIRE(runChildProcess({"--child", "write", project.string(), expectedFile.string()}) == 0);

    Reopened session;
    REQUIRE(reopen(session, project).ok());

    // The generator's track was added and undone before the process died.
    const auto generatedTrack = TrackId::parse("01JBWQ7Z000000000000TRACK3");
    REQUIRE(generatedTrack.ok());
    CHECK(session.state.findTrack(generatedTrack.value()) == nullptr);

    // It is not lost, though: it is one redo away, and its row is on disk.
    REQUIRE(session.bus.canRedo());
    REQUIRE(session.bus.redo().ok());
    CHECK(session.state.findTrack(generatedTrack.value()) != nullptr);

    auto database = Database::open(ProjectFolder{project}.databaseFile());
    REQUIRE(database.ok());
    auto undoRows = database.value().queryInt("SELECT count(*) FROM journal WHERE kind = 'undo'");
    REQUIRE(undoRows.ok());
    CHECK(undoRows.value() == 1);
}

TEST_CASE("the provenance of each command is on disk, and queryable")
{
    TemporaryFolder temporary{"provenance"};
    const auto project = temporary.child("Projet.dawproj");
    const auto expectedFile = temporary.child("expected.json");
    REQUIRE(runChildProcess({"--child", "write", project.string(), expectedFile.string()}) == 0);

    auto database = Database::open(ProjectFolder{project}.databaseFile());
    REQUIRE(database.ok());

    auto copilotRows = database.value().queryInt(
        "SELECT count(*) FROM journal WHERE actor = 'copilot' AND kind = 'execute'");
    REQUIRE(copilotRows.ok());
    CHECK(copilotRows.value() == 1);

    auto generatorRows = database.value().queryInt(
        "SELECT count(*) FROM journal WHERE actor = 'generator' AND kind = 'execute'");
    REQUIRE(generatorRows.ok());
    CHECK(generatorRows.value() == 1);

    // The context the copilot acted upon is named by digest, never by value.
    auto statement =
        database.value().prepare("SELECT context_digest, context_bytes FROM journal WHERE actor = 'copilot'");
    REQUIRE(statement.ok());
    auto row = statement.value().step();
    REQUIRE(row.ok());
    REQUIRE(row.value());
    CHECK(statement.value().columnText(0) == std::string(BlobRef::digestLength, 'b'));
    CHECK(statement.value().columnInt(1) == 2048);

    // And the replay gives it back to the bus, not just to SQL.
    Reopened session;
    REQUIRE(reopen(session, project).ok());
    const auto journal = session.bus.journal();
    std::size_t fromCopilot = 0;
    for (const auto& envelope : journal)
    {
        auto parsed = CommandEnvelope::fromValue(envelope);
        REQUIRE(parsed.ok());
        if (parsed.value().origin.actor == Actor::copilot)
        {
            ++fromCopilot;
            REQUIRE(parsed.value().origin.context.has_value());
            CHECK(parsed.value().origin.context->byteCount == 2048);
        }
    }
    CHECK(fromCopilot == 1);
}

TEST_CASE("a fader sweep keeps every value it went through, and replays the merged one")
{
    TemporaryFolder temporary{"coalesced"};
    const auto project = temporary.child("Projet.dawproj");
    const auto expectedFile = temporary.child("expected.json");
    REQUIRE(runChildProcess({"--child", "write", project.string(), expectedFile.string()}) == 0);

    auto database = Database::open(ProjectFolder{project}.databaseFile());
    REQUIRE(database.ok());

    auto coalesced = database.value().queryInt("SELECT count(*) FROM journal WHERE kind = 'coalesce'");
    REQUIRE(coalesced.ok());
    CHECK(coalesced.value() == 19); // twenty frames, one execute and nineteen merges

    Reopened session;
    REQUIRE(reopen(session, project).ok());

    const auto trackId = TrackId::parse("01JBWQ7Z0000000000000TRACK");
    REQUIRE(trackId.ok());
    auto volume = session.state.trackVolume(trackId.value());
    REQUIRE(volume.ok());
    CHECK(volume.value() == doctest::Approx(-0.25 * 19.0)); // the last value of the sweep
}

TEST_CASE("a project is a folder: a database, blobs, and nothing left open")
{
    TemporaryFolder temporary{"folder"};
    const auto project = temporary.child("Projet.dawproj");
    const auto expectedFile = temporary.child("expected.json");
    REQUIRE(runChildProcess({"--child", "write", project.string(), expectedFile.string()}) == 0);

    const ProjectFolder folder{project};
    CHECK(std::filesystem::exists(folder.databaseFile()));
    CHECK(std::filesystem::is_directory(folder.blobsFolder()));
    CHECK(folder.name() == "Projet");

    // The write-ahead log is checkpointed away on close, so what is copied is
    // the whole project and not a database missing its last commands.
    CHECK(!std::filesystem::exists(project / "project.db-wal"));

    // Copied whole, it opens and replays the same way.
    const auto copy = temporary.child("Copie.dawproj");
    std::filesystem::copy(project, copy, std::filesystem::copy_options::recursive);

    Reopened fromCopy;
    REQUIRE(reopen(fromCopy, copy).ok());
    CHECK(fromCopy.stateJson() == readTextFile(expectedFile));
}

// Seeds 2711 and 2821 of the command fuzz: an audio clip moved onto the line of another track
// that holds audio. ProjectState::fromValue refused that state; a project on disk is its journal, replayed,
// and reopens whole: what an earlier version saved in that state opens.
TEST_CASE("an audio clip moved onto the line of another audio track reopens")
{
    TemporaryFolder temporary{"audio-lane"};
    const auto project = temporary.child("Projet.dawproj");
    std::string expected;
    {
        auto store = ProjectStore::open(ProjectFolder{project});
        REQUIRE(store.ok());
        ProjectState state;
        auto registry = CommandRegistry::withBuiltinCommands();
        CommandBus bus{state, registry};
        store.value()->startRecording(bus);
        const std::vector<std::pair<const char*, const char*>> steps{
            {"track.add", R"({"name":"Hats","trackId":"7RYCKD5D7WSRYDREHZ3WWPCBRB","volumeDb":-19.0})"},
            {"audio.place",
             R"({"clipId":"4WMCXBFGEQKM802890CMW57SEJ","sample":{"blob":{"byteCount":29174,)"
             R"("digest":"158c3028031e7fe12102fc62545ba4b59585ba9abcb8edc02d89c0b26743eba6"},)"
             R"("format":"wav","name":"Essai.wav","seconds":0.25},"startBeats":0.0,)"
             R"("trackId":"7RYCKD5D7WSRYDREHZ3WWPCBRB"})"},
            {"track.add",
             R"({"insertId":"79W2HCW1AYYZMZVAFMZA0ET90P","name":"Pad","trackId":"6KAQB4DSP8X3E7XRJVV6ZP8XFM",)"
             R"("volumeDb":-10.0})"},
            {"audio.place",
             R"({"clipId":"7PCXJMN766P2C735YGD0KZ6BGT","sample":{"blob":{"byteCount":50434,)"
             R"("digest":"4f138f73bd27e4e30bd9b495a601520dcc361891caaff58bd60abab945457f4b"},)"
             R"("format":"wav","name":"Essai.wav","seconds":1.5},"startBeats":63.0,)"
             R"("trackId":"6KAQB4DSP8X3E7XRJVV6ZP8XFM"})"},
            {"audio.move",
             R"({"clipId":"4WMCXBFGEQKM802890CMW57SEJ","laneId":"6KAQB4DSP8X3E7XRJVV6ZP8XFM","startBeats":29.25})"},
        };
        for (const auto& [type, payload] : steps)
        {
            auto command = registry.create(type, json::read(payload).value());
            REQUIRE(command.ok());
            REQUIRE(bus.execute(std::move(command).value()).ok());
        }
        expected = json::write(state.toValue());
        store.value()->stopRecording();
        REQUIRE(store.value()->close().ok());
    }

    Reopened session;
    auto report = reopen(session, project);
    REQUIRE(report.ok());
    CHECK(report.value().commands == 5);
    CHECK(session.stateJson() == expected);
}

TEST_CASE("a large project reopens, and the journal is what carries it")
{
    TemporaryFolder temporary{"large"};
    const auto project = temporary.child("Gros.dawproj");
    const auto expectedFile = temporary.child("expected.json");

    constexpr int noteCount = 5000;
    REQUIRE(
        runChildProcess(
            {"--child", "write-large", project.string(), expectedFile.string(), std::to_string(noteCount)}) ==
        0);

    const auto started = std::chrono::steady_clock::now();
    Reopened session;
    auto report = reopen(session, project);
    const auto elapsed = std::chrono::steady_clock::now() - started;

    REQUIRE(report.ok());
    CHECK(report.value().commands == noteCount + 2);
    CHECK(session.stateJson() == readTextFile(expectedFile));

    MESSAGE("reopened " << report.value().commands << " commands in "
                        << std::chrono::duration_cast<std::chrono::milliseconds>(elapsed).count() << " ms");

    // Not a performance budget, a sanity rail: a minute would mean the replay
    // is quadratic in the number of commands, which is a design failure and
    // not a slow machine.
    CHECK(std::chrono::duration_cast<std::chrono::seconds>(elapsed).count() < 60);
}

TEST_CASE("a truncated database is refused, and refuses in one piece")
{
    TemporaryFolder temporary{"truncated"};
    const auto project = temporary.child("Projet.dawproj");
    const auto expectedFile = temporary.child("expected.json");
    REQUIRE(runChildProcess({"--child", "write", project.string(), expectedFile.string()}) == 0);

    const auto databaseFile = ProjectFolder{project}.databaseFile();
    const auto size = std::filesystem::file_size(databaseFile);
    REQUIRE(size > 4096);
    std::filesystem::resize_file(databaseFile, size / 2);

    Reopened session;
    auto report = reopen(session, project);
    REQUIRE(!report.ok());
    CHECK(report.error().code == ErrorCode::storageError);
    CHECK(!report.error().message.empty());
}

TEST_CASE("a file that is not a database is refused, not guessed at")
{
    TemporaryFolder temporary{"corrupt"};
    const auto project = temporary.child("Projet.dawproj");
    REQUIRE(ProjectFolder::createOrOpen(project).ok());

    const auto databaseFile = ProjectFolder{project}.databaseFile();
    REQUIRE(daw::testing::writeTextFile(databaseFile, std::string(8192, 'x')));

    auto store = ProjectStore::open(ProjectFolder{project});
    REQUIRE(!store.ok());
    CHECK(store.error().code == ErrorCode::storageError);
}

TEST_CASE("a project written by a newer build is refused instead of half-read")
{
    TemporaryFolder temporary{"from-the-future"};
    const auto project = temporary.child("Futur.dawproj");

    {
        auto store = ProjectStore::open(ProjectFolder{project});
        REQUIRE(store.ok());
        CHECK(store.value()->versionOnDisk() == ProjectStore::schemaVersion);
        CHECK(!store.value()->projectId().empty());
        REQUIRE(store.value()->close().ok());
    }

    auto database = Database::open(ProjectFolder{project}.databaseFile());
    REQUIRE(database.ok());
    REQUIRE(database.value().execute("UPDATE meta SET value = '99' WHERE key = 'schema_version'").ok());
    REQUIRE(database.value().checkpointAndClose().ok());

    auto store = ProjectStore::open(ProjectFolder{project});
    REQUIRE(!store.ok());
    CHECK(store.error().code == ErrorCode::storageError);
    CHECK(store.error().message.find("newer version") != std::string::npos);
}

TEST_CASE("a project written before patterns existed reopens as patterns, and is measured")
{
    TemporaryFolder temporary{"legacy-pattern"};
    const auto project = temporary.child("Beat un.dawproj");

    // Written by another process, on schema 3, with the payloads a build of
    // the first builds wrote. The writer is gone before anything below
    // runs: everything from here comes off the disk.
    REQUIRE(runChildProcess({"--child", "write-legacy", project.string()}) == 0);

    const auto startedAt = std::chrono::steady_clock::now();

    Reopened session;
    auto report = reopen(session, project);
    REQUIRE(report.ok());

    const auto elapsed =
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - startedAt);

    MESSAGE("réouverture et migration 3 -> 5 : " << elapsed.count() << " ms pour " << report.value().rows
                                                 << " lignes");

    // The file really was one version behind, and really was migrated.
    CHECK(session.store->versionOnDisk() == ProjectStore::schemaVersion);
    CHECK(ProjectStore::schemaVersion == 19);

    const auto clipId = ClipId::parse("01JBWQ7Z0000000000000CL1P0").value();
    const auto trackId = TrackId::parse("01JBWQ7Z0000000000000TRACK").value();

    // What clip.create_midi wrote is read as a pattern of one row, laid where
    // the clip started. Nothing in the journal said "pattern": the two
    // identifiers come from the clip's own bytes.
    const auto patternId = ProjectState::patternIdForClip(clipId);
    const auto* pattern = session.state.findPattern(patternId);
    REQUIRE(pattern != nullptr);
    CHECK(pattern->lengthBeats == doctest::Approx(4.0));
    REQUIRE(pattern->clips.size() == 1);
    CHECK(pattern->clips.front().id == clipId);
    CHECK(pattern->clips.front().trackId == trackId);
    CHECK(pattern->clips.front().notes.size() == 4);

    REQUIRE(session.state.placementsOf(patternId).size() == 1);
    CHECK(session.state.placementsOf(patternId).front()->startBeats == doctest::Approx(8.0));

    // The history came back too: the notes undo one by one, and the clip that
    // held them takes its pattern and its placement with it.
    CHECK(session.bus.undoDepth() == 6); // track, clip, four notes
    for (int index = 0; index < 4; ++index)
        REQUIRE(session.bus.undo().ok());

    CHECK(session.state.findClip(clipId)->notes.empty());

    REQUIRE(session.bus.undo().ok());
    CHECK(session.state.patterns().empty());
    CHECK(session.state.arrangement().empty());
}

TEST_CASE("the payload of clip.create_midi is the one older builds wrote")
{
    // The migration rests on one fact, so the fact is pinned rather than
    // assumed: the command kept its payload, and only what it means changed.
    // A key added here would silently break every journal of the first eight
    // weeks, and this is the test that would say so.
    ProjectState state;
    const auto trackId = TrackId::generate();
    const auto clipId = ClipId::generate();

    Track track{};
    track.id = trackId;
    track.name = "Kick";
    REQUIRE(state.addTrack(track).ok());

    const CreateMidiClip command{trackId, clipId, 8.0, 4.0};
    const auto payload = command.payload();

    const auto* members = payload.asObject();
    REQUIRE(members != nullptr);
    CHECK(members->size() == 4);
    CHECK(payload.stringAt("trackId").value() == trackId.toString());
    CHECK(payload.stringAt("clipId").value() == clipId.toString());
    CHECK(payload.doubleAt("startBeats").value() == doctest::Approx(8.0));
    CHECK(payload.doubleAt("lengthBeats").value() == doctest::Approx(4.0));
}

TEST_CASE("an empty project gets a schema, an identity, and no rows")
{
    TemporaryFolder temporary{"empty"};
    const auto project = temporary.child("Vide.dawproj");

    auto store = ProjectStore::open(ProjectFolder{project});
    REQUIRE(store.ok());
    CHECK(store.value()->rowCount() == 0);

    const auto identity = store.value()->projectId();
    REQUIRE(store.value()->close().ok());

    // Reopening does not migrate again, and does not change who the project is.
    auto again = ProjectStore::open(ProjectFolder{project});
    REQUIRE(again.ok());
    CHECK(again.value()->projectId() == identity);
    CHECK(again.value()->versionOnDisk() == ProjectStore::schemaVersion);
}

TEST_CASE("rows written by a build that knew nothing of provenance replay as user")
{
    TemporaryFolder temporary{"envelope-v1"};
    const auto project = temporary.child("Ancien.dawproj");

    {
        auto store = ProjectStore::open(ProjectFolder{project});
        REQUIRE(store.ok());
        REQUIRE(store.value()->close().ok());
    }

    // What a v1 build would have left: an envelope version of 1, and an actor
    // column that only ever held "user" because nothing else existed.
    auto database = Database::open(ProjectFolder{project}.databaseFile());
    REQUIRE(database.ok());
    REQUIRE(database.value()
                .execute("INSERT INTO journal (kind, command_id, at_micros, actor, type, payload, "
                         "envelope_version) VALUES ('execute','01JBWQ7Z0000000000000TRACK',1758182400123456,"
                         "'user','track.add','{\"name\":\"Ancienne\",\"trackId\":"
                         "\"01JBWQ7Z0000000000000TRACK\",\"volumeDb\":0.0}',1)")
                .ok());
    REQUIRE(database.value().checkpointAndClose().ok());

    Reopened session;
    auto report = reopen(session, project);
    REQUIRE(report.ok());
    CHECK(report.value().commands == 1);

    const auto journal = session.bus.journal();
    REQUIRE(journal.size() == 1);
    auto envelope = CommandEnvelope::fromValue(journal.front());
    REQUIRE(envelope.ok());
    CHECK(envelope.value().origin.actor == Actor::user);
}

TEST_CASE("a project left at schema 1 is migrated, with its rows intact")
{
    TemporaryFolder temporary{"migration"};
    const auto project = temporary.child("Ancien.dawproj");
    const auto expectedFile = temporary.child("expected.json");
    REQUIRE(runChildProcess({"--child", "write", project.string(), expectedFile.string()}) == 0);

    // Put the project back where a build that only knew version 1 would have
    // left it: the index of version 2 gone, the version number with it.
    {
        auto database = Database::open(ProjectFolder{project}.databaseFile());
        REQUIRE(database.ok());
        REQUIRE(database.value().execute("DROP INDEX IF EXISTS journal_by_actor").ok());
        REQUIRE(database.value().execute("UPDATE meta SET value = '1' WHERE key = 'schema_version'").ok());
        REQUIRE(database.value().checkpointAndClose().ok());
    }

    // Opening migrates it, in one step, without touching a single row.
    Reopened session;
    auto report = reopen(session, project);
    REQUIRE_MESSAGE(report.ok(), report.error().message);
    CHECK(session.store->versionOnDisk() == ProjectStore::schemaVersion);
    CHECK(session.stateJson() == readTextFile(expectedFile));

    auto database = Database::open(ProjectFolder{project}.databaseFile());
    REQUIRE(database.ok());

    auto version = database.value().queryInt("SELECT CAST(value AS INTEGER) FROM meta "
                                             "WHERE key = 'schema_version'");
    REQUIRE(version.ok());
    CHECK(version.value() == ProjectStore::schemaVersion);

    auto index = database.value().queryInt("SELECT count(*) FROM sqlite_master "
                                           "WHERE type = 'index' AND name = 'journal_by_actor'");
    REQUIRE(index.ok());
    CHECK(index.value() == 1);

    // And the identity of the project is not re-engendered by a migration: it
    // is still the same project.
    auto identity = database.value().prepare("SELECT value FROM meta WHERE key = 'project_id'");
    REQUIRE(identity.ok());
    auto row = identity.value().step();
    REQUIRE(row.ok());
    REQUIRE(row.value());
    CHECK(identity.value().columnText(0) == session.store->projectId());
}

TEST_CASE("a copy of an open project holds what its write-ahead log holds, and its other files")
{
    // « Enregistrer sous »: the folder was copied file by
    // file while SQLite held it open, -wal and -shm included; from a network
    // share the copy failed. SQLite now writes the copy itself.
    TemporaryFolder temporary{"copy"};
    const auto project = temporary.child("Projet.dawproj");
    const auto copy = temporary.child("Copie.dawproj");

    std::string expected;
    {
        auto store = ProjectStore::open(ProjectFolder{project});
        REQUIRE(store.ok());
        ProjectState state;
        const auto registry = CommandRegistry::withBuiltinCommands();
        CommandBus bus{state, registry};
        store.value()->startRecording(bus);
        REQUIRE(bus.execute(std::make_unique<AddTrack>(TrackId::generate(), "Piste", 0.0)).ok());
        REQUIRE(bus.execute(std::make_unique<AddTrack>(TrackId::generate(), "Basse", 0.0)).ok());
        expected = json::write(state.toValue());

        // The rows are in the write-ahead log, not yet in project.db.
        REQUIRE(std::filesystem::file_size(project / "project.db-wal") > 0);
        std::filesystem::create_directories(project / "blobs" / "ab");
        {
            std::ofstream{project / "blobs" / "ab" / "cdef"} << "son";
        }

        REQUIRE(store.value()->copyTo(copy).ok());
        CHECK_FALSE(store.value()->copyTo(copy).ok()); // never over a folder that exists
        store.value()->stopRecording();
        REQUIRE(store.value()->close().ok());
    }

    CHECK_FALSE(std::filesystem::exists(copy / "project.db-wal"));
    CHECK(std::filesystem::exists(copy / "blobs" / "ab" / "cdef"));
    Reopened session;
    REQUIRE(reopen(session, copy).ok());
    CHECK(session.stateJson() == expected);
    CHECK(session.state.tracks().size() == 2);
}

TEST_CASE(
    "tidying moves to the bin what nothing names, keeps what an undone command or this session may name")
{
    // « Ranger le projet ».
    TemporaryFolder temporary{"tidy"};
    const auto project = temporary.child("Projet.dawproj");
    const auto blob = [&project](char letter, bool old)
    {
        const auto digest = std::string(64, letter);
        const auto file = project / "blobs" / digest.substr(0, 2) / digest;
        std::filesystem::create_directories(file.parent_path());
        {
            std::ofstream{file} << "son";
        }
        if (old)
            std::filesystem::last_write_time(
                file, std::filesystem::file_time_type::clock::now() - std::chrono::hours{2});
        return std::make_pair(digest, file);
    };

    auto store = ProjectStore::open(ProjectFolder{project});
    REQUIRE(store.ok());
    ProjectState state;
    const auto registry = CommandRegistry::withBuiltinCommands();
    CommandBus bus{state, registry};
    store.value()->startRecording(bus);

    const auto [named, namedFile] = blob('a', true);    // laid, then undone: Ctrl+Y brings it back
    const auto [orphan, orphanFile] = blob('b', true);  // nothing names it: a take abandoned
    const auto [recent, recentFile] = blob('c', false); // this session's: maybe about to be named
    const auto track = TrackId::generate();
    REQUIRE(bus.execute(std::make_unique<AddTrack>(track, "Voix", 0.0)).ok());
    SampleRef sample{};
    sample.blob.digest = named;
    sample.blob.byteCount = 3;
    sample.name = "Voix.wav";
    sample.format = "wav";
    sample.seconds = 1.0;
    REQUIRE(bus.execute(std::make_unique<PlaceAudio>(AudioClipId::generate(), track, sample, 0.0)).ok());
    REQUIRE(bus.undo().ok());

    const auto sessionStart = std::filesystem::file_time_type::clock::now() - std::chrono::minutes{1};
    const auto found = store.value()->untidy(sessionStart);
    REQUIRE(found.ok());
    REQUIRE(found.value().files.size() == 1);
    CHECK(found.value().files.front() == orphanFile);
    CHECK(found.value().bytes == 3);

    const auto moved = store.value()->tidy(sessionStart);
    REQUIRE(moved.ok());
    CHECK(moved.value() == 1);
    CHECK_FALSE(std::filesystem::exists(orphanFile));
    CHECK(std::filesystem::exists(namedFile));
    CHECK(std::filesystem::exists(recentFile));

    // The next opening empties the bin, but for a file a row names again:
    // put back where the store looks for it.
    const auto bin = project / "blobs" / ".corbeille" / "plus-tot";
    std::filesystem::create_directories(bin);
    std::filesystem::rename(namedFile, bin / named);
    const auto emptied = store.value()->emptyBin();
    REQUIRE(emptied.ok());
    CHECK(emptied.value() == 1); // the orphan
    CHECK(std::filesystem::exists(namedFile));
    CHECK_FALSE(std::filesystem::exists(project / "blobs" / ".corbeille"));
    store.value()->stopRecording();
    REQUIRE(store.value()->close().ok());
}

TEST_CASE("saving empties the write-ahead log without closing the project")
{
    TemporaryFolder temporary{"save"};
    const auto project = temporary.child("Projet.dawproj");

    auto store = ProjectStore::open(ProjectFolder{project});
    REQUIRE(store.ok());

    ProjectState state;
    const auto registry = CommandRegistry::withBuiltinCommands();
    CommandBus bus{state, registry};
    store.value()->startRecording(bus);

    const auto trackId = TrackId::generate();
    REQUIRE(bus.execute(std::make_unique<AddTrack>(trackId, "Piste", 0.0)).ok());

    const auto walFile = project / "project.db-wal";
    REQUIRE(std::filesystem::exists(walFile));
    CHECK(std::filesystem::file_size(walFile) > 0);

    // The log is emptied into the database file, not deleted: the file itself
    // only goes when the last connection closes.
    REQUIRE(store.value()->save().ok());
    CHECK(std::filesystem::file_size(walFile) == 0);

    // Still open, still recording: a save is not a close.
    REQUIRE(bus.execute(std::make_unique<AddTrack>(TrackId::generate(), "Autre", 0.0)).ok());
    CHECK(store.value()->rowCount() == 2);

    // And the copy taken right after the save carries both commands once the
    // second one has been saved too.
    REQUIRE(store.value()->save().ok());
    const auto copy = temporary.child("Copie.dawproj");
    std::filesystem::copy(project, copy, std::filesystem::copy_options::recursive);

    Reopened session;
    auto report = reopen(session, copy);
    REQUIRE(report.ok());
    CHECK(report.value().commands == 2);
}

TEST_CASE("a coalesced row that follows nothing is a malformed journal, and says so")
{
    TemporaryFolder temporary{"orphan-coalesce"};
    const auto project = temporary.child("Bancal.dawproj");

    {
        auto store = ProjectStore::open(ProjectFolder{project});
        REQUIRE(store.ok());
        REQUIRE(store.value()->close().ok());
    }

    auto database = Database::open(ProjectFolder{project}.databaseFile());
    REQUIRE(database.ok());
    REQUIRE(database.value()
                .execute("INSERT INTO journal (kind, command_id, at_micros, actor, type, payload, "
                         "envelope_version) VALUES ('coalesce','01JBWQ7Z0000000000000TRACK',17581824001234,"
                         "'user','track.add','{\"name\":\"Orpheline\",\"trackId\":"
                         "\"01JBWQ7Z0000000000000TRACK\",\"volumeDb\":0.0}',2)")
                .ok());
    REQUIRE(database.value().checkpointAndClose().ok());

    Reopened session;
    auto report = reopen(session, project);
    REQUIRE(!report.ok());
    CHECK(report.error().code == ErrorCode::storageError);
}

TEST_CASE("a group reopens as one entry, and one Ctrl+Z")
{
    TemporaryFolder temporary{"group"};
    const auto project = temporary.child("Projet.dawproj");
    REQUIRE(runChildProcess({"--child", "write-group", project.string()}) == 0);

    // Three commands were written, and the last two shared a group.
    auto database = Database::open(ProjectFolder{project}.databaseFile());
    REQUIRE(database.ok());

    auto rows = database.value().queryInt("SELECT count(*) FROM journal WHERE kind = 'execute'");
    REQUIRE(rows.ok());
    CHECK(rows.value() == 3);

    auto grouped = database.value().queryInt("SELECT count(*) FROM journal WHERE group_id IS NOT NULL");
    REQUIRE(grouped.ok());
    CHECK(grouped.value() == 2);

    auto distinctGroups =
        database.value().queryInt("SELECT count(DISTINCT group_id) FROM journal WHERE group_id IS NOT NULL");
    REQUIRE(distinctGroups.ok());
    CHECK(distinctGroups.value() == 1);
    REQUIRE(database.value().checkpointAndClose().ok());

    Reopened session;
    auto report = reopen(session, project);
    REQUIRE_MESSAGE(report.ok(), report.error().message);
    CHECK(report.value().commands == 3);

    const auto groupedTrack = TrackId::parse("01JBWQ7Z000000000000TRACK4");
    REQUIRE(groupedTrack.ok());
    const auto pluginId = PluginId::parse("01JBWQ7Z00000000000PG1N000");
    REQUIRE(pluginId.ok());
    REQUIRE(session.state.findTrack(groupedTrack.value()) != nullptr);
    REQUIRE(session.state.findPlugin(pluginId.value()) != nullptr);

    // Two entries, not three: the group came back as one.
    CHECK(session.bus.undoDepth() == 2);

    REQUIRE(session.bus.undo().ok());
    CHECK(session.state.findTrack(groupedTrack.value()) == nullptr);
    CHECK(session.state.findPlugin(pluginId.value()) == nullptr);
    CHECK(session.bus.undoDepth() == 1);

    // And the label the user's sentence left is still there, in the journal
    // the panel is rebuilt from.
    const auto journal = session.bus.journal();
    REQUIRE(journal.size() == 1);
    REQUIRE(session.bus.redo().ok());

    const auto restored = session.bus.journal();
    REQUIRE(restored.size() == 3);
    auto envelope = CommandEnvelope::fromValue(restored.back());
    REQUIRE(envelope.ok());
    REQUIRE(envelope.value().group.has_value());
    CHECK(envelope.value().group->label == "ajoute une piste Basse et mets-y Vital");
}

TEST_CASE("a project of the first builds reopens under the playlist, takes its verbs, and reopens again")
{
    TemporaryFolder temporary{"arrangement"};
    const auto project = temporary.child("Beat deux.dawproj");
    const auto dumped = temporary.child("dumped.json");

    // Two builds that are gone: an earlier one wrote a clip on schema 3, an earlier one
    // opened it, migrated it, and let the rack add a pattern of its own.
    REQUIRE(runChildProcess({"--child", "write-legacy", project.string()}) == 0);
    REQUIRE(runChildProcess({"--child", "extend-as-rack", project.string()}) == 0);

    const auto legacyPattern =
        ProjectState::patternIdForClip(ClipId::parse("01JBWQ7Z0000000000000CL1P0").value());
    const auto legacyPlacement =
        ProjectState::placementIdForClip(ClipId::parse("01JBWQ7Z0000000000000CL1P0").value());
    const auto rackPattern = PatternId::parse("01JBWQ7Z0000000000PATTERN0").value();
    const auto rackPlacement = PlacementId::parse("01JBWQ7Z0000000000P0SE0000").value();

    std::string beforePlaylist;
    std::size_t depthBeforePlaylist = 0;
    {
        const auto startedAt = std::chrono::steady_clock::now();
        Reopened session;
        auto report = reopen(session, project);
        REQUIRE(report.ok());
        const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - startedAt);
        MESSAGE("réouverture d'un projet ancien : " << elapsed.count() << " ms pour " << report.value().rows
                                                    << " lignes");

        CHECK(session.store->versionOnDisk() == ProjectStore::schemaVersion);
        REQUIRE(session.state.patterns().size() == 2);
        REQUIRE(session.state.arrangement().size() == 2);
        CHECK(session.state.findPlacement(legacyPlacement)->startBeats == doctest::Approx(8.0));
        CHECK(session.state.findPlacement(rackPlacement)->startBeats == doctest::Approx(12.0));
        CHECK(session.state.findPattern(rackPattern)->clips.front().notes.size() == 4);

        beforePlaylist = session.stateJson();
        depthBeforePlaylist = session.bus.undoDepth();

        // What the playlist and the copilot write: the rack
        // pattern repeated to eight layings in one group, the legacy one moved
        // to the end, a name, and one laying taken off.
        session.store->startRecording(session.bus);

        std::vector<std::unique_ptr<Command>> repeat;
        for (int index = 1; index < 8; ++index)
        {
            repeat.push_back(std::make_unique<PlacePattern>(
                PlacementId::generate(), rackPattern, 12.0 + 4.0 * static_cast<double>(index)));
        }

        GroupOptions options{};
        options.label = "répète le pattern 2 huit fois";
        options.origin.actor = Actor::copilot;
        REQUIRE(session.bus.executeGroup(std::move(repeat), std::move(options)).ok());

        REQUIRE(session.bus.execute(std::make_unique<MovePlacement>(legacyPlacement, 44.0)).ok());
        REQUIRE(session.bus.execute(std::make_unique<RenamePattern>(rackPattern, "Refrain")).ok());
        REQUIRE(session.bus.execute(std::make_unique<RemovePlacement>(rackPlacement)).ok());

        session.store->stopRecording();
        REQUIRE(session.store->close().ok());
    }

    // Another process opens what this one closed.
    REQUIRE(runChildProcess({"--child", "dump", project.string(), dumped.string()}) == 0);
    auto seen = json::read(readTextFile(dumped));
    REQUIRE(seen.ok());

    const auto startedAt = std::chrono::steady_clock::now();
    Reopened session;
    auto report = reopen(session, project);
    REQUIRE(report.ok());
    const auto elapsed =
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - startedAt);
    MESSAGE("réouverture après les verbes de la playlist : " << elapsed.count() << " ms pour "
                                                             << report.value().rows << " lignes");

    CHECK(*seen.value().find("state") == session.state.toValue());
    CHECK(seen.value().intAt("undoDepth").value() == static_cast<std::int64_t>(session.bus.undoDepth()));

    CHECK(session.state.placementsOf(rackPattern).size() == 7);
    CHECK(session.state.findPlacement(rackPlacement) == nullptr);
    CHECK(session.state.findPlacement(legacyPlacement)->startBeats == doctest::Approx(44.0));
    CHECK(session.state.findPattern(rackPattern)->name == "Refrain");
    CHECK(session.state.findPattern(legacyPattern) != nullptr);

    // Four history entries, and four Ctrl+Z give back the project as it was left,
    // to the byte: the removal comes back at its rank, the move to its beat,
    // the eight layings as one entry.
    CHECK(session.bus.undoDepth() == depthBeforePlaylist + 4);
    for (int index = 0; index < 4; ++index)
        REQUIRE(session.bus.undo().ok());
    CHECK(session.stateJson() == beforePlaylist);
}

TEST_CASE(
    "an earlier project reopens under free lines with the same state, takes lines, and keeps them across "
    "processes")
{
    namespace schema4 = daw::testing::schema4;
    TemporaryFolder temporary{"lanes"};
    const auto project = temporary.child("Beat trois.dawproj");
    const auto written = temporary.child("ancien.json");
    const auto dumped = temporary.child("dumped.json");

    // An earlier process writes, closes and dies; another opens what it left.
    REQUIRE(runChildProcess({"--child", "write-schema-4", project.string(), written.string()}) == 0);
    const auto schema4State = readTextFile(written);
    REQUIRE_FALSE(schema4State.empty());

    REQUIRE(runChildProcess({"--child", "dump", project.string(), dumped.string()}) == 0);
    auto seen = json::read(readTextFile(dumped));
    REQUIRE(seen.ok());

    // Same state, to the byte, as the build serialised it: the lines are
    // those of schema 4, so nothing in the text says "line".
    CHECK(json::write(*seen.value().find("state")) == schema4State);
    CHECK(schema4State.find("lane") == std::string::npos);

    const auto drums = PatternId::parse(schema4::drumPattern).value();
    const auto line = PatternId::parse(schema4::bassPattern).value();
    const auto kick = TrackId::parse(schema4::kickTrack).value();
    const auto bassAt0 = PlacementId::parse(schema4::bassAt0).value();
    const auto sampleClip = AudioClipId::parse(schema4::sampleClip).value();
    const auto fx = LaneId::parse("01JBWQ7Z00000000S17FXLANE0").value();

    std::string lined;
    {
        const auto startedAt = std::chrono::steady_clock::now();
        Reopened session;
        auto report = reopen(session, project);
        REQUIRE(report.ok());
        const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - startedAt);
        MESSAGE("réouverture et migration 4 -> 6 d'un projet : " << elapsed.count() << " ms pour "
                                                                 << report.value().rows << " lignes");

        CHECK(session.store->versionOnDisk() == ProjectStore::schemaVersion);
        CHECK(session.stateJson() == schema4State);

        // One line per pattern, in pattern order, then the drum track's audio.
        REQUIRE(session.state.lanes().size() == 3);
        CHECK(session.state.lanes()[0].id == ProjectState::laneOfPattern(drums));
        CHECK(session.state.lanes()[1].id == ProjectState::laneOfPattern(line));
        CHECK(session.state.lanes()[2].id == ProjectState::laneOfTrack(kick));

        // What the playlist writes: the bass block dragged onto the
        // drum line, the drum line named, a new line for effects and the
        // sample moved onto it.
        session.store->startRecording(session.bus);
        REQUIRE(
            session.bus
                .execute(std::make_unique<MovePlacement>(bassAt0, 8.0, ProjectState::laneOfPattern(drums)))
                .ok());
        REQUIRE(
            session.bus.execute(std::make_unique<RenameLane>(ProjectState::laneOfPattern(drums), "Groove"))
                .ok());
        REQUIRE(session.bus.execute(std::make_unique<CreateLane>(fx, "FX", 0)).ok());
        REQUIRE(session.bus.execute(std::make_unique<MoveAudio>(sampleClip, 8.0, fx)).ok());
        lined = session.stateJson();
        session.store->stopRecording();
        REQUIRE(session.store->close().ok());
    }

    // A third process sees the lines.
    REQUIRE(runChildProcess({"--child", "dump", project.string(), dumped.string()}) == 0);
    auto again = json::read(readTextFile(dumped));
    REQUIRE(again.ok());
    CHECK(json::write(*again.value().find("state")) == lined);

    Reopened session;
    REQUIRE(reopen(session, project).ok());
    CHECK(session.stateJson() == lined);
    CHECK(session.state.findPlacement(bassAt0)->laneId == ProjectState::laneOfPattern(drums));
    CHECK(session.state.findAudioClip(sampleClip)->laneId == fx);
    CHECK(session.state.lanes().front().name == "FX");

    // Four Ctrl+Z give back the project, to the byte.
    for (int index = 0; index < 4; ++index)
        REQUIRE(session.bus.undo().ok());
    CHECK(session.stateJson() == schema4State);
}

TEST_CASE("a project under a name with accents keeps it, in UTF-8")
{
    // « Démonstration » in UTF-8: the folder made from it, its name read back,
    // never the ANSI code page of Windows (« DÃ©monstration »).
    const std::string name = "D\xC3\xA9monstration";
    TemporaryFolder temporary{"accents"};
    const auto project =
        temporary.path() /
        std::filesystem::path{std::u8string{reinterpret_cast<const char8_t*>(name.c_str())} + u8".dawproj"};

    auto store = ProjectStore::open(ProjectFolder{project});
    REQUIRE(store);
    CHECK(store.value()->folder().name() == name);
    CHECK(std::filesystem::is_directory(project));
    CHECK(std::filesystem::exists(ProjectFolder{project}.databaseFile()));
}

// 2 000 notes in one group were 2 000 transactions, held on the message thread (277 ms
// on the demonstration for a target of 250). A group's rows now wait for its last receipt and go
// in one transaction; a command alone is written at once, as before.
TEST_CASE("a group's rows are written once its last receipt is in, a command alone at once")
{
    TemporaryFolder temporary{"group-rows"};
    auto opened = ProjectStore::open(ProjectFolder{temporary.child("Projet.dawproj")});
    REQUIRE(opened.ok());
    auto& store = *opened.value();

    ProjectState state;
    const auto registry = CommandRegistry::withBuiltinCommands();
    CommandBus bus{state, registry};
    store.startRecording(bus);

    // Notified after the store: what it holds on disk while the group's receipts go by.
    struct Watch final : BusObserver
    {
        ProjectStore& store;
        std::vector<std::pair<std::int64_t, bool>> seen; // rows on disk, closesGroup
        explicit Watch(ProjectStore& s)
            : store{s}
        {
        }
        void onExecuted(const Receipt& receipt) override
        {
            seen.emplace_back(static_cast<std::int64_t>(store.rowCount()), receipt.closesGroup);
        }
    } watch{store};
    const auto token = bus.addObserver(watch);

    REQUIRE(bus.execute(std::make_unique<AddTrack>(TrackId::generate(), "Seule", 0.0)).ok());
    std::vector<std::unique_ptr<Command>> grouped;
    for (int index = 0; index < 3; ++index)
        grouped.push_back(std::make_unique<AddTrack>(TrackId::generate(), "Groupe", 0.0));
    GroupOptions group{};
    group.label = "trois pistes";
    REQUIRE(bus.executeGroup(std::move(grouped), group).ok());
    bus.removeObserver(token);

    REQUIRE(watch.seen.size() == 4);
    CHECK(watch.seen[0] == std::pair<std::int64_t, bool>{1, true});  // alone: on disk at once
    CHECK(watch.seen[1] == std::pair<std::int64_t, bool>{1, false}); // the group's: waiting
    CHECK(watch.seen[2] == std::pair<std::int64_t, bool>{1, false});
    CHECK(watch.seen[3] == std::pair<std::int64_t, bool>{4, true}); // its last: all three written
    CHECK(store.pendingRows() == 0);
}

// One write that failed stopped the journal for
// the whole session, and the person went on working on a project that no
// longer reached the disk. The rows now wait, in order, and are written when
// the disk comes back.
TEST_CASE("rows that could not be written wait, and reach the disk when it comes back")
{
    TemporaryFolder temporary{"write-fails"};
    const auto project = temporary.child("Projet.dawproj");

    auto opened = ProjectStore::open(ProjectFolder{project});
    REQUIRE(opened.ok());
    auto& store = *opened.value();

    ProjectState state;
    const auto registry = CommandRegistry::withBuiltinCommands();
    CommandBus bus{state, registry};
    store.startRecording(bus);

    const auto first = TrackId::generate();
    REQUIRE(bus.execute(std::make_unique<AddTrack>(first, "Avant", 0.0)).ok());
    REQUIRE(store.rowCount() == 1);

    // The disk refuses: the work goes on, the rows wait.
    store.failWritesForTest(true);
    const auto second = TrackId::generate();
    REQUIRE(bus.execute(std::make_unique<AddTrack>(second, "Pendant", 0.0)).ok());
    std::vector<std::unique_ptr<Command>> grouped;
    grouped.push_back(std::make_unique<AddTrack>(TrackId::generate(), "Groupe A", 0.0));
    grouped.push_back(std::make_unique<AddTrack>(TrackId::generate(), "Groupe B", 0.0));
    GroupOptions group{};
    group.label = "deux pistes";
    REQUIRE(bus.executeGroup(std::move(grouped), group).ok());
    REQUIRE(bus.undo().ok());
    REQUIRE(bus.execute(std::make_unique<SetTrackPan>(first, -0.5)).ok());

    CHECK_FALSE(store.status().ok());
    CHECK_FALSE(store.save().ok());
    CHECK(store.pendingRows() == 5);
    CHECK(store.rowCount() == 1);

    // "Enregistrer ailleurs": a copy of the folder, and the rows that wait
    // written into it.
    const auto elsewhere = temporary.child("Ailleurs.dawproj");
    std::filesystem::copy(project, elsewhere, std::filesystem::copy_options::recursive);
    {
        auto copy = ProjectStore::open(ProjectFolder{elsewhere});
        REQUIRE(copy.ok());
        REQUIRE(copy.value()->append(store.pending()).ok());
        REQUIRE(copy.value()->close().ok());
    }

    // The disk comes back: the next save writes them, in order.
    store.failWritesForTest(false);
    REQUIRE(store.save().ok());
    CHECK(store.status().ok());
    CHECK(store.pendingRows() == 0);
    CHECK(store.rowCount() == 6);

    const auto live = json::write(state.toValue());
    store.stopRecording();
    REQUIRE(store.close().ok());

    for (const auto& folder : {project, elsewhere})
    {
        Reopened session;
        auto report = reopen(session, folder);
        REQUIRE(report.ok());
        CHECK(session.stateJson() == live);
        CHECK(session.bus.undoDepth() == bus.undoDepth());
        CHECK(session.bus.redoDepth() == bus.redoDepth());
    }
}

TEST_CASE("a damaged journal keeps every entry before its first unreadable one, in a copy")
{
    TemporaryFolder temporary{"keep-readable"};
    const auto project = temporary.child("Abime.dawproj");

    std::string readable;
    {
        auto opened = ProjectStore::open(ProjectFolder{project});
        REQUIRE(opened.ok());
        auto& store = *opened.value();
        ProjectState state;
        const auto registry = CommandRegistry::withBuiltinCommands();
        CommandBus bus{state, registry};
        store.startRecording(bus);

        REQUIRE(bus.execute(std::make_unique<AddTrack>(TrackId::generate(), "Une", 0.0)).ok());
        std::vector<std::unique_ptr<Command>> grouped;
        grouped.push_back(std::make_unique<AddTrack>(TrackId::generate(), "Groupe A", 0.0));
        grouped.push_back(std::make_unique<AddTrack>(TrackId::generate(), "Groupe B", 0.0));
        GroupOptions group{};
        group.label = "deux pistes";
        REQUIRE(bus.executeGroup(std::move(grouped), group).ok());
        readable = json::write(state.toValue());

        std::vector<std::unique_ptr<Command>> damaged;
        damaged.push_back(std::make_unique<AddTrack>(TrackId::generate(), "Groupe C", 0.0));
        damaged.push_back(std::make_unique<AddTrack>(TrackId::generate(), "Abimee", 0.0));
        group.label = "deux autres";
        REQUIRE(bus.executeGroup(std::move(damaged), group).ok());
        REQUIRE(bus.execute(std::make_unique<AddTrack>(TrackId::generate(), "Apres", 0.0)).ok());
        store.stopRecording();
        REQUIRE(store.close().ok());
    }

    // The second row of the second group no longer reads: its whole group,
    // and everything after it, cannot come back.
    {
        auto database = Database::open(ProjectFolder{project}.databaseFile());
        REQUIRE(database.ok());
        REQUIRE(database.value().execute("UPDATE journal SET payload = '{abîmé' WHERE seq = 5").ok());
        REQUIRE(database.value().checkpointAndClose().ok());
    }
    {
        Reopened session;
        auto report = reopen(session, project);
        REQUIRE_FALSE(report.ok());
        CHECK(session.store->unreadableRow() == 4);
        REQUIRE(session.store->close().ok());
    }

    const auto copy = temporary.child("Abime (copie lisible).dawproj");
    std::filesystem::copy(project, copy, std::filesystem::copy_options::recursive);
    {
        auto store = ProjectStore::open(ProjectFolder{copy});
        REQUIRE(store.ok());
        auto deleted = store.value()->keepReadable();
        REQUIRE(deleted.ok());
        CHECK(deleted.value() == 3);
        REQUIRE(store.value()->close().ok());
    }

    Reopened session;
    auto report = reopen(session, copy);
    REQUIRE(report.ok());
    CHECK(report.value().commands == 3);
    CHECK(session.stateJson() == readable);
    CHECK(session.bus.undoDepth() == 2);

    // The original is not touched.
    Reopened original;
    CHECK_FALSE(reopen(original, project).ok());
}

TEST_CASE("a project just started is untouched until its first row, and says so without a replay")
{
    TemporaryFolder temporary{"touched"};
    const auto project = temporary.child("Sans titre.dawproj");
    {
        auto opened = ProjectStore::open(ProjectFolder{project});
        REQUIRE(opened.ok());
        auto& store = *opened.value();
        ProjectState state;
        const auto registry = CommandRegistry::withBuiltinCommands();
        CommandBus bus{state, registry};
        store.startRecording(bus);
        // Its start (the channel of a new project) is written before the watch.
        REQUIRE(bus.execute(std::make_unique<AddTrack>(TrackId::generate(), "Synth", 0.0)).ok());
        store.watchTouch(true);
        CHECK_FALSE(store.touched());
        store.stopRecording();
        REQUIRE(store.close().ok());
    }
    {
        auto opened = ProjectStore::open(ProjectFolder{project});
        REQUIRE(opened.ok());
        CHECK_FALSE(opened.value()->touched());
        auto& store = *opened.value();
        Reopened session;
        // Reopened untouched: still untouched until something is done.
        store.startRecording(session.bus);
        store.watchTouch(false);
        CHECK_FALSE(store.touched());
        REQUIRE(session.bus.execute(std::make_unique<AddTrack>(TrackId::generate(), "Basse", 0.0)).ok());
        CHECK(store.touched());
        store.stopRecording();
        REQUIRE(store.close().ok());
    }
    {
        auto opened = ProjectStore::open(ProjectFolder{project});
        REQUIRE(opened.ok());
        CHECK(opened.value()->touched());
        REQUIRE(opened.value()->close().ok());
    }

    // A project written before the mark counts as touched.
    const auto older = temporary.child("Ancien.dawproj");
    auto opened = ProjectStore::open(ProjectFolder{older});
    REQUIRE(opened.ok());
    CHECK(opened.value()->touched());
    REQUIRE(opened.value()->close().ok());
}

namespace
{

// A journal is replayed for ever, so a build that
// does not know a command refuses the project half-way through. The rule: a
// command added, or a payload validated more strictly, raises
// ProjectStore::schemaVersion, so that an older build refuses the project at
// opening, said once. This table lists the commands each schema brought; a new
// command fails the test below until it is listed under a new schema, and that
// schema is the store's.
const std::map<std::int64_t, std::vector<std::string>> commandsBySchema{
    {1,
     {"clip.create_midi",
      "note.add",
      "plugin.capture_state",
      "plugin.insert",
      "plugin.remove",
      "plugin.set_bypassed",
      "plugin.set_parameter",
      "track.add",
      "track.remove",
      "track.set_volume",
      "transport.play",
      "transport.set_position",
      "transport.stop"}},
    {2, {}},
    {3,
     {"note.move",
      "note.quantize",
      "note.remove",
      "note.resize",
      "note.set_velocity",
      "note.transpose",
      "tempo.insert",
      "tempo.move",
      "tempo.remove",
      "tempo.set_bpm",
      "track.rename",
      "track.reorder",
      "track.set_muted",
      "track.set_pan",
      "transport.set_loop"}},
    {4,
     {"pattern.add_track",
      "pattern.create",
      "pattern.place",
      "pattern.set_length",
      "track.set_channel_pitch"}},
    {5,
     {"audio.move",
      "audio.place",
      "audio.remove",
      "automation.add_point",
      "automation.create_line",
      "automation.move_point",
      "automation.remove_line",
      "automation.remove_point",
      "automation.set_curve",
      "automation.write",
      "bus.add",
      "lane.create",
      "lane.move",
      "lane.remove",
      "lane.rename",
      "pattern.remove",
      "pattern.rename",
      "placement.move",
      "placement.remove",
      "project.set_time_signature",
      "track.remove_send",
      "track.set_output",
      "track.set_sample",
      "track.set_send",
      "track.set_solo",
      "transport.set_mode"}},
    {6, {"track.set_role"}},
    {7, {"direction.set"}},
    // plugin.move entered under schema 7, without raising it: a
    // schema-7 project that moved an effect replays half-way in an
    // earlier build. Listed where the next schema carried it.
    {8, {"placement.trim", "plugin.move"}},
    {9, {}},
    // The pattern's length fixed by hand, the block that repeats only when
    // asked: placement.set_repeat, and new fields of
    // pattern.place and pattern.set_length an older build would ignore.
    {10, {"placement.set_repeat"}},
    // The inserts of FL: 125 buses, track.add's insertId
    // and plugin.move's trackId, fields an older build would ignore.
    {11, {}},
    // The page of a sample: sample.edit, and an edit inside the sample
    // of track.set_sample and audio.place an older build would ignore.
    {12, {"sample.edit"}},
    // The sidechain: plugin.set_sidechain, and the strip listened to inside a plugin of
    // plugin.insert an older build would ignore.
    {13, {"plugin.set_sidechain"}},
    // The limiter: no verb, an internal effect more that plugin.insert accepts.
    {14, {}},
    // The reverb and the echo: no verb, two internal effects more.
    {15, {}},
    // The lyrics under the notes: note.set_lyrics, and a lyric on a note that note.add
    // would carry and an older build would drop.
    {16, {"note.set_lyrics"}},
    // The piano of Proof: no verb, an internal instrument that plugin.insert accepts.
    {17, {}},
    // A playlist line silenced, as FL's: lane.set_muted, and a muted line an older
    // build would play.
    {18, {"lane.set_muted"}},
    // A note that glides, as FL's slide: note.set_glide, and a glide on a note that
    // note.add would carry and an older build would drop.
    {19, {"note.set_glide"}},
};

} // namespace

TEST_CASE("every command is listed under the schema that brought it, and the last schema is the store's")
{
    std::set<std::string> listed;
    for (const auto& [schema, types] : commandsBySchema)
        for (const auto& type : types)
            CHECK_MESSAGE(listed.insert(type).second, type << " is listed twice");

    const auto registered = CommandRegistry::withBuiltinCommands().types();
    const std::set<std::string> known{registered.begin(), registered.end()};
    for (const auto& type : known)
        CHECK_MESSAGE(listed.count(type) == 1,
                      type << " is registered but under no schema: list it under schema "
                           << ProjectStore::schemaVersion + 1 << " and raise ProjectStore::schemaVersion");
    for (const auto& type : listed)
        CHECK_MESSAGE(known.count(type) == 1, type << " is listed but no longer registered");
    CHECK(commandsBySchema.rbegin()->first == ProjectStore::schemaVersion);
}

TEST_CASE("a project written by each schema's own build still replays")
{
    // core/persistence/tests/corpus: schema-N.dawproj was written by the
    // persistence tests of the last commit under schema N (the "write"
    // scenario), from the history; README.md says which commit.
    const std::filesystem::path corpus{DAW_PROJECT_CORPUS};
    for (std::int64_t schema = 1; schema <= ProjectStore::schemaVersion; ++schema)
    {
        const auto source = corpus / ("schema-" + std::to_string(schema) + ".dawproj");
        CAPTURE(schema);
        REQUIRE(std::filesystem::exists(source / "project.db"));

        // A copy: opening migrates, and the corpus stays as it was written.
        TemporaryFolder temporary{"corpus"};
        const auto copy = temporary.child("Projet.dawproj");
        std::filesystem::copy(source, copy, std::filesystem::copy_options::recursive);
        Reopened session;
        auto report = reopen(session, copy);
        if (!report.ok())
            FAIL(report.error().message);
        CHECK(report.value().commands > 0);
        CHECK_FALSE(session.state.tracks().empty());
        REQUIRE(session.store->close().ok());
    }
}

TEST_CASE("a project opens the same to the byte in English and in French")
{
    // The language is the screen's. Nothing the project holds is read or written through it.
    const std::filesystem::path corpus{DAW_PROJECT_CORPUS};
    std::ifstream file{DAW_WORDS, std::ios::binary};
    const std::string table{std::istreambuf_iterator<char>{file}, {}};
    REQUIRE_FALSE(table.empty());
    const auto opened = [&corpus](std::int64_t schema)
    {
        TemporaryFolder temporary{"langue"};
        const auto copy = temporary.child("Projet.dawproj");
        std::filesystem::copy(corpus / ("schema-" + std::to_string(schema) + ".dawproj"),
                              copy,
                              std::filesystem::copy_options::recursive);
        Reopened session;
        REQUIRE(reopen(session, copy).ok());
        REQUIRE(session.store->close().ok());
        return json::write(session.state.toValue());
    };
    for (std::int64_t schema = 1; schema <= ProjectStore::schemaVersion; ++schema)
    {
        CAPTURE(schema);
        const auto french = opened(schema);
        daw::setLanguage(daw::Language::english, table);
        const auto english = opened(schema);
        daw::setLanguage(daw::Language::french);
        CHECK(english == french);
    }
}

TEST_CASE("a project says the schema it carried when it was opened, before its migration")
{
    // What the application reads to put an older project's effects on inserts
    // (schema 11), once: the second opening finds the current schema.
    const std::filesystem::path corpus{DAW_PROJECT_CORPUS};
    TemporaryFolder temporary{"opened"};
    const auto copy = temporary.child("Projet.dawproj");
    std::filesystem::copy(corpus / "schema-10.dawproj", copy, std::filesystem::copy_options::recursive);
    {
        Reopened session;
        REQUIRE(reopen(session, copy).ok());
        CHECK(session.store->openedAtSchema() == 10);
        CHECK(session.store->versionOnDisk() == ProjectStore::schemaVersion);
        REQUIRE(session.store->close().ok());
    }
    Reopened again;
    REQUIRE(reopen(again, copy).ok());
    CHECK(again.store->openedAtSchema() == ProjectStore::schemaVersion);
    REQUIRE(again.store->close().ok());
}
