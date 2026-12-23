# SPDX-License-Identifier: AGPL-3.0-only
# Copyright (C) 2026 Samy B and contributors

"""The corpus pipeline, on corpora written here: nothing of the user's work is in the repository."""

from __future__ import annotations

import json
import os
from pathlib import Path

import pytest

from daw_services.__main__ import main
from daw_services.harmony import corpus, midi
from daw_services.harmony.theory import Key, degree_index, detect_chord, detect_key, diatonic_index, parse_key

FIXTURE = Path(__file__).parent / "fixtures" / "style-small.json"
PPQ = 96
STEP = PPQ // 4

# Two bars of a minor line on the sixteenth grid: (step, length, degree offset from the tonic).
PHRASE = [
    (0, 2, 0),
    (2, 2, 3),
    (4, 4, 7),
    (8, 2, 5),
    (10, 2, 3),
    (12, 4, 2),
    (16, 3, 0),
    (19, 1, -2),
    (20, 4, 0),
]


def line(tonic: int, octave: int = 5, channel: int = 0, name: str = "Lead") -> midi.MidiTrack:
    notes = [
        midi.MidiNote(
            12 * octave + tonic + offset,
            100 if step % 4 == 0 else 80,
            step * STEP,
            (step + length) * STEP,
            channel,
        )
        for step, length, offset in PHRASE
    ]
    return midi.MidiTrack(name=name, notes=notes)


def chords(tonic: int) -> midi.MidiTrack:
    # i, VI, VII, i in natural minor: one bar each.
    shapes = [(0, 3, 7), (8, 12, 15), (10, 14, 17), (0, 3, 7)]
    notes = [
        midi.MidiNote(48 + tonic + interval, 90, bar * 16 * STEP, (bar + 1) * 16 * STEP, 0)
        for bar, shape in enumerate(shapes)
        for interval in shape
    ]
    return midi.MidiTrack(name="Keys", notes=notes)


def drums() -> midi.MidiTrack:
    notes = [
        midi.MidiNote(42, 90, step * STEP, (step + 1) * STEP, midi.DRUM_CHANNEL) for step in range(0, 32, 2)
    ]
    return midi.MidiTrack(name="Hats", notes=notes)


def save(folder: Path, name: str, *tracks: midi.MidiTrack, bpm: float = 140.0) -> Path:
    path = folder / name
    path.write_bytes(midi.write(midi.MidiFile(PPQ, list(tracks), tempo_bpm=bpm)))
    return path


@pytest.fixture
def raw(tmp_path: Path) -> Path:
    folder = tmp_path / "raw"
    folder.mkdir()
    save(folder, "a-minor.mid", line(9), chords(9), drums())
    save(folder, "f-sharp-minor.mid", line(6, octave=5), chords(6), bpm=150.0)
    return folder


# --- the file format -------------------------------------------------------------


def test_a_file_written_reads_back() -> None:
    song = midi.MidiFile(PPQ, [line(9), drums()], tempo_bpm=140.0)
    back = midi.read(midi.write(song))
    assert back.ticks_per_beat == PPQ
    assert back.tempo_bpm == pytest.approx(140.0, abs=0.01)
    assert back.tracks[0].name == "Lead"
    assert back.tracks[0].notes == song.tracks[0].notes
    assert back.tracks[1].notes[0].channel == midi.DRUM_CHANNEL


def test_running_status_and_note_on_at_zero_velocity() -> None:
    # One track: note on 60, then running status for a note on 60 at velocity 0 (an off).
    body = bytes([0x00, 0x90, 60, 100, 0x60, 60, 0, 0x00, 0xFF, 0x2F, 0x00])
    data = (
        b"MThd"
        + (6).to_bytes(4, "big")
        + bytes([0, 0, 0, 1, 0, PPQ])
        + b"MTrk"
        + len(body).to_bytes(4, "big")
        + body
    )
    song = midi.read(data)
    assert song.tracks[0].notes == [midi.MidiNote(60, 100, 0, 0x60, 0)]


