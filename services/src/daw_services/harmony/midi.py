# SPDX-License-Identifier: AGPL-3.0-only
# Copyright (C) 2026 Samy B and contributors

"""Standard MIDI files, read and written. Standard library only.

Enough of the format for what FL Studio exports and the corpus holds: types 0 and 1 (not 2, as mido),
running status, note on and off, program changes, tempo, time signature, track names. Everything else
is skipped by its declared length, which is what the format asks of a reader.
"""

from __future__ import annotations

import bisect
import struct
from dataclasses import dataclass, field

DRUM_CHANNEL = 9  # channel 10, counted from one


@dataclass(frozen=True)
class MidiNote:
    pitch: int
    velocity: int
    start: int  # ticks
    end: int  # ticks
    channel: int
    program: int = 0  # the channel's program when the note started (General MIDI, from 0)


@dataclass
class MidiTrack:
    name: str = ""
    notes: list[MidiNote] = field(default_factory=list)


@dataclass
class MidiFile:
    ticks_per_beat: int
    tracks: list[MidiTrack]
    tempo_bpm: float | None = None
    numerator: int = 4
    denominator: int = 4
    tempos: list[tuple[int, float]] = field(default_factory=list)  # (tick, bpm), every change, in order


class MidiError(ValueError):
    pass


def _variable(data: bytes, at: int) -> tuple[int, int]:
    value = 0
    for _ in range(4):
        if at >= len(data):
            raise MidiError("truncated variable-length number")
        byte = data[at]
        at += 1
        value = (value << 7) | (byte & 0x7F)
        if not byte & 0x80:
            return value, at
    raise MidiError("variable-length number longer than four bytes")


def _read_track(
    data: bytes, index: int, into: MidiFile, meters: list, changes: list
) -> tuple[MidiTrack, list]:
    """The track's name, and its notes as (pitch, velocity, start, end, channel, order of the note on);
    tempos, meters and program changes go to the file, each with its order: (tick, track, event)."""
    track = MidiTrack()
    notes: list[tuple[int, int, int, int, int, tuple[int, int, int]]] = []
    at = 0
    now = 0
    status = 0
    event = 0
    sounding: dict[tuple[int, int], list[tuple[int, int, tuple[int, int, int]]]] = {}

    while at < len(data):
        delta, at = _variable(data, at)
        now += delta
        event += 1
        if at >= len(data):
            raise MidiError("event without a status")

        running = status
        if data[at] & 0x80:
            status = data[at]
            at += 1
        elif status == 0:
            raise MidiError("running status before any status")

        if status == 0xFF:
            kind = data[at]
            length, at = _variable(data, at + 1)
            body = data[at : at + length]
            at += length
            if kind == 0x03 and not track.name:
                track.name = body.decode("latin-1").strip()
            elif kind == 0x51 and length == 3 and int.from_bytes(body, "big") > 0:
                into.tempos.append((now, 60_000_000 / int.from_bytes(body, "big")))
            elif kind == 0x58 and length >= 2:
                meters.append((now, body[0], 2 ** body[1]))
            elif kind == 0x2F:
                break
            status = running  # a meta event keeps the running status, as mido reads it (and AMT with it)
            continue

        if status in (0xF0, 0xF7):
            length, at = _variable(data, at)
            at += length
            status = 0
            continue

        kind = status & 0xF0
        channel = status & 0x0F
        size = 1 if kind in (0xC0, 0xD0) else 2
        if at + size > len(data):
            raise MidiError("truncated channel event")
        first = data[at]
        second = data[at + 1] if size == 2 else 0
        if (first | second) & 0x80:
            raise MidiError("data byte over 127")  # mido refuses the file too
        at += size

        if kind == 0xC0:
            changes.append(((now, index, event), channel, first))
        elif kind == 0x90 and second > 0:
            sounding.setdefault((channel, first), []).append((now, second, (now, index, event)))
        elif kind == 0x80 or (kind == 0x90 and second == 0):
            started = sounding.get((channel, first))
            if started:
                start, velocity, order = started.pop(0)
                if now > start:
                    notes.append((first, velocity, start, now, channel, order))

    # Notes never released end with the track.
    for (channel, pitch), starts in sounding.items():
        for start, velocity, order in starts:
            if now > start:
                notes.append((pitch, velocity, start, now, channel, order))
    return track, notes


