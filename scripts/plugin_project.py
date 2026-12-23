# SPDX-License-Identifier: AGPL-3.0-only
# Copyright (C) 2026 Samy B and contributors

"""Writes a Proof Studio project holding N plugins of the person, for measuring.

    python scripts/plugin_project.py <folder.dawproj> <count> [<plugin>] [--canaux <channels>] [--notes]

The measurement of a small PC opens a project of 1, 5 and
20 plugins. It is written here as the application would have journaled it, a
command per row, schema 11: channels with Vital (free), each followed on its
insert by three free Valhalla effects, until there are N plugins. With a plugin
named, N channels with that one plugin each: what one more instance costs.
Nothing else, no note: what is measured is what the plugins cost. With --notes,
every channel plays one bar of quarter notes from the start: without it nothing
sounds, and --verify-qualite's first sound after Play never comes (the 28
failures of the big project, found).

The plugins are named, their identifier left unknown: the catalogue finds a
plugin by its name when the identifier differs (PluginCatalogue::find).
"""

import json
import os
import sqlite3
import sys
import time

SCHEMA = 11
ENVELOPE = 3
CROCKFORD = "0123456789ABCDEFGHJKMNPQRSTVWXYZ"
INSTRUMENT = "Vital"
EFFECTS = ["ValhallaSupermassive", "ValhallaFreqEcho", "ValhallaSpaceModulator"]

_last = [0]


def ulid() -> str:
    # Strictly increasing, as the application's are within one session.
    now = max(int(time.time() * 1000), _last[0] + 1)
    _last[0] = now
    value = (now << 80) | int.from_bytes(os.urandom(10), "big")
    return "".join(CROCKFORD[(value >> (5 * i)) & 31] for i in reversed(range(26)))


def plugin(name: str) -> dict:
    return {
        "bypassed": False,
        "id": ulid(),
        "params": [],
        "ref": {"format": "VST3", "identifier": "VST3-" + name, "name": name},
        "state": {"byteCount": 0, "digest": ""},
    }


def commands(
    count: int, only: str | None = None, channels: int = 0, notes: bool = False
) -> list[tuple[str, dict]]:
    rows: list[tuple[str, dict]] = []
    placed = 0
    channel = 0
    while placed < count or channel < channels:
        if placed >= count:
            # Past the plugins, channels with none, on their inserts (the big project of the measures).
            channel += 1
            rows.append(
                (
                    "track.add",
                    {"insertId": ulid(), "name": f"Canal {channel}", "trackId": ulid(), "volumeDb": 0.0},
                )
            )
            continue
        channel += 1
        track, insert = ulid(), ulid()
        first = only or INSTRUMENT
        rows.append(
            (
                "track.add",
                {"insertId": insert, "name": f"{first} {channel}", "trackId": track, "volumeDb": 0.0},
            )
        )
        rows.append(("plugin.insert", {"index": 0, "plugin": plugin(first), "trackId": track}))
        placed += 1
        if only:
            continue
        for index, effect in enumerate(EFFECTS):
            if placed == count:
                break
            rows.append(("plugin.insert", {"index": index, "plugin": plugin(effect), "trackId": insert}))
            placed += 1
    if notes:
        for track in [payload["trackId"] for kind, payload in rows if kind == "track.add"]:
            clip = ulid()
            rows.append(
                ("clip.create_midi", {"clipId": clip, "lengthBeats": 4.0, "startBeats": 0.0, "trackId": track})
            )
            for beat in range(4):
                rows.append(
                    (
                        "note.add",
                        {
                            "clipId": clip,
                            "id": ulid(),
                            "lengthBeats": 0.5,
                            "pitch": 60,
                            "startBeats": float(beat),
                            "velocity": 100,
                        },
                    )
                )
    return rows


def write(folder: str, count: int, only: str | None = None, channels: int = 0, notes: bool = False) -> None:
    os.makedirs(folder, exist_ok=True)
    database = os.path.join(folder, "project.db")
    if os.path.exists(database):
        raise SystemExit(f"{database} exists already")
    connection = sqlite3.connect(database)
    connection.executescript(
        """
        CREATE TABLE meta (key TEXT PRIMARY KEY, value TEXT NOT NULL);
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
            envelope_version INTEGER NOT NULL, group_id TEXT, group_label TEXT,
            CHECK ((kind IN ('execute','coalesce')) = (payload IS NOT NULL)),
            CHECK ((kind IN ('execute','coalesce')) = (type IS NOT NULL))
        );
        """
    )
    micros = int(time.time() * 1_000_000)
    connection.executemany(
        "INSERT INTO meta (key, value) VALUES (?, ?)",
        [
            ("schema_version", str(SCHEMA)),
            ("project_id", ulid()),
            ("created_at_micros", str(micros)),
            ("touched", "1"),
        ],
    )
    for offset, (kind, payload) in enumerate(commands(count, only, channels, notes)):
        connection.execute(
            "INSERT INTO journal (kind, command_id, at_micros, actor, type, payload, envelope_version)"
            " VALUES ('execute', ?, ?, 'user', ?, ?, ?)",
            (ulid(), micros + offset, kind, json.dumps(payload, separators=(",", ":"), sort_keys=True), ENVELOPE),
        )
    connection.commit()
    connection.close()


if __name__ == "__main__":
    arguments = sys.argv[1:]
    channels = 0
    if "--canaux" in arguments:
        at = arguments.index("--canaux")
        channels = int(arguments[at + 1])
        del arguments[at : at + 2]
    notes = "--notes" in arguments
    if notes:
        arguments.remove("--notes")
    if len(arguments) not in (2, 3):
        raise SystemExit(__doc__)
    write(arguments[0], int(arguments[1]), arguments[2] if len(arguments) == 3 else None, channels, notes)
