// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/persistence/ProjectStore.h"

#include "daw/domain/BlobRef.h"
#include "daw/domain/Timestamp.h"
#include "daw/domain/command/CommandEnvelope.h"
#include "daw/domain/command/CommandRegistry.h"
#include "daw/domain/project/ProjectState.h"
#include "daw/domain/serialization/Json.h"

#include <algorithm>
#include <charconv>
#include <chrono>
#include <filesystem>
#include <set>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace daw::persistence
{
namespace
{

using domain::ErrorCode;
using domain::fail;

std::string utf8(const std::filesystem::path& path)
{
    const auto text = path.u8string();
    return {text.begin(), text.end()};
}

// --- the schema, one migration step per version ----------------------------
//
// The chain exists from version 1 on purpose. A migration path added the day
// the first column changes is a migration path that has never run, and the
// projects it was supposed to save are the ones it breaks.

struct Migration
{
    std::int64_t to;
    std::string_view sql;
};

constexpr std::string_view schemaV1 = R"sql(
CREATE TABLE IF NOT EXISTS meta (
    key   TEXT PRIMARY KEY,
    value TEXT NOT NULL
);

CREATE TABLE IF NOT EXISTS journal (
    seq              INTEGER PRIMARY KEY AUTOINCREMENT,
    kind             TEXT    NOT NULL CHECK (kind IN ('execute','coalesce','undo','redo')),
    command_id       TEXT    NOT NULL,
    at_micros        INTEGER NOT NULL,
    actor            TEXT    NOT NULL CHECK (actor IN ('user','copilot','generator')),
    context_digest   TEXT,
    context_bytes    INTEGER,
    type             TEXT,
    gesture_id       TEXT,
    payload          TEXT,
    envelope_version INTEGER NOT NULL,
    CHECK ((kind IN ('execute','coalesce')) = (payload IS NOT NULL)),
    CHECK ((kind IN ('execute','coalesce')) = (type IS NOT NULL))
);

CREATE INDEX IF NOT EXISTS journal_by_command ON journal (command_id);
)sql";

// There is no blob table here, and there will not be one: the BLAKE3 store in
// the blobs/ folder already is the content-addressed table. A digest column is
// plain text with no foreign key, exactly like a digest inside a payload.

// Version 2. Asking "what did the copilot change" walks the whole journal
// without it, and that question is the reason provenance exists.
constexpr std::string_view schemaV2 = R"sql(
CREATE INDEX IF NOT EXISTS journal_by_actor ON journal (actor, seq);
)sql";

// Version 3. A group is what makes several commands one history entry. It
// lives in two columns rather than inside the payload because the journal is
// read as a table as often as it is replayed: "what did that request change"
// has to be one SELECT.
//
// Both columns are nullable, and that is the whole migration: every row
// written before this version belonged to no group, which is exactly what a
// null says.
//
// The two columns are added in code rather than here, because SQLite has no
// ADD COLUMN IF NOT EXISTS and a migration that cannot be run twice is a
// migration that turns a repaired project into a broken one.
constexpr std::string_view schemaV3 = R"sql(
CREATE INDEX IF NOT EXISTS journal_by_group ON journal (group_id, seq);
)sql";

// Version 4. Nothing to change, and that is the point.
//
// The model split what a clip held into a pattern and a placement. Not one
// column moved: this journal stores command payloads, and the payloads kept
// their shape — clip.create_midi still names a track, a clip, a start and a
// length, and only what it means changed. An older project therefore needs no
// conversion at all, and this build opens it by replaying it.
//
// What does change is the other direction. A project where a pattern is laid
// twice replays into a build before schema 4 as two patterns it cannot tell
// apart, silently. Nothing in a payload says otherwise, so the version number
// has to say it: the store already refuses a schema newer than itself, and
// this step is what makes that refusal happen instead of a wrong project.
constexpr std::string_view schemaV4 = R"sql(
SELECT 1;
)sql";

// Version 5. Nothing to change either, for the same reason as version 4.
// Then the playlist lines were made free: a placement and an audio clip name the
// line they are filed on, and four lane.* commands edit the lines. A journal
// written before keeps replaying untouched — a payload that names no line
// files the block on the line of its pattern or of its track, which is the
// playlist those projects showed.
//
// The other direction is the danger again. An earlier build would replay
// placement.move and read only the beat, dropping the line without a word,
// and a block the user filed on "Basse" would come back on its pattern's line.
// It already refuses a lane.create it does not know, but a project where
// blocks were only dragged between lines holds none. The number refuses it.
constexpr std::string_view schemaV5 = R"sql(
SELECT 1;
)sql";