def read(data: bytes) -> MidiFile:
    """A channel's program is the file's, every track merged by time (mido's order, which AMT reads); the
    tempos are sorted by tick, the later of a tick in force; the meter is the one held the longest up to the
    last note, 4/4 before the first (a score writes its pickup and its last short bar as meters of their own),
    the first of a tie."""
    if data[:4] != b"MThd" or len(data) < 14:
        raise MidiError("not a MIDI file")
    length = struct.unpack(">I", data[4:8])[0]
    kind, count, division = struct.unpack(">HHH", data[8:14])
    if kind == 2:
        raise MidiError("type 2: asynchronous tracks, which mido (and AMT with it) never merges")
    if division & 0x8000:
        raise MidiError("SMPTE time division is not supported")

    song = MidiFile(ticks_per_beat=division, tracks=[])
    meters: list[tuple[int, int, int]] = []
    changes: list[tuple[tuple[int, int, int], int, int]] = []
    read_notes = []
    at = 8 + length
    for index in range(count):
        if data[at : at + 4] != b"MTrk":
            raise MidiError("missing track chunk")
        size = struct.unpack(">I", data[at + 4 : at + 8])[0]
        track, notes = _read_track(data[at + 8 : at + 8 + size], index, song, meters, changes)
        song.tracks.append(track)
        read_notes.append(notes)
        at += 8 + size

    song.tempos.sort(key=lambda change: change[0])  # stable: at one tick, the later event is the one in force
    if song.tempos:
        song.tempo_bpm = [bpm for tick, bpm in song.tempos if tick == song.tempos[0][0]][-1]
    if meters:
        meters.sort(key=lambda meter: meter[0])
        if meters[0][0] > 0:
            meters.insert(0, (0, 4, 4))  # the standard's 4/4 before the first meter (120 BPM before a tempo)
        last = max((note[3] for notes in read_notes for note in notes), default=0)
        held: dict[tuple[int, int], int] = {}
        for (when, *meter), (after, *_) in zip(meters, meters[1:] + [(last,)], strict=True):
            held[tuple(meter)] = held.get(tuple(meter), 0) + max(0, min(after, last) - when)
        song.numerator, song.denominator = max(held, key=held.__getitem__)
    timeline: dict[int, tuple[list, list]] = {}
    for order, channel, program in sorted(changes):
        timeline.setdefault(channel, ([], []))[0].append(order)
        timeline[channel][1].append(program)
    for track, notes in zip(song.tracks, read_notes, strict=True):
        for pitch, velocity, start, end, channel, order in notes:
            orders, programs = timeline.get(channel, ([], []))
            before = bisect.bisect_left(orders, order)  # the changes before the note on
            track.notes.append(
                MidiNote(pitch, velocity, start, end, channel, programs[before - 1] if before else 0)
            )
        track.notes.sort(key=lambda note: (note.start, note.pitch))
    return song


# --- writing, for the tests and the bench's blind pairs ---------------------------------


def _write_variable(value: int) -> bytes:
    out = [value & 0x7F]
    value >>= 7
    while value:
        out.append((value & 0x7F) | 0x80)
        value >>= 7
    return bytes(reversed(out))


def write(song: MidiFile) -> bytes:
    chunks = []
    for index, track in enumerate(song.tracks):
        events: list[tuple[int, int, bytes]] = []
        if index == 0:
            for when, bpm in song.tempos or ([(0, song.tempo_bpm)] if song.tempo_bpm else []):
                events.append((when, 0, b"\xff\x51\x03" + round(60_000_000 / bpm).to_bytes(3, "big")))
        if index == 0:
            power = song.denominator.bit_length() - 1
            events.append((0, 0, bytes([0xFF, 0x58, 0x04, song.numerator, power, 24, 8])))
        if track.name:
            name = track.name.encode("latin-1")
            events.append((0, 0, b"\xff\x03" + _write_variable(len(name)) + name))
        programs = [0] * 16
        for note in sorted(track.notes, key=lambda n: n.start):
            if note.program != programs[note.channel]:
                programs[note.channel] = note.program
                events.append((note.start, 1, bytes([0xC0 | note.channel, note.program])))
            events.append((note.start, 2, bytes([0x90 | note.channel, note.pitch, note.velocity])))
            events.append((note.end, 1, bytes([0x80 | note.channel, note.pitch, 0])))
        events.sort(key=lambda event: (event[0], event[1]))

        body = bytearray()
        now = 0
        for when, _, payload in events:
            body += _write_variable(when - now) + payload
            now = when
        body += b"\x00\xff\x2f\x00"
        chunks.append(b"MTrk" + struct.pack(">I", len(body)) + bytes(body))

    header = struct.pack(">HHH", 1, len(song.tracks), song.ticks_per_beat)
    return b"MThd" + struct.pack(">I", 6) + header + b"".join(chunks)
