# SPDX-License-Identifier: AGPL-3.0-only
# Copyright (C) 2026 Samy B and contributors

"""The models of notes: a suite request in, notes out.

A request is the value of SuiteRequest::toValue (core/domain/generation/
Continuation.h), never the project; the notes are in the pattern's beats, as
Proof checks a note written by hand. The same objects answer the bench
(daw_services.bench) and the service Proof talks to (service.py).
"""

from __future__ import annotations

import os
import time
from pathlib import Path

from daw_services.harmony.theory import Key, diatonic_index, parse_key

EPSILON = 1e-6


def key_of(request: dict) -> Key:
    key = request["constraints"]["key"]
    parsed = parse_key(key["tonic"] + ("m" if key["mode"] == "minor" else ""))
    if parsed is None:
        raise ValueError(f"unknown key {key}")
    return parsed


def role_of(request: dict) -> str:
    return request["constraints"]["role"]


def unit_of(request: dict) -> list[dict]:
    """The unit written, the notes the suite follows: from the unit's start, one unit long."""
    start = request["unitFromBeats"]
    end = start + request["unitBars"] * request["beatsPerBar"]
    return [n for n in request["row"] if start - EPSILON <= n["startBeats"] < end - EPSILON]


def raised(pitch: int, request: dict, steps: int) -> int:
    """A pitch `steps` degrees up the key's scale; off the scale, two semitones a degree."""
    key = key_of(request)
    index = diatonic_index(pitch, key)
    if index is None:
        moved = pitch + 2 * steps
    else:
        index += steps
        moved = key.tonic + 12 * (index // 7) + key.scale[index % 7]
    return min(127, max(0, moved))


class FakeModel:
    """The unit written, again in place of the suite: as it is at variant 0, a degree higher at every
    variant after (a drum stays on its pitch). No weights: a check knows what it must give."""

    def __init__(self, name: str = "fake", delay: float = 0.0) -> None:
        self.name = name
        self.delay = delay

    def suite(self, request: dict) -> list[dict]:
        if self.delay > 0:
            time.sleep(self.delay)
        shift = request["fromBeats"] - request["unitFromBeats"]
        steps = 0 if role_of(request) == "rhythm" else int(request.get("variant", 0))
        out = []
        for n in unit_of(request):
            start = n["startBeats"] + shift
            if start < request["toBeats"] - EPSILON:
                out.append(dict(n, pitch=raised(n["pitch"], request, steps), startBeats=start))
        return out


def default_folder() -> Path:
    """Where the weights are kept: %LOCALAPPDATA%\\DAW IA\\models, as the stems'."""
    base = os.environ.get("LOCALAPPDATA") or str(Path.home() / ".cache")
    return Path(base) / "DAW IA" / "models"


def load(
    name: str,
    models: Path | None = None,
    delay: float = 30.0,
    masked: bool = True,
    threads: int = 0,
    mode: str = "autoregress",
):
    """The model of that name; None when its weights are not on the machine. `threads` 0: ONNX Runtime's;
    `mode`, AMT's (amt.MODES)."""
    if name == "fake":
        return FakeModel()
    if name == "fake-lent":
        return FakeModel("fake-lent", delay)
    if name in ("amt-small", "amt-medium", "amt-large"):
        from daw_services.notes import amt

        folder = (models or default_folder()) / amt.folder_of(name)
        if not amt.installed(folder):
            return None
        return amt.AmtModel(folder, name, masked=masked, threads=threads, mode=mode)
    raise ValueError(f"unknown model {name}")