// Version 6: nothing to migrate either. A plugin may now be an effect of
// the DAW ("internal") with parameters in its own units, and a track may carry
// a mix role. An earlier build would refuse the first in a payload it cannot
// validate and silently drop the second; the number makes it refuse the
// project, said once, at opening.
constexpr std::string_view schemaV6 = R"sql(
SELECT 1;
)sql";

// Version 7: nothing to migrate. A project may hold a direction by
// references (direction.set); an earlier build would stop at that row of the
// journal, half-way through the replay. The number refuses the project whole.
constexpr std::string_view schemaV7 = R"sql(
SELECT 1;
)sql";

// Version 8: nothing to migrate. A block may keep a part of
// its pattern (placement.trim, and a pattern.place that says which part); an
// older build would stop at the first and play the whole pattern for the
// second, silently. The number refuses the project whole.
constexpr std::string_view schemaV8 = R"sql(
SELECT 1;
)sql";

// Version 9: nothing to migrate. A block may play longer
// than its pattern, which repeats in it (placement.trim past the pattern's
// end); a build of version 8 would refuse that trim at replay, half-way. The
// number refuses the project whole.
constexpr std::string_view schemaV9 = R"sql(
SELECT 1;
)sql";

// Version 10 adds no column either: placement.set_repeat,
// and a pattern.place or pattern.set_length that says whether its block
// repeats or its length is fixed; a build of version 9 would refuse the first
// and lose the others. The number refuses the project whole.
constexpr std::string_view schemaV10 = R"sql(
SELECT 1;
)sql";

// Version 11 adds no column: a project holds 125
// inserts, and track.add may give a channel an insert of its own; a build of
// version 10 would refuse the 33rd bus at replay, or build a channel without
// its insert. The number refuses the project whole.
constexpr std::string_view schemaV11 = R"sql(
SELECT 1;
)sql";

// Version 12 adds no column: sample.edit, and an edit
// inside the sample of track.set_sample and audio.place; a build of version 11
// would refuse the verb at replay and play every other sample unedited. The
// number refuses the project whole.
constexpr std::string_view schemaV12 = R"sql(
SELECT 1;
)sql";

// Version 13 adds no column: plugin.set_sidechain, and the strip an
// internal compressor listens to inside a plugin; a build of version 12 would refuse the verb at
// replay and play the bass unducked. The number refuses the project whole.
constexpr std::string_view schemaV13 = R"sql(
SELECT 1;
)sql";

// Version 14 adds no column: the internal limiter, daw.limiter, which
// a build of version 13 refuses inside plugin.insert. The number refuses the project whole.
constexpr std::string_view schemaV14 = R"sql(
SELECT 1;
)sql";

// Version 15 adds no column: the internal reverb and echo, daw.reverb
// and daw.delay, which a build of version 14 refuses inside plugin.insert.
constexpr std::string_view schemaV15 = R"sql(
SELECT 1;
)sql";

// Version 16 adds no column: note.set_lyrics, and a lyric on a note; a
// build of version 15 would refuse the verb at replay and write the notes back without what they
// sing. The number refuses the project whole.
constexpr std::string_view schemaV16 = R"sql(
SELECT 1;
)sql";

// Version 17 adds no column: the piano of Proof, daw.piano, an
// internal instrument which a build of version 16 refuses inside plugin.insert.
constexpr std::string_view schemaV17 = R"sql(
SELECT 1;
)sql";

// Version 18 adds no column: lane.set_muted, and a line silenced; a
// build of version 17 would refuse the verb at replay and play the line.
constexpr std::string_view schemaV18 = R"sql(
SELECT 1;
)sql";

// Version 19 adds no column: note.set_glide, and a glide on a note; a
// build of version 18 would refuse the verb at replay and write the notes back without their glide.
constexpr std::string_view schemaV19 = R"sql(
SELECT 1;
)sql";

constexpr Migration migrations[] = {{1, schemaV1},
                                    {2, schemaV2},
                                    {3, schemaV3},
                                    {4, schemaV4},
                                    {5, schemaV5},
                                    {6, schemaV6},
                                    {7, schemaV7},
                                    {8, schemaV8},
                                    {9, schemaV9},
                                    {10, schemaV10},
                                    {11, schemaV11},
                                    {12, schemaV12},
                                    {13, schemaV13},
                                    {14, schemaV14},
                                    {15, schemaV15},
                                    {16, schemaV16},
                                    {17, schemaV17},
                                    {18, schemaV18},
                                    {19, schemaV19}};