def test_a_file_that_is_not_midi_is_refused() -> None:
    with pytest.raises(midi.MidiError):
        midi.read(b"RIFF....")


END = bytes([0x00, 0xFF, 0x2F, 0x00])


def smf(*tracks: bytes) -> bytes:
    """A type-1 file of raw track bodies, each given without its end of track."""
    head = b"MThd" + (6).to_bytes(4, "big") + bytes([0, 1, 0, len(tracks), 0, PPQ])
    return head + b"".join(b"MTrk" + len(t + END).to_bytes(4, "big") + t + END for t in tracks)


def test_a_type_2_file_is_refused_as_mido_refuses_to_merge_it() -> None:
    file = smf(bytes([0x00, 0x90, 60, 100, 0x60, 0x80, 60, 0]))
    assert midi.read(file).tracks[0].notes
    with pytest.raises(midi.MidiError, match="type 2"):
        midi.read(file[:9] + bytes([2]) + file[10:])


def tempo(bpm: float) -> bytes:
    return b"\xff\x51\x03" + round(60_000_000 / bpm).to_bytes(3, "big")


def meter(numerator: int, power: int) -> bytes:
    return bytes([0xFF, 0x58, 0x04, numerator, power, 24, 8])


def test_a_channels_program_is_the_files_every_track_merged_by_time() -> None:
    # Track 0 sets channel 3 to 33, then to 81 at 96; track 1 plays it at 0 and at 96, after the change.
    setup = bytes([0x00, 0xC2, 33, 0x60, 0xC2, 81])
    play = bytes([0x00, 0x92, 60, 100, 0x30, 0x82, 60, 0, 0x30, 0x92, 62, 100, 0x30, 0x82, 62, 0])
    assert [n.program for n in midi.read(smf(setup, play)).tracks[1].notes] == [33, 81]
    # At the same tick, track 0 comes first: its note keeps the program before track 1's change.
    first = bytes([0x00, 0xC2, 33, 0x60, 0x92, 60, 100, 0x30, 0x82, 60, 0])
    later = bytes([0x60, 0xC2, 81])
    assert [n.program for n in midi.read(smf(first, later)).tracks[0].notes] == [33]


def test_the_tempos_are_sorted_by_tick_and_the_meter_is_the_one_held_the_longest() -> None:
    late = bytes([0x81, 0x40]) + tempo(140.0) + bytes([0x00]) + meter(3, 2)
    early = bytes([0x00]) + tempo(90.0) + bytes([0x00]) + meter(6, 3)
    song = midi.read(smf(late, early))
    assert [(tick, round(bpm)) for tick, bpm in song.tempos] == [(0, 90), (192, 140)]
    assert song.tempo_bpm == pytest.approx(90.0, abs=0.01)
    assert (song.numerator, song.denominator) == (6, 8)  # no note: every meter holds nothing, the first
    song = midi.read(smf(bytes([0x00]) + tempo(120.0), bytes([0x00]) + tempo(90.0)))
    assert song.tempo_bpm == pytest.approx(90.0, abs=0.01)  # two at tick 0: the later, as mido plays it
    # No meter for 8 beats: the standard's 4/4 holds them, the 3/4 after it only 4.
    note = bytes([0x00, 0x90, 60, 100]) + midi._write_variable(12 * PPQ) + bytes([0x80, 60, 0])
    song = midi.read(smf(midi._write_variable(8 * PPQ) + meter(3, 2), note))
    assert (song.numerator, song.denominator) == (4, 4)
    # PDMX writes a pickup as a meter of its own, and the last short bar: 1/4, 4/4 for 28 beats, 3/4.
    score = (
        bytes([0x00])
        + meter(1, 2)
        + bytes([0x60])
        + meter(4, 2)
        + midi._write_variable(28 * PPQ)
        + meter(3, 2)
    )
    note = bytes([0x00, 0x90, 60, 100]) + midi._write_variable(32 * PPQ) + bytes([0x80, 60, 0])
    song = midi.read(smf(score, note))
    assert (song.numerator, song.denominator) == (4, 4)
    # POP909 writes 4/4 then 1/4 at tick 0: the later is the one in force (and read as 4/4 by the bars).
    song = midi.read(smf(bytes([0x00]) + meter(4, 2) + bytes([0x00]) + meter(1, 2), note))
    assert (song.numerator, song.denominator) == (1, 4)


