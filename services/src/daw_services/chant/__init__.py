# SPDX-License-Identifier: AGPL-3.0-only
# Copyright (C) 2026 Samy B and contributors

"""`daw-services chant`: a melody and its lyrics, sung.

The service of sounds' loop (`daw_services.sons.run`: one JSON object per line, a cancel between two steps,
the file written whole), with one method of its own:

  in   {"id": 0, "method": "load"}
  out  {"id": 0, "event": "checked", "signature": "…"}  then  {"id": 0, "event": "loaded", …}

  in   {"id": 3, "method": "sing", "bpm": 140, "language": "en", "voice": "<path>.wav", "steps": 32,
        "seed": 0, "output": "<path>.wav",
        "notes": [{"start": 0.0, "length": 0.75, "pitch": 64, "word": "I"}, …]}
  out  {"id": 3, "event": "sing", "output": "<path>.wav", "seconds": 1.4, "memory_gb": 1.5}

  in   {"id": 3, "method": "cancel"}   →   {"id": 3, "event": "cancelled"}

  in   {"id": 4, "method": "syllables", "text": "Counting papers", "language": "en"}
  out  {"id": 4, "event": "syllables", "words": [["Count", "ing"], ["pa", "pers"]]}   at once, no model
  out  {"id": n, "event": "error", "code": "absent" | "wrong" | "failed", "message": "<French>"}

A note is its start and length in beats of the pattern, its pitch, and the word it sings; a word held over
several notes is the same word on each. The sung phrase starts at the pattern's time 0 and ends with its last
note: Proof places the file as it is. The voice is a file of the machine, never of the project.

Two models: `fake` (fake.py), a sine per note for the CI and the verifications, and the real one, to come.
"""

from __future__ import annotations

from collections.abc import Callable
from typing import IO, Protocol

import numpy as np

from daw_services import sons
from daw_services.langue import tr


class Model(Protocol):
    signature: str
    sample_rate: int

    def sing(self, request: dict, stopped: Callable[[], bool]) -> np.ndarray:
        """The phrase, float32, (channels, frames); raises sons.Cancelled when `stopped()` turns true."""
        ...


def seconds_of(request: dict) -> float:
    """How long the sung phrase is: from the pattern's time 0 to the end of its last note."""
    return max(n["start"] + n["length"] for n in request["notes"]) * 60.0 / request["bpm"]


HYPHENATION = {"en": "en_US", "fr": "fr"}


def syllables(request: dict) -> dict:
    """Each word of the text cut where a hyphenation dictionary (pyphen) would break it: what the roll
    puts under the notes, one part per note, and the person corrects by hand."""
    import pyphen

    cut = pyphen.Pyphen(lang=HYPHENATION.get(request.get("language", "en"), "en_US"))
    return {"words": [cut.inserted(word, hyphen=" ").split() for word in str(request["text"]).split()]}


def _sing(model: Model, request: dict, stopped: Callable[[], bool]) -> np.ndarray:
    if not request.get("notes"):
        raise ValueError(tr("aucune note à chanter", "no note to sing"))
    return model.sing(request, stopped)


FAILED = tr("Le chant a échoué", "The vocals failed")  # not « Le son a échoué », the sounds'


def run(load, stdin: IO[str], stdout: IO[str]) -> int:
    return sons.run(
        load, stdin, stdout, method="sing", render=_sing, others={"syllables": syllables}, failed=FAILED
    )


def serve(port: int, load) -> int:
    return sons.serve(port, load, method="sing", render=_sing, others={"syllables": syllables}, failed=FAILED)
