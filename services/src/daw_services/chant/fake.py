# SPDX-License-Identifier: AGPL-3.0-only
# Copyright (C) 2026 Samy B and contributors

"""The fake singer: a sine at each note's pitch for its length, numpy only, for the CI and the verifications.

It proves the protocol, the placement and the card, never a voice. The same request gives the same bytes.
"""

from __future__ import annotations

import time
from collections.abc import Callable

import numpy as np

from daw_services.chant import seconds_of
from daw_services.sons import Cancelled

RATE = 24000  # the real model's


class FakeModel:
    signature = "fake-chant-1"
    sample_rate = RATE

    def __init__(self, delay: float = 0.0):
        self.delay = delay

    def sing(self, request: dict, stopped: Callable[[], bool]) -> np.ndarray:
        waited = 0.0
        while waited < self.delay:  # as long as a render, stopped as a render is: between two steps
            if stopped():
                raise Cancelled
            time.sleep(min(0.02, self.delay - waited))
            waited += 0.02
        if stopped():
            raise Cancelled
        second = 60.0 / request["bpm"]
        phrase = np.zeros(int(round(seconds_of(request) * RATE)), dtype=np.float32)
        for note in request["notes"]:
            start = int(round(note["start"] * second * RATE))
            t = np.arange(int(round(note["length"] * second * RATE))) / RATE
            tone = 0.5 * np.sin(2 * np.pi * 440.0 * 2 ** ((note["pitch"] - 69) / 12) * t)
            tone *= np.minimum(1.0, np.minimum(t, t[-1] - t) / 0.01)  # no click at either end
            end = min(start + len(tone), len(phrase))
            phrase[start:end] = tone[: end - start]  # a note cut by the next one stops there
        return phrase[np.newaxis, :]