constexpr std::string_view insertSql =
    "INSERT INTO journal (kind, command_id, at_micros, actor, context_digest, context_bytes, "
    "type, gesture_id, payload, envelope_version, group_id, group_label) "
    "VALUES (?,?,?,?,?,?,?,?,?,?,?,?)";

constexpr std::string_view selectSql =
    "SELECT seq, kind, command_id, at_micros, actor, context_digest, context_bytes, type, "
    "gesture_id, payload, envelope_version, group_id, group_label FROM journal ORDER BY seq";

struct Row
{
    std::int64_t seq{0};
    std::string kind;
    std::string commandId;
    std::int64_t atMicros{0};
    std::string actor;
    std::string contextDigest;
    std::int64_t contextBytes{0};
    bool hasContext{false};
    std::string type;
    std::string gestureId;
    std::string payload;
    std::int64_t envelopeVersion{domain::CommandEnvelope::currentVersion};
    std::string groupId;
    std::string groupLabel;
};

[[nodiscard]] domain::Result<domain::Provenance> provenanceOf(const Row& row)
{
    auto actor = domain::parseActor(row.actor);
    if (!actor)
        return actor.error();

    domain::Provenance origin{};
    origin.actor = actor.value();

    if (row.hasContext)
    {
        domain::BlobRef context{};
        context.digest = row.contextDigest;
        context.byteCount = static_cast<std::uint64_t>(std::max<std::int64_t>(row.contextBytes, 0));
        if (auto valid = context.validate(); !valid)
            return valid.error();

        origin.context = context;
    }

    return origin;
}

// Rebuilds the envelope the bus replays. The columns are not a second truth:
// they are the envelope, spread out so that a later reader can ask "what did
// the copilot change last Tuesday" in SQL instead of parsing every payload.
[[nodiscard]] domain::Result<domain::Value> envelopeOf(const Row& row)
{
    auto id = domain::CommandId::parse(row.commandId);
    if (!id)
        return fail(id.error().code, "row " + std::to_string(row.seq) + ": " + id.error().message);

    auto payload = domain::json::read(row.payload);
    if (!payload)
        return fail(payload.error().code,
                    "row " + std::to_string(row.seq) + ": payload: " + payload.error().message);

    auto origin = provenanceOf(row);
    if (!origin)
        return fail(origin.error().code, "row " + std::to_string(row.seq) + ": " + origin.error().message);

    domain::CommandEnvelope envelope{};
    envelope.id = id.value();
    envelope.type = row.type;
    envelope.at = domain::Timestamp{row.atMicros};
    envelope.origin = origin.value();
    envelope.payload = std::move(payload).value();

    if (!row.gestureId.empty())
    {
        auto gesture = domain::GestureId::parse(row.gestureId);
        if (!gesture)
            return fail(gesture.error().code,
                        "row " + std::to_string(row.seq) + ": gesture: " + gesture.error().message);

        envelope.gesture = gesture.value();
    }

    if (!row.groupId.empty())
    {
        auto group = domain::GroupRef::fromValue(domain::Value::object(
            {{"id", domain::Value{row.groupId}}, {"label", domain::Value{row.groupLabel}}}));
        if (!group)
            return fail(group.error().code,
                        "row " + std::to_string(row.seq) + ": group: " + group.error().message);

        envelope.group = std::move(group).value();
    }

    return envelope.toValue();
}

} // namespace

ProjectStore::ProjectStore(ProjectFolder folder, Database database)
    : folder_{std::move(folder)}
    , database_{std::move(database)}
{
}

ProjectStore::~ProjectStore()
{
    stopRecording();
}

domain::Result<std::unique_ptr<ProjectStore>> ProjectStore::open(ProjectFolder folder)
{
    auto prepared = ProjectFolder::createOrOpen(folder.root());
    if (!prepared)
        return prepared.error();

    auto database = Database::open(prepared.value().databaseFile());
    if (!database)
        return database.error();

    std::unique_ptr<ProjectStore> store{
        new ProjectStore{std::move(prepared).value(), std::move(database).value()}};

    if (auto migrated = store->migrate(); !migrated)
        return migrated.error();

    if (auto identity = store->readIdentity(); !identity)
        return identity.error();

    return store;
}

// ---------------------------------------------------------------------------
// Schema
// ---------------------------------------------------------------------------

