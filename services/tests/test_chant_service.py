# SPDX-License-Identifier: AGPL-3.0-only
# Copyright (C) 2026 Samy B and contributors

"""The service of singing: its protocol and its file, with the fake singer.

It runs the service of sounds' loop; what that loop does for every method (the queue, a refused model, the
float WAV) is proven in test_sons_service.py.
"""

from __future__ import annotations

import json
import sys
import threading
from pathlib import Path

import numpy as np
import pytest
from test_sons_service import Pipe

from daw_services import chant
from daw_services.chant.fake import FakeModel
from daw_services.sons import read_float_wav

LEAD = Path(__file__).parent / "fixtures" / "chant-demo.json"


def start(delay: float = 0.0) -> Pipe:
    def load(said):
        said({"event": "checked", "signature": FakeModel.signature})
        return FakeModel(delay)

    pipe = Pipe()
    threading.Thread(target=chant.run, args=(load, pipe, pipe), daemon=True).start()
    return pipe


def phrase() -> dict:
    """The demonstration's lead, its words under its notes."""
    found = json.loads(LEAD.read_text(encoding="utf-8"))
    return {"bpm": found["bpm"], "language": found["lang"], "notes": found["notes"]}


def pitch_of(samples: np.ndarray, rate: int) -> float:
    """The MIDI pitch of the loudest partial."""
    spectrum = np.abs(np.fft.rfft(samples * np.hanning(len(samples))))
    return 69 + 12 * np.log2(np.argmax(spectrum) * rate / len(samples) / 440.0)


def test_a_phrase_is_sung_note_by_note_from_the_pattern_s_start(tmp_path) -> None:
    pipe, asked = start(), phrase()
    pipe.send(id=1, method="sing", output=str(tmp_path / "a.wav"), **asked)
    assert [pipe.next()["event"] for _ in range(3)] == ["checked", "loaded", "sing"]
    samples, rate = read_float_wav(tmp_path / "a.wav")
    second = 60.0 / asked["bpm"]
    last = max(n["start"] + n["length"] for n in asked["notes"])
    assert samples.shape == (1, round(last * second * rate))  # ends with its last note, to the sample
    for note in asked["notes"]:
        begin = int((note["start"] + 0.1 * note["length"]) * second * rate)
        end = int((note["start"] + 0.9 * note["length"]) * second * rate)
        assert abs(pitch_of(samples[0, begin:end], rate) - note["pitch"]) < 0.5
    pipe.lines.put(None)


def test_the_same_request_gives_the_same_bytes(tmp_path) -> None:
    pipe = start()
    for name in ("a.wav", "b.wav"):
        pipe.send(id=1, method="sing", output=str(tmp_path / name), **phrase())
    assert [pipe.next()["event"] for _ in range(4)] == ["checked", "loaded", "sing", "sing"]
    assert (tmp_path / "a.wav").read_bytes() == (tmp_path / "b.wav").read_bytes()
    pipe.lines.put(None)


def test_a_phrase_in_flight_stops_and_writes_nothing(tmp_path) -> None:
    pipe = start(delay=30.0)
    pipe.send(id=1, method="sing", output=str(tmp_path / "a.wav"), **phrase())
    assert [pipe.next()["event"] for _ in range(2)] == ["checked", "loaded"]
    pipe.send(id=1, method="cancel")
    assert pipe.next() == {"id": 1, "event": "cancelled"}
    assert not (tmp_path / "a.wav").exists()
    pipe.lines.put(None)


def test_a_phrase_without_notes_is_an_error_in_french(tmp_path) -> None:
    pipe = start()
    pipe.send(id=1, method="sing", output=str(tmp_path / "a.wav"), bpm=120, notes=[])
    assert [pipe.next()["event"] for _ in range(2)] == ["checked", "loaded"]
    answer = pipe.next()
    assert (answer["event"], answer["code"]) == ("error", "failed") and "aucune note" in answer["message"]
    assert answer["message"].startswith("Le chant a échoué : ")  # not the sounds' words
    pipe.send(id=2, method="sound", prompt="kick", seconds=1, seed=0, output=str(tmp_path / "b.wav"))
    assert pipe.next()["message"] == "requête inconnue"  # the sounds' method is not this service's
    pipe.lines.put(None)


