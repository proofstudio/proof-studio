# SPDX-License-Identifier: AGPL-3.0-only
# Copyright (C) 2026 Samy B and contributors

"""The fake model: deterministic synthesis, numpy only, for the CI and the verifications.

It reads the phrase Proof sends as the real model would: the role (« kick drum one shot »…), then the words
(« short », « long », « dark », « bright », « tuned to F »). It proves the protocol, the filters and the card,
never a sound worth keeping. Like the real model it does not always follow a word: each word is ignored on a
fixed share of the seeds (one in three, « long » one in two), and one seed in seven gives a sound of no role
at all, so the card's rules have something to refuse.
"""

from __future__ import annotations

import hashlib
import re
import time
from collections.abc import Callable

import numpy as np

from daw_services.sons import Cancelled, told

RATE = 44100
STEPS = 8  # as the real model's post-trained render
NOTES = ("C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B")

# The role read from the phrase's start: its length in seconds, how bright, how it sounds.
ROLES = {
    "kick drum": ("kick", 0.40),
    "snare drum": ("snare", 0.30),
    "hand clap": ("clap", 0.30),
    "closed hi-hat": ("closedHat", 0.10),
    "open hi-hat": ("openHat", 0.70),
    "percussion hit": ("percussion", 0.15),
    "808 bass": ("bass808", 3.00),
}

# A word is ignored when (seed + offset) % period == 0.
IGNORED = {"short": (0, 3), "dark": (0, 3), "bright": (1, 3), "long": (0, 2)}


def _seeded(prompt: str, seed: int) -> np.random.Generator:
    digest = hashlib.sha256(f"{prompt}|{seed}".encode()).digest()
    return np.random.default_rng(int.from_bytes(digest[:8], "little"))


def _lowpass(signal: np.ndarray, coefficient: float) -> np.ndarray:
    """One pole: y[n] = y[n-1] + c (x[n] - y[n-1])."""
    out = np.empty_like(signal)
    level = 0.0
    for index, value in enumerate(signal):
        level += coefficient * (value - level)
        out[index] = level
    return out


def _highpass(signal: np.ndarray) -> np.ndarray:
    return np.diff(signal, prepend=0.0)


class FakeModel:
    signature = "fake-sons-1"
    sample_rate = RATE

    def __init__(self, delay: float = 0.0):
        self.delay = delay

    def render(self, prompt: str, seconds: int, seed: int, stopped: Callable[[], bool]) -> np.ndarray:
        waited = 0.0
        done = 0
        while waited < self.delay:  # as long as a render, stopped as a render is: between two steps
            if stopped():
                raise Cancelled
            time.sleep(min(0.02, self.delay - waited))
            waited += 0.02
            while done < min(STEPS, int(STEPS * waited / self.delay)):
                done += 1
                told(stopped, done, STEPS)
        if stopped():
            raise Cancelled
        while done < STEPS:
            done += 1
            told(stopped, done, STEPS)

        text = prompt.lower()
        role, length = next((v for k, v in ROLES.items() if text.startswith(k)), ("percussion", 0.15))
        words = {
            w for w in IGNORED if re.search(rf"\b{w}\b", text) and (seed + IGNORED[w][0]) % IGNORED[w][1]
        }
        tuned = re.search(r"tuned to ([A-G]#?)", prompt)
        rng = _seeded(prompt, seed)
        frames = int(seconds * RATE)
        t = np.arange(frames) / RATE

        # Seeds a step apart, as the real model's are (« Encore » keeps only sounds heard apart):
        # eight sounds, four lengths 25 % from each other (longer, or shorter when longer would not fit: an
        # 808) by two attacks (a click, or none), each phrase going through them in its own order.
        turn = (seed + hashlib.sha256(prompt.encode()).digest()[0]) % 8
        step = 1.25 if length * 1.25**3 < seconds * 0.95 else 1 / 1.25
        length *= step ** (turn % 4) * (1.0 + rng.uniform(-0.01, 0.01))
        clicked = turn >= 4
        if "short" in words:
            length *= 0.5
        if "long" in words:
            length *= 1.8
        length = min(length, seconds * 0.95)
        envelope = np.exp(-t * 6.9 / length)  # 60 dB down at its length

        if seed % 7 == 0:  # a sound of no role: the rules refuse it
            low = role in ("kick", "bass808")
            body = rng.standard_normal(frames) if low else np.sin(2 * np.pi * 70.0 * t)
            body = _highpass(_highpass(body)) if low else body
        elif role == "kick":
            pitch = 50.0 + 110.0 * np.exp(-t / 0.03)
            body = np.sin(2 * np.pi * np.cumsum(pitch) / RATE)
            body[: int(0.004 * RATE)] += rng.standard_normal(int(0.004 * RATE)) * 0.5
        elif role == "bass808":
            note = NOTES.index(tuned.group(1)) if tuned else 0
            frequency = 65.406 * 2 ** (note / 12)  # the octave of C2
            body = np.sin(2 * np.pi * frequency * t)
            body += 0.15 * np.sin(2 * np.pi * 2 * frequency * t)
        elif role in ("closedHat", "openHat"):
            body = _highpass(_highpass(rng.standard_normal(frames)))
        elif role in ("snare", "clap"):
            noise = _lowpass(rng.standard_normal(frames), 0.35)
            body = noise + (0.6 * np.sin(2 * np.pi * 185.0 * t) if role == "snare" else 0.0)
            if role == "clap":
                for start in (0.0, 0.011, 0.022):  # three hands, then the room
                    gate = (t >= start) & (t < start + 0.004)
                    body[gate] *= 2.0
        else:
            body = np.sin(2 * np.pi * 620.0 * t) + 0.4 * np.sin(2 * np.pi * 1240.0 * t)

        if "dark" in words:
            body = _lowpass(body, 0.08)
        if "bright" in words:
            body = body + 0.8 * _highpass(body)
        sound = body * envelope
        if clicked:  # 6 dB of crest and more
            sound[: int(0.002 * RATE)] += 3.0 * float(np.max(np.abs(sound)))
        sound *= 0.7 / max(float(np.max(np.abs(sound))), 1e-9)
        return np.stack([sound, sound]).astype(np.float32)
