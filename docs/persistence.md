# Persistence

This page explains how a project is written to disk, reopened, and migrated from one file format to the next. Read it
before you change `core/persistence`, add a command, or write a tool that reads a project.

## 1. A project is a folder

```
My project.dawproj/
    project.db        the journal, SQLite in WAL mode
    blobs/aa/aabb…    the content-addressed store (BLAKE3-256)
```

Copying the folder copies the project, with its samples and the opaque state of its plugins. The price is that two
projects do not share their blobs.

`project.db-wal` and `project.db-shm` exist beside the database while it is open. `ProjectStore::close()` does a
`TRUNCATE` checkpoint and SQLite removes them. A closed project is one file and a folder of blobs.

`core/persistence` depends on the domain and on SQLite only, not on JUCE or Tracktion. Its tests run in the
`domain-only` CMake preset, without an audio device.

## 2. The journal is append-only

A project is not saved as a snapshot. It is saved as the sequence of commands that built it
(see `docs/command-bus.md`).

```sql
CREATE TABLE journal (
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
    envelope_version INTEGER NOT NULL
);
```

Schema 3 adds two columns, `group_id` and `group_label`. An `execute` or `coalesce` row must have a `type` and a
`payload`; an `undo` or `redo` row has neither.

While a project is used, no row is changed and no row is deleted.

- **An undone command keeps its row**, and the undo has its own. The undo stack is a view derived from the sequence,
  not a table.
- **A merged gesture is written as new rows** (`kind = 'coalesce'`), not as an `UPDATE`. A fader movement leaves all
  its intermediate values on disk. The loader keeps the last one.
- **An undo has its own actor.** An undo asked by the copilot does not change who wrote the undone command.
- **Transient commands are not written.** A replayed `transport.play` would make a project start when it opens.

There is **no table of blobs**. The BLAKE3 store is already a table addressed by content. `context_digest` is text
without a foreign key, like a digest inside a payload.

The `meta` table holds `schema_version`, `project_id` (a ULID), `created_at_micros` and `touched`. `touched` is `0`
while a new project holds only what the application put in it. A project without this key counts as touched.

## 3. Replay

`ProjectStore::replayInto(bus)` reads the rows in order and executes them on an empty state.

- **Merged rows are folded.** Each `coalesce` row replaces the payload of the entry before it. This is safe because
  the bus only merges with the top of the undo stack. A `coalesce` row that follows no execution was written by
  something else: the loader says so with `storageError` instead of replaying a wrong history.
- **Groups are replayed as groups**, so one undo still takes back the whole group.
- **Undo and redo rows are replayed too**, with their own actor. The undo and redo stacks come back after a reload.

An error names the row that failed. Nothing is recorded during a replay: the caller starts the recording after it,
with `startRecording(bus)`.

## 4. One writer

`ProjectStore` observes the bus. It writes from the thread of the bus and from no other: there is one writer by
construction. In WAL mode, another connection can read at the same time.

A command is written as soon as it is executed, in its own transaction. The rows of a group are written together, in
one transaction, after its last command.

An observer cannot return a `Result`. So a row that the disk refuses is kept in memory, with all the rows after it, in
order. `flush()` tries again. `pendingRows()` counts the waiting rows. `status()` gives the last failure while rows
wait, and is healthy again when they are all written.

`append(rows)` writes waiting rows into another project. The application uses it to save a copy elsewhere when a disk
no longer accepts anything.

## 5. Saving without closing

`ProjectStore::save()` writes the waiting rows, then empties the write-ahead log into the database file. It closes
nothing. The commands were on disk before, but in the `-wal` file. After `save()`, the folder can be copied as it is.
The `-wal` file stays, with a size of zero.

The application calls `save()` every 30 seconds, every 5 seconds while rows wait for the disk, on request, and when it
quits. A failed write is told to the user at that moment, not when the project closes.

`copyTo(target)` is what « Enregistrer sous » ("Save as") uses. SQLite writes the copy of the database
(`VACUUM INTO`), and the other files are copied beside it. The target must not exist.

## 6. Unused blobs

A blob can lose its last use: a stem separation that was refused, a recording that was given up. Blobs are never
removed automatically.

« Ranger le projet » ("Tidy the project") asks `untidy()` for the blobs that no row names, undone commands included.
`tidy()` moves them to `blobs/.corbeille/`, the bin of the project. `emptyBin()` deletes them at the next opening. It
first puts back every blob that a row names again.

## 7. Schemas and migration

`ProjectStore::schemaVersion` is the number that this build writes. The comment above it, in
`core/persistence/include/daw/persistence/ProjectStore.h`, says what each number brought.

| Schema found | What happens |
|---|---|
| none, empty database | the project is created, all migrations are applied |
| older than this build | the missing migrations are applied one by one, one transaction per step |
| the same | nothing |
| newer than this build | the project is refused with `storageError`; it is never opened in part |

Only schemas 1 to 3 changed the tables:

| Schema | Change |
|---|---|
| 1 | `journal`, `meta`, index by command |
| 2 | index by actor: "what did the copilot change" |
| 3 | `group_id`, `group_label`, index by group |

The later numbers change no column. The journal stores payloads, and an old payload is still read. The number exists
for the other direction: it makes an **older** build refuse a project that it would replay wrongly or only in part.

`openedAtSchema()` gives the number that a project had before the migration. The application reads it once: a project
older than schema 11 had effects on its channels, and they are moved to inserts of the mixer, in one group that can be
undone.

### The rule

A journal is replayed for ever. A command that a build does not know, or a payload that it validates more strictly,
stops the replay half-way. So:

**A new command, a new field that an older build would ignore, or a tighter validation raises
`ProjectStore::schemaVersion`.**

Two tests in `core/persistence/tests/ProjectStoreTests.cpp` keep the rule:

- **The table of commands per schema.** A command that is registered but not listed fails the test, which asks for the
  next schema. The last schema of the table must be the one of the store.
- **The corpus**, `core/persistence/tests/corpus`: one project per schema, written by a build of that schema, replayed
  at each run. These projects use only some of the commands. A tighter validation of another command is not seen here.

## 8. A project that does not open

A truncated database, a file that is not a database, a payload that cannot be read: each gives an error, never a crash
and never an automatic repair.

The application is built around one project per process. When a project does not open, it starts again on a new
« Sans titre » ("Untitled") project and says why. The refused project is not changed.

A damaged history can be opened as a **copy**. The folder is copied, then `keepReadable()` removes from the copy every
row from the first unreadable one on. This is the only operation that deletes rows, and it never runs on the original.

## 9. What the tests prove

A loader called twice in the same process proves nothing: the second call can read what the first one left in memory.
So the test programs start themselves again as a **child process**. The child writes the project and ends. The parent
opens it and measures.

| Case | What is checked |
|---|---|
| Round trip | the state written by the child is the one that the parent rebuilds |
| Undo after a reload | the undo stack is there, and a fader movement is one entry |
| Undone command | it stays undone, and one redo gives it back |
| Mixed provenance | `user`, `copilot` and `generator` are replayed, and can be queried in SQL |
| Large project | 5,002 commands replay to the same state, in less than a minute |
| Truncated or corrupt file, newer schema | a named error, no crash |
| Copied folder | it opens elsewhere with the same state |
| Project from before patterns | it is migrated, and its clips are read as patterns of one row |
| Process killed at any moment | the project reopens; at most the last step is lost (`CrashFuzzTests.cpp`) |
| Project with a plugin | the level rendered after the reload is the level from before |

The last case needs the audio engine. It is in `core/engine/tests/PluginPersistenceTests.cpp`, with the ctest label
`audio`.