domain::Result<std::int64_t> ProjectStore::readSchemaVersion()
{
    // A fresh file has no meta table at all, which is version zero and not an
    // error: creating a project is opening one that is not there yet.
    auto exists = database_.queryInt("SELECT count(*) FROM sqlite_master WHERE type='table' AND name='meta'");
    if (!exists)
        return exists.error();

    if (exists.value() == 0)
        return std::int64_t{0};

    auto stored = readMeta("schema_version");
    if (!stored)
        return stored.error();

    if (stored.value().empty())
        return std::int64_t{0};

    std::int64_t version = 0;
    const auto& text = stored.value();
    const auto* first = text.data();
    const auto* last = first + text.size();
    if (std::from_chars(first, last, version).ec != std::errc{})
        return fail(ErrorCode::storageError, "the schema version is not a number: " + text);

    return version;
}

domain::Result<void> ProjectStore::migrate()
{
    auto current = readSchemaVersion();
    if (!current)
        return current.error();
    openedAtSchema_ = current.value();

    if (current.value() > schemaVersion)
        return fail(ErrorCode::storageError,
                    "this project was written by a newer version (schema " + std::to_string(current.value()) +
                        ", this build reads " + std::to_string(schemaVersion) + ")");

    for (const auto& migration : migrations)
    {
        if (migration.to <= current.value())
            continue;

        // One transaction per step: a migration that fails halfway leaves the
        // project on the version it had, never between two.
        Transaction transaction{database_};
        if (auto begun = transaction.begin(); !begun)
            return begun;

        // The columns come before the index that reads them.
        if (migration.to == 3)
        {
            if (auto added = addGroupColumns(); !added)
                return added;
        }

        if (auto applied = database_.execute(migration.sql); !applied)
            return applied;

        if (auto written = writeMeta("schema_version", std::to_string(migration.to)); !written)
            return written;

        if (migration.to == 1)
        {
            if (auto id = writeMeta("project_id", domain::Ulid::generate().toString()); !id)
                return id;

            if (auto created =
                    writeMeta("created_at_micros", std::to_string(domain::Timestamp::now().microsSinceEpoch));
                !created)
                return created;
        }

        if (auto committed = transaction.commit(); !committed)
            return committed;
    }

    versionOnDisk_ = schemaVersion;
    return {};
}

domain::Result<void> ProjectStore::addGroupColumns()
{
    for (const auto* column : {"group_id", "group_label"})
    {
        auto present = database_.queryInt("SELECT count(*) FROM pragma_table_info('journal') "
                                          "WHERE name = '" +
                                          std::string{column} + "'");
        if (!present)
            return present.error();

        if (present.value() > 0)
            continue;

        if (auto added = database_.execute("ALTER TABLE journal ADD COLUMN " + std::string{column} + " TEXT");
            !added)
            return added;
    }

    return {};
}

domain::Result<void> ProjectStore::readIdentity()
{
    auto id = readMeta("project_id");
    if (!id)
        return id.error();

    projectId_ = std::move(id).value();
    return {};
}

domain::Result<std::string> ProjectStore::readMeta(std::string_view key)
{
    auto statement = database_.prepare("SELECT value FROM meta WHERE key = ?");
    if (!statement)
        return statement.error();

    if (auto bound = statement.value().bind(1, key); !bound)
        return bound.error();

    auto row = statement.value().step();
    if (!row)
        return row.error();

    if (!row.value())
        return std::string{};

    return statement.value().columnText(0);
}

domain::Result<void> ProjectStore::writeMeta(std::string_view key, std::string_view value)
{
    auto statement = database_.prepare("INSERT INTO meta (key, value) VALUES (?,?) "
                                       "ON CONFLICT(key) DO UPDATE SET value = excluded.value");
    if (!statement)
        return statement.error();

    if (auto bound = statement.value().bind(1, key); !bound)
        return bound;
    if (auto bound = statement.value().bind(2, value); !bound)
        return bound;

    auto row = statement.value().step();
    if (!row)
        return row.error();

    return {};
}

// ---------------------------------------------------------------------------
// Recording
// ---------------------------------------------------------------------------

void ProjectStore::startRecording(domain::CommandBus& bus)
{
    stopRecording();

    recordingBus_ = &bus;
    recordingToken_ = bus.addObserver(*this);
    recording_ = true;
}

void ProjectStore::stopRecording()
{
    if (recordingBus_ != nullptr)
        recordingBus_->removeObserver(recordingToken_);

    recordingBus_ = nullptr;
    recordingToken_ = domain::ObserverToken{};
    recording_ = false;
}