def test_a_text_is_cut_in_syllables_without_loading_the_model() -> None:
    pytest.importorskip("pyphen")
    pipe = start()
    pipe.send(id=1, method="syllables", text="Counting papers in the morning", language="en")
    answer = pipe.next()  # no « checked », no « loaded »: the model was never asked
    assert answer["event"] == "syllables"
    assert answer["words"] == [["Count", "ing"], ["pa", "pers"], ["in"], ["the"], ["morn", "ing"]]
    pipe.lines.put(None)


def test_the_real_singer_reads_a_phrase_as_words_held_and_rests() -> None:
    """What SoulX-Singer is given, without the model: a held word is one word, a gap is a rest."""
    from daw_services.chant import soulx

    request = {
        "bpm": 120,
        "notes": [
            {"start": 0.0, "length": 1.0, "pitch": 60, "word": "nobody"},
            {"start": 1.0, "length": 1.0, "pitch": 62, "word": "nobody", "held": True},
            {"start": 2.0, "length": 1.0, "pitch": 64, "word": "nobody", "held": True},
            {"start": 4.0, "length": 2.0, "pitch": 65, "word": "else"},
        ],
    }
    meta = soulx.meta_of(request, -12, lambda words, language: [w.upper() for w in words])
    assert meta["text"] == "<SP> nobody nobody nobody <SP> else <SP>"
    assert meta["note_type"] == "1 2 3 3 1 2 1"
    assert meta["note_pitch"] == "0 48 50 52 0 53 0"  # an octave down, the rests left at 0
    assert meta["duration"] == "0.300 0.500 0.500 0.500 0.500 1.000 0.300"
    assert meta["language"] == "English" and meta["phoneme"].split()[1] == "NOBODY"

    # The same word twice is two words: only `held` makes one of two notes.
    twice = {
        "bpm": 120,
        "notes": [{"start": float(i), "length": 1.0, "pitch": 60, "word": "la"} for i in (0, 1)],
    }
    assert soulx.meta_of(twice, 0, lambda words, language: words)["note_type"] == "1 2 2 1"


def test_a_folder_without_its_description_is_refused_in_french(tmp_path) -> None:
    from daw_services.chant import soulx
    from daw_services.sons import Refused

    with pytest.raises(Refused, match="chant.json") as refused:
        soulx.check(tmp_path, lambda event: None)
    assert refused.value.code == "absent"
    (tmp_path / "chant.json").write_text(
        '{"python": "p", "code": "c", "modele": "absent.pt", "voix": {}}', encoding="utf-8"
    )
    with pytest.raises(Refused, match="Il manque le modèle"):
        soulx.check(tmp_path, lambda event: None)


def test_one_process_sings_the_requests_of_a_file(tmp_path, capfd) -> None:
    """How Proof calls it: the request in a file, the events on stdout, the process gone at the end."""
    from daw_services.chant.__main__ import main

    asked = {"id": 1, "method": "sing", "output": str(tmp_path / "a.wav"), **phrase()}
    (tmp_path / "demandes.jsonl").write_text(json.dumps(asked) + chr(10), encoding="utf-8")
    out = sys.stdout
    try:
        assert main(["--modele", "fake", "--demandes", str(tmp_path / "demandes.jsonl")]) == 0
    finally:
        sys.stdout = out
    events = [json.loads(line)["event"] for line in capfd.readouterr().out.splitlines()]
    assert events == ["checked", "loaded", "sing"]
    assert (tmp_path / "a.wav").stat().st_size > 1000