def test_a_meta_event_keeps_the_running_status_and_a_data_byte_over_127_is_refused() -> None:
    name = bytes([0x00, 0xFF, 0x03, 0x01]) + b"x"
    song = midi.read(smf(bytes([0x00, 0x90, 60, 100]) + name + bytes([0x60, 60, 0])))
    assert song.tracks[0].notes == [midi.MidiNote(60, 100, 0, 0x60, 0)]
    with pytest.raises(midi.MidiError):
        midi.read(smf(bytes([0x00, 0x90, 60, 0xC8, 0x60, 0x80, 60, 0])))


# --- the rules, the same as the C++ ones -------------------------------------------


def test_the_rules_agree_with_the_generator() -> None:
    # The cases GenerationTests.cpp pins for Harmony.cpp.
    a_minor = Key(9, True)
    for pitch in range(128):
        index = diatonic_index(pitch, a_minor)
        assert (index is not None) == ((pitch - 9) % 12 in (0, 2, 3, 5, 7, 8, 10))
    assert diatonic_index(69, a_minor) == 35
    assert detect_key([(p, 1.0) for p in (57, 60, 64, 57, 59, 62, 64, 65, 67)]) == a_minor
    assert detect_chord([(53, 1.0), (57, 1.0), (60, 1.0)], a_minor) == 5
    assert detect_chord([(57, 1.0), (60, 1.0), (64, 1.0)], a_minor) == 0
    assert parse_key("F#m") == Key(6, True)
    assert parse_key("Bb") == Key(10, False)
    assert parse_key("sombre") is None


def test_the_rules_accept_the_raised_seventh_of_the_minor() -> None:
    # The cases GenerationTests.cpp pins for degreeIndex.
    a_minor = Key(9, True)
    c_major = Key(0, False)
    for pitch in range(128):
        index = degree_index(pitch, a_minor)
        assert (index is not None) == ((pitch - 9) % 12 in (0, 2, 3, 5, 7, 8, 10, 11))
    assert degree_index(68, a_minor) == diatonic_index(67, a_minor)  # G# is the seventh degree
    assert diatonic_index(68, a_minor) is None  # the generator's scale does not change
    assert degree_index(66, a_minor) is None  # F#: the melodic minor is not in the rule
    assert degree_index(70, c_major) is None  # Bb: nothing raised in major
    assert degree_index(71, c_major) == diatonic_index(71, c_major)


def test_a_raised_seventh_is_counted_not_refused() -> None:
    a_minor = Key(9, True)
    tables, report = corpus.Tables(), corpus.Report()
    events = [corpus.Event(0, 4, 69, 100), corpus.Event(4, 4, 68, 100), corpus.Event(8, 4, 69, 100)]
    corpus.count_line(tables, events, a_minor, 16, report, "melody")
    assert report.out_of_key == 0
    assert report.in_key == 3
    assert tables.degree["s"][6] == 1
    assert tables.interval[""][-1] == 1
    assert tables.interval[""][1] == 1


# --- the pipeline -------------------------------------------------------------------