void ProjectStore::onExecuted(const domain::Receipt& receipt)
{
    if (receipt.policy == domain::HistoryPolicy::transient)
    {
        // A group may end on a transient command: its rows are written all the same.
        if (receipt.closesGroup && recording_)
            closeGroup();
        return;
    }

    record("execute", receipt);
}

void ProjectStore::closeGroup()
{
    // A group's rows go in one transaction: 2 000 notes were 2 000 commits. Behind
    // rows a refused write left waiting, they wait too, as a single row did.
    const bool behindWaiting = pending_.size() > groupRows_;
    groupRows_ = 0;
    if (!behindWaiting && !pending_.empty())
        static_cast<void>(flush());
}

void ProjectStore::onCoalesced(const domain::Receipt& receipt)
{
    record("coalesce", receipt);
}

void ProjectStore::onUndone(const domain::Receipt& receipt)
{
    record("undo", receipt);
}

void ProjectStore::onRedone(const domain::Receipt& receipt)
{
    record("redo", receipt);
}

void ProjectStore::record(std::string_view kind, const domain::Receipt& receipt)
{
    if (!recording_)
        return;

    // Behind rows that wait, a row waits too: the journal is a sequence, and
    // writing it out of order would replay another history.
    pending_.push_back(rowOf(kind, receipt));
    ++groupRows_;
    if (receipt.closesGroup)
        closeGroup();

    // Tried again at the next row when the disk refuses it.
    if (watchingTouch_ && writeMeta("touched", "1"))
        watchingTouch_ = false;
}

bool ProjectStore::touched()
{
    const auto mark = readMeta("touched");
    return !mark || mark.value() != "0";
}

void ProjectStore::watchTouch(bool startUntouched)
{
    if (startUntouched)
        static_cast<void>(writeMeta("touched", "0"));
    watchingTouch_ = true;
}

ProjectStore::JournalRow ProjectStore::rowOf(std::string_view kind, const domain::Receipt& receipt)
{
    const bool carriesPayload = kind == "execute" || kind == "coalesce";

    JournalRow row;
    row.kind = std::string{kind};
    row.commandId = receipt.id.toString();
    row.atMicros = receipt.at.microsSinceEpoch;
    row.actor = std::string{domain::describe(receipt.origin.actor)};
    if (receipt.origin.context.has_value())
    {
        row.contextDigest = receipt.origin.context->digest;
        row.contextBytes = static_cast<std::int64_t>(receipt.origin.context->byteCount);
    }
    if (carriesPayload)
    {
        row.type = receipt.type;
        row.payload = domain::json::write(receipt.payload);
    }
    if (receipt.gesture.has_value())
        row.gestureId = receipt.gesture->toString();
    if (receipt.group.has_value())
    {
        row.groupId = receipt.group->id.toString();
        row.groupLabel = receipt.group->label;
    }
    return row;
}

domain::Result<void> ProjectStore::flush()
{
    if (pending_.empty())
        return {};

    if (auto written = append(pending_); !written)
    {
        writeError_ = written.error();
        return written;
    }

    pending_.clear();
    writeError_ = {};
    return {};
}

domain::Result<void> ProjectStore::append(const std::vector<JournalRow>& rows)
{
    if (failWrites_)
        return domain::fail(ErrorCode::conflict, "disk I/O error (simulated)");

    auto statement = database_.prepare(insertSql);
    if (!statement)
        return statement.error();

    auto& insert = statement.value();

    const auto bindText = [&insert](int index,
                                    const std::optional<std::string>& value) -> domain::Result<void>
    { return value.has_value() ? insert.bind(index, *value) : insert.bindNull(index); };

    Transaction transaction{database_};
    if (auto begun = transaction.begin(); !begun)
        return begun;

    for (const auto& row : rows)
    {
        if (auto bound = insert.bind(1, row.kind); !bound)
            return bound;
        if (auto bound = insert.bind(2, row.commandId); !bound)
            return bound;
        if (auto bound = insert.bind(3, row.atMicros); !bound)
            return bound;
        if (auto bound = insert.bind(4, row.actor); !bound)
            return bound;
        if (auto bound = bindText(5, row.contextDigest); !bound)
            return bound;
        if (auto bound =
                row.contextBytes.has_value() ? insert.bind(6, *row.contextBytes) : insert.bindNull(6);
            !bound)
            return bound;
        if (auto bound = bindText(7, row.type); !bound)
            return bound;
        if (auto bound = bindText(8, row.gestureId); !bound)
            return bound;
        if (auto bound = bindText(9, row.payload); !bound)
            return bound;
        if (auto bound = insert.bind(10, domain::CommandEnvelope::currentVersion); !bound)
            return bound;
        if (auto bound = bindText(11, row.groupId); !bound)
            return bound;
        if (auto bound = bindText(12, row.groupLabel); !bound)
            return bound;

        if (auto stepped = insert.step(); !stepped)
            return stepped.error();
        if (auto reset = insert.reset(); !reset)
            return reset;
    }

    return transaction.commit();
}

