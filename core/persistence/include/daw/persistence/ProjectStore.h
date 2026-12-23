// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "daw/domain/Result.h"
#include "daw/domain/command/BusObserver.h"
#include "daw/domain/command/CommandBus.h"
#include "daw/persistence/Database.h"
#include "daw/persistence/ProjectFolder.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace daw::persistence
{

// The project on disk: an append-only journal in SQLite, next to the
// content-addressed store.
//
// Nothing is ever updated and nothing is ever deleted here. A command that was
// undone keeps its row, and the undo keeps its own; the undo stack is a view
// derived from the sequence, not a table. That is what makes an arrangement
// branch possible: a branch is a pointer into the whole history, and an
// erased history has nowhere to point.
//
// Coalescing is written as a new row rather than as an update of the one
// before it, so a fader sweep leaves every value it went through. The loader
// keeps the last payload of an entry, which is the merged form the bus itself
// would replay. It is safe to fold them because the bus only ever merges with
// the top of the undo stack: any other event in between breaks the merge, so
// a coalesce row always follows the execute row it belongs to.
//
// Threading: the store observes the bus, so it is written from the bus thread
// and from there only. One writer, by construction.
class ProjectStore final : public domain::BusObserver
{
public:
    // The schema this build writes. A project carrying an older version is
    // migrated on open; a project carrying a newer one is refused, because
    // guessing what a future column meant is how projects get corrupted.
    //
    //   1  the journal, the meta table, the index by command
    //   2  an index by actor: "what did the copilot change" is the first
    //      question this journal will be asked, and it is the step that makes
    //      the migration chain run on a real project instead of only on an
    //      empty one.
    //   3  the group: which history entry a command belongs to, and the label
    //      that entry shows. Two columns and not a rewriting of anything —
    //      each command keeps its own row, and the group is what tells a
    //      reopened project that three rows were one Ctrl+Z.
    // 4  no column at all: the pattern model changed what
    //      clip.create_midi means and not what it writes, so an older project
    //      opens by replaying, untouched. The number exists for the other
    //      direction — a project where a pattern is laid twice would replay
    //      into an older build as two patterns it cannot tell apart, and this
    //      is what makes that build refuse instead of lie.
    //   5  no column either: it files every block on a playlist line, and a
    // payload without one reads as the line the playlist drew. The
    // number is, again, for the other direction — an earlier build would drop
    //      the line of every dragged block without saying so.
    //   6  no column: effects of the DAW, whose parameters are in
    // their own units, and a mix role on a track. An earlier build would drop
    //      the role without saying so.
    //   7  no column: the direction by references, one verb,
    // direction.set. An earlier build would refuse it at replay, half-way;
    //      the number makes it refuse the project at opening, said once.
    // 8  no column: a block keeps a part of its pattern.
    //   9  no column: a block plays longer than its pattern, which repeats in
    // it.
    //  10  no column: a block repeats its pattern only when asked, a pattern's
    // length can be fixed by hand.
    //  11  no column: inserts as FL, 125 of them, a channel on an insert of
    // its own, an effect moved from one strip to another.
    // The application moves an older project's effects to
    //      inserts when it opens it (openedAtSchema).
    //  12  no column: a sample is played as its page says, sample.edit and an
    // edit inside a sample of track.set_sample and audio.place.
    // A build of version 11 would refuse the verb half-way
    //      and play the other samples whole.
    //  13  no column: plugin.set_sidechain, and the strip an internal compressor
    // listens to inside a plugin. A build of
    //      version 12 would refuse the verb and play the 808 unducked.
    //  14  no column: the internal limiter, daw.limiter, a plugin a build of
    // version 13 would refuse at replay.
    // 15  no column: the internal reverb and echo, daw.reverb and daw.delay,
    // refused by a build of version 14.
    //  16  no column: a note sings a syllable, note.set_lyrics and a lyric on
    // a note. A build of version 15 would
    //      refuse the verb and write the notes back without their lyrics.
    //  17  no column: the piano of Proof, daw.piano, an internal instrument
    // inside plugin.insert, and what
    //      it tightens (one per channel, first of its chain, never beside a
    //      sample). A build of version 16 would refuse it at replay.
    // 18  no column: a playlist line silenced, lane.set_muted.
    // A build of version 17 would refuse the verb
    //      and play the line.
    // 19  no column: a note glides, note.set_glide and a glide on a note.
    // A build of version 18 would refuse
    //      the verb and write the notes back without their glide.
    static constexpr std::int64_t schemaVersion = 19;

    ~ProjectStore() override;

    ProjectStore(const ProjectStore&) = delete;
    ProjectStore& operator=(const ProjectStore&) = delete;
    ProjectStore(ProjectStore&&) = delete;
    ProjectStore& operator=(ProjectStore&&) = delete;

    [[nodiscard]] static domain::Result<std::unique_ptr<ProjectStore>> open(ProjectFolder folder);

    [[nodiscard]] const ProjectFolder& folder() const noexcept { return folder_; }
    [[nodiscard]] const std::string& projectId() const noexcept { return projectId_; }
    [[nodiscard]] std::int64_t versionOnDisk() const noexcept { return versionOnDisk_; }
    // The schema the project carried when it was opened, before migrating:
    // 0 for a project just created. What an opening may still have to bring
    // up to date in the state itself (the inserts of schema 11).
    [[nodiscard]] std::int64_t openedAtSchema() const noexcept { return openedAtSchema_; }

    // What a replay put back. rows counts what the journal held, including the
    // coalesce rows that were folded into the entry they belong to.
    struct ReplayReport
    {
        std::size_t rows{0};
        std::size_t commands{0};
        std::size_t undone{0};
        std::size_t redone{0};
    };

    // Replays the journal into a bus whose project is empty. The store does
    // not record while it replays: a replay is not a new history.
    [[nodiscard]] domain::Result<ReplayReport> replayInto(domain::CommandBus& bus);

    // The first row the last replay could not put back (its group's first row),
    // 0 when it replayed or failed before reading any row.
    [[nodiscard]] std::int64_t unreadableRow() const noexcept { return unreadableRow_; }

    // Keeps the journal up to its last readable entry: replays it
    // on buses of its own and deletes every row from the first one that does
    // not replay. Gives the number of rows deleted. Meant for a copy of a
    // project, never for the folder a person opened.
    [[nodiscard]] domain::Result<std::size_t> keepReadable();

    // From here on, every receipt of that bus becomes a row. The store
    // observes one bus at a time, and stops observing the moment it is asked
    // to: an observer left behind on a bus that outlives it is a crash.
    void startRecording(domain::CommandBus& bus);
    void stopRecording();

    // An observer cannot return a Result, so a write that failed is kept here
    // and reported by the next call. It is checked when a project is closed,
    // and it is the reason close() can say "this project was not fully saved"
    // instead of a silent loss.
    //
    // A row that could not be written is not dropped:
    // it waits in memory, in order, with every row after it, and each
    // flush() tries them again. The status is the last failure while rows
    // wait, and healthy again once they are all on disk.
    [[nodiscard]] domain::Result<void> status() const;

    // One journal row, as it goes on disk: built from the receipt the moment
    // the bus hands it over, so it no longer depends on the command.
    struct JournalRow
    {
        std::string kind;
        std::string commandId;
        std::int64_t atMicros{0};
        std::string actor;
        std::optional<std::string> contextDigest;
        std::optional<std::int64_t> contextBytes;
        std::optional<std::string> type;
        std::optional<std::string> gestureId;
        std::optional<std::string> payload;
        std::optional<std::string> groupId;
        std::optional<std::string> groupLabel;
    };

    // Writes the rows that wait, in one transaction. Nothing to do: ok.
    domain::Result<void> flush();
    [[nodiscard]] std::size_t pendingRows() const noexcept { return pending_.size(); }
    [[nodiscard]] const std::vector<JournalRow>& pending() const noexcept { return pending_; }

    // Appends rows written elsewhere: the rows another store could not write,
    // into a copy of its folder ("Enregistrer ailleurs").
    domain::Result<void> append(const std::vector<JournalRow>& rows);

    // For the tests and the checks only: every write fails as a full disk
    // would, until it is given back.
    void failWritesForTest(bool failing) noexcept { failWrites_ = failing; }

    // Moves the write-ahead log into the database file without closing
    // anything, so the folder can be copied while the session runs. It is what
    // an explicit "save" does: the commands were already written, one
    // transaction each, and this only moves them out of the -wal.
    [[nodiscard]] domain::Result<void> save();

    // A copy of the project in `target`, a folder that must not exist yet
    // (« Enregistrer sous »): the database written whole and
    // consistent by SQLite itself (VACUUM INTO), whatever its write-ahead log
    // holds, and every other file of the folder copied. The folder a person
    // has open is never copied file by file: its -wal and -shm are live, and
    // from a network share the copy of them failed. Rows still waiting in
    // memory are not in the copy: the caller writes them.
    [[nodiscard]] domain::Result<void> copyTo(const std::filesystem::path& target);

    // « Ranger le projet ». A blob is alive when
    // a digest of it is written in the journal (a payload, undone commands
    // included, since Ctrl+Y brings them back, or a provenance) or in a row
    // still waiting in memory. What the store holds and nothing names, and
    // was written before `olderThan`, is what tidying moves to
    // blobs/.corbeille: a separation refused, a take abandoned. Never
    // automatic.
    struct Untidy
    {
        std::vector<std::filesystem::path> files;
        std::uint64_t bytes{0};
    };
    [[nodiscard]] domain::Result<Untidy> untidy(std::filesystem::file_time_type olderThan);
    // Moves them to the bin, one folder per tidying. Gives how many moved.
    [[nodiscard]] domain::Result<std::size_t> tidy(std::filesystem::file_time_type olderThan);
    // At opening: the bin of an earlier session is emptied, but for a file a
    // row names again, put back where it was. Gives how many were deleted.
    [[nodiscard]] domain::Result<std::size_t> emptyBin();

    // Checkpoints the write-ahead log and closes the connection, so the folder
    // copies as one database file plus its blobs.
    [[nodiscard]] domain::Result<void> close();

    [[nodiscard]] std::size_t rowCount();

    // Whether anything was done in the project besides its start:
    // read from meta at launch instead of replaying the
    // whole last "Sans titre". A project without the mark (written before)
    // counts as touched.
    [[nodiscard]] bool touched();

    // From now on, the first row recorded marks the project touched.
    // `startUntouched` first writes it untouched: a project just started.
    void watchTouch(bool startUntouched);

private:
    ProjectStore(ProjectFolder folder, Database database);

    void onExecuted(const domain::Receipt& receipt) override;
    void onCoalesced(const domain::Receipt& receipt) override;
    void onUndone(const domain::Receipt& receipt) override;
    void onRedone(const domain::Receipt& receipt) override;

    void record(std::string_view kind, const domain::Receipt& receipt);
    // The end of a group's receipts: its rows written in one transaction.
    void closeGroup();
    [[nodiscard]] static JournalRow rowOf(std::string_view kind, const domain::Receipt& receipt);

    [[nodiscard]] domain::Result<void> migrate();

    // Adds the two group columns unless they are already there. SQLite cannot
    // say "if not exists" about a column, and a migration that refuses to run
    // twice is one that breaks a project someone has already repaired.
    [[nodiscard]] domain::Result<void> addGroupColumns();
    [[nodiscard]] domain::Result<void> readIdentity();
    [[nodiscard]] domain::Result<std::int64_t> readSchemaVersion();
    [[nodiscard]] domain::Result<std::string> readMeta(std::string_view key);
    [[nodiscard]] domain::Result<void> writeMeta(std::string_view key, std::string_view value);

    ProjectFolder folder_;
    Database database_;
    std::string projectId_;
    std::int64_t versionOnDisk_{0};
    std::int64_t openedAtSchema_{0};
    domain::CommandBus* recordingBus_{nullptr};
    domain::ObserverToken recordingToken_{};
    bool recording_{false};
    domain::Error writeError_{};
    std::vector<JournalRow> pending_;
    std::size_t groupRows_{0}; // the rows of the group being notified, at the end of pending_

    // Every digest the journal and the waiting rows name.
    [[nodiscard]] domain::Result<std::set<std::string>> namedDigests();
    bool failWrites_{false};
    std::int64_t unreadableRow_{0};
    bool watchingTouch_{false};
};

} // namespace daw::persistence