def test_the_same_phrase_in_two_keys_counts_as_one_thing(raw: Path) -> None:
    model, report = corpus.build(raw)
    assert report.kept == 2
    assert report.keys == {"Am": 1, "F#m": 1}
    assert report.out_of_key == 0

    melody = model["roles"]["melody"]
    # Every interval context was seen exactly twice: once per key.
    assert all(count % 2 == 0 for counts in melody["interval"].values() for count in counts.values())
    assert melody["interval"][""]["2"] == 4  # a third up, A to C then C to E: twice per phrase, two keys


def test_roles_are_read_from_the_tracks(raw: Path) -> None:
    model, report = corpus.build(raw)
    assert report.tracks == {"melody": 2, "bass": 0, "chords": 2, "rhythm": 1}
    # The chords give i VI VII i, in degrees, in both keys.
    progression = model["roles"]["chords"]["progression"]
    assert progression["0"] == {"5": 2}
    assert progression["0,5"] == {"6": 2}
    assert progression["0,5,6"] == {"0": 2}
    # The hats: one onset every eighth.
    assert model["roles"]["rhythm"]["rhythm"]["|"] == {"2": 15}


def test_duplicates_and_played_tracks_are_refused_and_said(raw: Path) -> None:
    (raw / "copie.mid").write_bytes((raw / "a-minor.mid").read_bytes())
    save(raw, "renamed.mid", line(9), chords(9), drums(), bpm=141.0)  # other bytes, same notes
    played = midi.MidiTrack(
        name="Played",
        notes=[midi.MidiNote(60 + i % 5, 90, i * STEP + 7, i * STEP + 20, 0) for i in range(16)],
    )
    save(raw, "joue.mid", played)
    (raw / "casse.mid").write_bytes(b"MThd\x00\x00\x00\x06\x00\x01\x00\x01")

    _, report = corpus.build(raw)
    assert report.kept == 2
    reasons = "\n".join(report.refused)
    assert "copie.mid: doublon" in reasons
    assert "renamed.mid: mêmes notes" in reasons
    assert "hors grille" in reasons
    assert "casse.mid: illisible" in reasons


def test_the_csv_overrides_what_the_notes_say(raw: Path, tmp_path: Path) -> None:
    annotations = tmp_path / "corpus.csv"
    annotations.write_text("file;bpm;key;roles\na-minor.mid;90;C;Lead=bass\n", encoding="utf-8")
    model, report = corpus.build(raw, annotations)
    assert report.key_sources == {"csv": 1, "detected": 1}
    assert report.keys == {"C": 1, "F#m": 1}
    assert report.tracks["bass"] == 1
    assert 90.0 in report.tempos
    assert model["roles"]["bass"]["interval"]


def test_the_contract_fixture_is_what_the_pipeline_writes(raw: Path) -> None:
    """The C++ side loads this file (GenerationTests.cpp): both ends are pinned to it."""
    model, _ = corpus.build(raw)
    model["stats"] = {}
    written = json.dumps(model, ensure_ascii=False, indent=1, sort_keys=True)
    if os.environ.get("DAW_UPDATE_FIXTURES"):
        FIXTURE.parent.mkdir(exist_ok=True)
        FIXTURE.write_text(written, encoding="utf-8")
    assert FIXTURE.read_text(encoding="utf-8") == written


def test_the_command_line_writes_the_model_and_the_report(raw: Path, tmp_path: Path) -> None:
    out = tmp_path / "generation" / "markov.json"
    assert main(["corpus", "build", "--raw", str(raw), "--out", str(out)]) == 0
    model = json.loads(out.read_text(encoding="utf-8"))
    assert model["format"] == "daw-ia.style"
    assert model["origin"] == "corpus"
    assert (
        (tmp_path / "generation" / "markov-rapport.txt")
        .read_text(encoding="utf-8")
        .startswith("fichiers : 2")
    )


def test_an_empty_corpus_says_so_and_writes_nothing(tmp_path: Path) -> None:
    out = tmp_path / "markov.json"
    assert main(["corpus", "build", "--raw", str(tmp_path / "absent"), "--out", str(out)]) == 1
    assert not out.exists()