domain::Result<void> ProjectStore::status() const
{
    if (writeError_.code == ErrorCode::none)
        return {};

    return writeError_;
}

std::size_t ProjectStore::rowCount()
{
    auto count = database_.queryInt("SELECT count(*) FROM journal");
    if (!count)
        return 0;

    return static_cast<std::size_t>(std::max<std::int64_t>(count.value(), 0));
}

domain::Result<void> ProjectStore::save()
{
    static_cast<void>(flush());
    auto written = status();
    auto emptied = database_.checkpoint();

    // A failed write matters more than a failed checkpoint: the checkpoint can
    // succeed on a journal that is missing a command.
    if (!written)
        return written;

    return emptied;
}

domain::Result<void> ProjectStore::copyTo(const std::filesystem::path& target)
{
    std::error_code code;
    if (std::filesystem::exists(target, code))
        return fail(ErrorCode::invalidArgument, "the copy's folder exists already: " + utf8(target));
    std::filesystem::create_directories(target, code);
    if (code)
        return fail(ErrorCode::storageError, "cannot create " + utf8(target) + ": " + code.message());

    const auto database = folder_.databaseFile().filename().u8string();
    for (const auto& entry : std::filesystem::directory_iterator{folder_.root(), code})
    {
        // project.db and its -wal, -shm, -journal: SQLite writes the copy.
        const auto name = entry.path().filename().u8string();
        if (name.rfind(database, 0) == 0)
            continue;
        std::filesystem::copy(
            entry.path(), target / entry.path().filename(), std::filesystem::copy_options::recursive, code);
        if (code)
            return fail(ErrorCode::storageError, "cannot copy " + utf8(entry.path()) + ": " + code.message());
    }
    if (code)
        return fail(ErrorCode::storageError, "cannot read " + utf8(folder_.root()) + ": " + code.message());

    auto path = (target / folder_.databaseFile().filename()).u8string();
    std::string quoted;
    for (const auto letter : path)
    {
        quoted += static_cast<char>(letter);
        if (letter == u8'\'')
            quoted += '\''; // a quote is doubled in an SQL string
    }
    return database_.execute("VACUUM INTO '" + quoted + "'");
}

namespace
{

// Every run of exactly 64 lowercase hex characters in `text`: how a digest
// is written in a payload, whatever the command.
void digestsIn(std::string_view text, std::set<std::string>& found)
{
    std::size_t run = 0;
    for (std::size_t index = 0; index <= text.size(); ++index)
    {
        const bool hex = index < text.size() && ((text[index] >= '0' && text[index] <= '9') ||
                                                 (text[index] >= 'a' && text[index] <= 'f'));
        if (hex)
        {
            ++run;
            continue;
        }
        if (run == domain::BlobRef::digestLength)
            found.emplace(text.substr(index - run, run));
        run = 0;
    }
}

constexpr std::string_view binName = ".corbeille";

} // namespace

domain::Result<std::set<std::string>> ProjectStore::namedDigests()
{
    std::set<std::string> named;
    auto rows = database_.prepare("SELECT payload, context_digest FROM journal");
    if (!rows)
        return rows.error();
    for (;;)
    {
        auto more = rows.value().step();
        if (!more)
            return more.error();
        if (!more.value())
            break;
        digestsIn(rows.value().columnText(0), named);
        digestsIn(rows.value().columnText(1), named);
    }
    for (const auto& row : pending_)
    {
        digestsIn(row.payload.value_or(std::string{}), named);
        digestsIn(row.contextDigest.value_or(std::string{}), named);
    }
    return named;
}

