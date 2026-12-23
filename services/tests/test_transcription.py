# SPDX-License-Identifier: AGPL-3.0-only
# Copyright (C) 2026 Samy B and contributors

"""The audio made notes: what the transcribers do once their models have spoken, numpy alone.

The models themselves are proven equal to the packages they were copied from apart,
on a bench of the transcription, never here: the CI downloads no weights.
"""

from __future__ import annotations

import json
import sys

import numpy as np
import pytest

from daw_services import transcription
from daw_services.__main__ import main
from daw_services.transcription import basic_pitch, recaled


def held(
    frames: np.ndarray, onsets: np.ndarray, column: int, start: int, end: int, level: float = 0.9
) -> None:
    frames[start:end, column] = level
    onsets[start, column] = level


def test_a_held_note_is_one_note_at_its_pitch_and_time():
    frames = np.zeros((200, 88), dtype=np.float32)
    onsets = np.zeros((200, 88), dtype=np.float32)
    held(frames, onsets, 39, 20, 80)  # MIDI 60
    found = basic_pitch.notes(frames, onsets)
    assert [(n[2], round(n[3], 2)) for n in found] == [(60, 0.9)]
    onset, offset = found[0][0], found[0][1]
    assert onset == pytest.approx(20 * basic_pitch.HOP / basic_pitch.RATE, abs=1e-6)
    assert offset > onset


def test_a_note_shorter_than_the_minimum_is_not_written_and_the_range_is_kept():
    frames = np.zeros((200, 88), dtype=np.float32)
    onsets = np.zeros((200, 88), dtype=np.float32)
    held(frames, onsets, 39, 20, 25)  # 5 frames, under 128 ms
    held(frames, onsets, 70, 100, 160)  # MIDI 91, above a bass's 400 Hz
    held(frames, onsets, 10, 100, 160)  # MIDI 31
    found = basic_pitch.notes(frames, onsets, minimum_hz=27.5, maximum_hz=400.0)
    assert [n[2] for n in found] == [31]


def test_silence_gives_no_note_and_no_nan():
    frames = np.zeros((100, 88), dtype=np.float32)
    assert basic_pitch.notes(frames, frames.copy()) == []


def test_frame_times_step_back_at_each_window():
    times = basic_pitch._frame_times(400)
    step = basic_pitch.HOP / basic_pitch.RATE
    assert times[1] - times[0] == pytest.approx(step)
    assert times[basic_pitch.WINDOW_FRAMES] - times[basic_pitch.WINDOW_FRAMES - 1] < step


def test_a_failure_is_said_in_french(tmp_path, capsys):
    source = tmp_path / "rien.wav"
    source.write_bytes(b"")
    assert main(["transcrire", "--role", "melodie", "--input", str(source)]) == 1
    event = json.loads(capsys.readouterr().out.strip().splitlines()[-1])
    assert event["event"] == "error"
    assert event["message"].startswith("La transcription a échoué")


def test_without_the_drums_model_it_says_so_and_still_names_the_others(tmp_path, capsys, monkeypatch):
    monkeypatch.setattr(transcription, "drums_here", lambda: False)
    source = tmp_path / "boucle.wav"  # never read: the sentence comes first
    assert main(["transcrire", "--role", "batterie", "--input", str(source)]) == 1
    event = json.loads(capsys.readouterr().out.strip().splitlines()[-1])
    assert event == {"event": "error", "message": transcription.NO_DRUMS}
    monkeypatch.setitem(sys.modules, "daw_services.transcription.adtof", None)
    assert transcription.signature_of("melodie") == basic_pitch.SIGNATURE
    assert transcription.signature_of("basse") == basic_pitch.SIGNATURE


def test_a_fast_bass_roll_keeps_each_hit_on_its_own_attack():
    # Three hits 107 ms apart (16ths at 140 BPM), the first the loudest; Basic Pitch hears each 60 ms late.
    rate, hop = 22050, 128
    step = hop / rate
    envelope = np.zeros(200)
    for at, strength in ((0.0, 9.0), (0.107, 5.0), (0.214, 5.0)):
        envelope[int(round(at / step))] = strength
    heard = [(at + 0.06, at + 0.1, 36, 0.8) for at in (0.0, 0.107, 0.214)]
    starts = [onset for onset, *_ in recaled(heard, envelope, rate, hop)]
    assert starts == pytest.approx([0.0, 0.107, 0.214], abs=step)


def test_an_808_heard_with_its_octave_is_one_strike():
    # Basic Pitch hears an 808 and its octave a few ms apart: both go back to the one attack.
    rate, hop = 22050, 128
    step = hop / rate
    envelope = np.zeros(400)
    for at in (0.0, 0.975):
        envelope[int(round(at / step))] = 5.0
    heard = [(0.006, 0.9, 33, 0.8), (0.012, 0.9, 45, 0.8), (0.981, 1.9, 33, 0.8), (0.987, 1.9, 45, 0.8)]
    starts = [onset for onset, *_ in recaled(heard, envelope, rate, hop)]
    assert starts == pytest.approx([0.0, 0.0, 0.975, 0.975], abs=step)