domain::Result<ProjectStore::Untidy> ProjectStore::untidy(std::filesystem::file_time_type olderThan)
{
    auto named = namedDigests();
    if (!named)
        return named.error();

    Untidy found;
    std::error_code code;
    const auto blobs = folder_.blobsFolder();
    if (!std::filesystem::exists(blobs, code))
        return found;
    for (auto entry = std::filesystem::recursive_directory_iterator{blobs, code};
         entry != std::filesystem::recursive_directory_iterator{};
         entry.increment(code))
    {
        if (code)
            return fail(ErrorCode::storageError, "cannot read " + utf8(blobs) + ": " + code.message());
        if (entry->is_directory() && entry->path().filename() == binName)
        {
            entry.disable_recursion_pending();
            continue;
        }
        const auto name = utf8(entry->path().filename());
        if (!entry->is_regular_file() || name.size() != domain::BlobRef::digestLength ||
            named.value().count(name) > 0)
            continue;
        if (entry->last_write_time() >= olderThan)
            continue; // written during this session: maybe about to be named
        found.files.push_back(entry->path());
        found.bytes += static_cast<std::uint64_t>(entry->file_size());
    }
    return found;
}

domain::Result<std::size_t> ProjectStore::tidy(std::filesystem::file_time_type olderThan)
{
    auto found = untidy(olderThan);
    if (!found)
        return found.error();
    if (found.value().files.empty())
        return std::size_t{0};

    std::error_code code;
    const auto bin = folder_.blobsFolder() / std::string{binName} /
                     std::to_string(std::chrono::system_clock::now().time_since_epoch().count());
    std::filesystem::create_directories(bin, code);
    if (code)
        return fail(ErrorCode::storageError, "cannot create " + utf8(bin) + ": " + code.message());
    std::size_t moved = 0;
    for (const auto& file : found.value().files)
    {
        std::filesystem::rename(file, bin / file.filename(), code);
        if (code)
            return fail(ErrorCode::storageError, "cannot move " + utf8(file) + ": " + code.message());
        ++moved;
    }
    return moved;
}

domain::Result<std::size_t> ProjectStore::emptyBin()
{
    std::error_code code;
    const auto bin = folder_.blobsFolder() / std::string{binName};
    if (!std::filesystem::exists(bin, code))
        return std::size_t{0};

    auto named = namedDigests();
    if (!named)
        return named.error();

    std::size_t deleted = 0;
    std::vector<std::pair<std::filesystem::path, std::filesystem::path>> back;
    for (auto entry = std::filesystem::recursive_directory_iterator{bin, code};
         entry != std::filesystem::recursive_directory_iterator{};
         entry.increment(code))
    {
        if (code)
            return fail(ErrorCode::storageError, "cannot read " + utf8(bin) + ": " + code.message());
        if (!entry->is_regular_file())
            continue;
        const auto name = utf8(entry->path().filename());
        if (named.value().count(name) > 0)
            back.emplace_back(entry->path(), folder_.blobsFolder() / name.substr(0, 2) / name);
        else
            ++deleted;
    }
    // A file a row names again goes back where the store looks for it.
    for (const auto& [from, to] : back)
    {
        std::filesystem::create_directories(to.parent_path(), code);
        std::filesystem::rename(from, to, code);
        if (code)
            return fail(ErrorCode::storageError, "cannot put back " + utf8(to) + ": " + code.message());
    }
    // What is left in the bin is what nothing names: gone.
    std::filesystem::remove_all(bin, code);
    if (code)
        return fail(ErrorCode::storageError, "cannot empty " + utf8(bin) + ": " + code.message());
    return deleted;
}

domain::Result<void> ProjectStore::close()
{
    static_cast<void>(flush());
    auto written = status();
    auto closed = database_.checkpointAndClose();

    // A failed write is the more important of the two: the checkpoint can
    // succeed on a journal that is missing a command.
    if (!written)
        return written;

    return closed;
}

// ---------------------------------------------------------------------------
// Replay
// ---------------------------------------------------------------------------

domain::Result<ProjectStore::ReplayReport> ProjectStore::replayInto(domain::CommandBus& bus)
{
    auto statement = database_.prepare(selectSql);
    if (!statement)
        return statement.error();

    auto& select = statement.value();

    std::vector<Row> rows;
    while (true)
    {
        auto hasRow = select.step();
        if (!hasRow)
            return hasRow.error();

        if (!hasRow.value())
            break;

        Row row{};
        row.seq = select.columnInt(0);
        row.kind = select.columnText(1);
        row.commandId = select.columnText(2);
        row.atMicros = select.columnInt(3);
        row.actor = select.columnText(4);
        row.hasContext = !select.isNull(5);
        row.contextDigest = select.columnText(5);
        row.contextBytes = select.columnInt(6);
        row.type = select.columnText(7);
        row.gestureId = select.columnText(8);
        row.payload = select.columnText(9);
        row.envelopeVersion = select.columnInt(10);
        row.groupId = select.columnText(11);
        row.groupLabel = select.columnText(12);
        rows.push_back(std::move(row));
    }

    ReplayReport report{};
    report.rows = rows.size();
    unreadableRow_ = 0;

    // Fold each coalesce row into the entry it belongs to. The bus merges only
    // with the top of the undo stack, so the row before a coalesce is always
    // that entry; a journal where it is not is a journal that was written by
    // something else, and saying so is better than replaying a wrong history.
    std::vector<Row> events;
    events.reserve(rows.size());
    for (auto& row : rows)
    {
        if (row.kind == "coalesce")
        {
            if (events.empty() || events.back().commandId != row.commandId ||
                (events.back().kind != "execute" && events.back().kind != "coalesce"))
            {
                unreadableRow_ = row.seq;
                return fail(ErrorCode::storageError,
                            "row " + std::to_string(row.seq) + ": a coalesced command follows no execution");
            }

            events.back().payload = std::move(row.payload);
            events.back().type = std::move(row.type);
            continue;
        }

        events.push_back(std::move(row));
    }

    const bool wasRecording = recording_;
    recording_ = false;

    for (std::size_t index = 0; index < events.size(); ++index)
    {
        const auto& event = events[index];

        if (event.kind == "execute")
        {
            // The rows of a group are consecutive, because the bus applies its
            // commands back to back. They are replayed together or the project
            // would come back with the right state and a history of three
            // entries where the user left one.
            std::size_t last = index;
            if (!event.groupId.empty())
            {
                while (last + 1 < events.size() && events[last + 1].kind == "execute" &&
                       events[last + 1].groupId == event.groupId)
                    ++last;
            }

            std::vector<domain::Value> envelopes;
            envelopes.reserve(last - index + 1);
            for (std::size_t step = index; step <= last; ++step)
            {
                auto envelope = envelopeOf(events[step]);
                if (!envelope)
                {
                    recording_ = wasRecording;
                    unreadableRow_ = event.seq;
                    return envelope.error();
                }

                envelopes.push_back(std::move(envelope).value());
            }

            if (event.groupId.empty())
            {
                auto replayed = bus.executeSerialized(envelopes.front());
                if (!replayed)
                {
                    recording_ = wasRecording;
                    unreadableRow_ = event.seq;
                    return fail(replayed.error().code,
                                "row " + std::to_string(event.seq) + " (" + event.type +
                                    "): " + replayed.error().message);
                }
            }
            else
            {
                auto replayed = bus.executeSerializedGroup(envelopes);
                if (!replayed)
                {
                    recording_ = wasRecording;
                    unreadableRow_ = event.seq;
                    return fail(replayed.error().code,
                                "row " + std::to_string(event.seq) + " (" + event.type +
                                    "): " + replayed.error().message);
                }
            }

            report.commands += last - index + 1;
            index = last;
            continue;
        }

        auto origin = provenanceOf(event);
        if (!origin)
        {
            recording_ = wasRecording;
            unreadableRow_ = event.seq;
            return origin.error();
        }

        auto moved = event.kind == "undo" ? bus.undo(origin.value()) : bus.redo(origin.value());
        if (!moved)
        {
            recording_ = wasRecording;
            unreadableRow_ = event.seq;
            return fail(moved.error().code,
                        "row " + std::to_string(event.seq) + " (" + event.kind +
                            "): " + moved.error().message);
        }

        if (event.kind == "undo")
            ++report.undone;
        else
            ++report.redone;
    }

    recording_ = wasRecording;
    return report;
}

domain::Result<std::size_t> ProjectStore::keepReadable()
{
    std::size_t deleted = 0;
    while (true)
    {
        domain::ProjectState state;
        domain::CommandRegistry registry{domain::CommandRegistry::withBuiltinCommands()};
        domain::CommandBus bus{state, registry};
        if (replayInto(bus))
            return deleted;
        if (unreadableRow_ <= 0)
            return fail(ErrorCode::storageError, "the journal cannot be read at all");

        const auto before = rowCount();
        if (auto cut =
                database_.execute("DELETE FROM journal WHERE seq >= " + std::to_string(unreadableRow_));
            !cut)
            return cut.error();
        deleted += before - rowCount();
    }
}
} // namespace daw::persistence
