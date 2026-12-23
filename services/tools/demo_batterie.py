# SPDX-License-Identifier: AGPL-3.0-only
# Copyright (C) 2026 Samy B and contributors

"""The demonstration's drums, made here.

    uv run python tools/demo_batterie.py <folder>

Every sound of the demonstration must be ours to ship: no sample of a
library, no one else's recording. So the one-shots are synthesised, from a
fixed seed: the same files at every run, byte for byte. Several of each kind,
of different colours (bright or dull, clean or dirty, short or long), so the
« Kit » page has something to choose from; the 808s are tuned to A, the key of
the demonstration's song.

16-bit WAV, 44.1 kHz, mono. Numpy and the standard library only.
"""

from __future__ import annotations

import sys
import wave
from pathlib import Path

import numpy as np

RATE = 44100
SEED = 26


def _time(seconds: float) -> np.ndarray:
    return np.arange(int(RATE * seconds)) / RATE


def _envelope(t: np.ndarray, decay: float, attack: float = 0.001) -> np.ndarray:
    rise = np.clip(t / attack, 0.0, 1.0)
    return rise * np.exp(-t / decay)


def _lowpass(signal: np.ndarray, cutoff: float) -> np.ndarray:
    """One pole: enough to dull a noise."""
    alpha = 1.0 - np.exp(-2.0 * np.pi * cutoff / RATE)
    out = np.empty_like(signal)
    state = 0.0
    for index, value in enumerate(signal):
        state += alpha * (value - state)
        out[index] = state
    return out


def _highpass(signal: np.ndarray, cutoff: float) -> np.ndarray:
    return signal - _lowpass(signal, cutoff)


def _drive(signal: np.ndarray, amount: float) -> np.ndarray:
    if amount <= 0.0:
        return signal
    return np.tanh(signal * (1.0 + amount)) / np.tanh(1.0 + amount)


def kick(length: float, start: float, end: float, decay: float, click: float, drive: float) -> np.ndarray:
    t = _time(length)
    pitch = end + (start - end) * np.exp(-t / 0.035)
    phase = 2.0 * np.pi * np.cumsum(pitch) / RATE
    body = np.sin(phase) * _envelope(t, decay)
    snap = np.random.default_rng(SEED).standard_normal(t.size) * _envelope(t, 0.004) * click
    return _drive(body + snap, drive)


def bass808(length: float, note_hz: float, glide: float, drive: float) -> np.ndarray:
    t = _time(length)
    pitch = note_hz * (1.0 + glide * np.exp(-t / 0.05))
    phase = 2.0 * np.pi * np.cumsum(pitch) / RATE
    return _drive(np.sin(phase) * _envelope(t, length / 3.0, 0.004), drive)


def snare(rng: np.random.Generator, length: float, tone: float, decay: float, bright: float) -> np.ndarray:
    t = _time(length)
    body = np.sin(2.0 * np.pi * tone * t) * _envelope(t, 0.05)
    noise = _highpass(rng.standard_normal(t.size), 800.0 + 3000.0 * bright) * _envelope(t, decay)
    return 0.5 * body + 0.8 * noise


def clap(rng: np.random.Generator, length: float, bursts: int, spread: float, bright: float) -> np.ndarray:
    t = _time(length)
    out = np.zeros(t.size)
    for burst in range(bursts):
        offset = int(burst * spread * RATE)
        noise = rng.standard_normal(t.size - offset) * _envelope(
            t[: t.size - offset], 0.012 if burst < bursts - 1 else 0.12
        )
        out[offset:] += noise
    return _highpass(_lowpass(out, 4000.0 + 6000.0 * bright), 700.0)


def hat(rng: np.random.Generator, length: float, decay: float, bright: float) -> np.ndarray:
    t = _time(length)
    noise = rng.standard_normal(t.size)
    metal = sum(np.sign(np.sin(2.0 * np.pi * f * t)) for f in (3140.0, 4410.0, 5250.0, 6690.0)) / 4.0
    return _highpass(0.6 * noise + 0.4 * metal, 5000.0 + 3000.0 * bright) * _envelope(t, decay)


def tom(length: float, pitch: float, decay: float) -> np.ndarray:
    t = _time(length)
    sweep = pitch * (1.0 + 0.4 * np.exp(-t / 0.02))
    return np.sin(2.0 * np.pi * np.cumsum(sweep) / RATE) * _envelope(t, decay)


def _write(path: Path, signal: np.ndarray) -> None:
    peak = float(np.max(np.abs(signal))) or 1.0
    samples = np.round(signal / peak * 0.89 * 32767.0).astype("<i2")
    with wave.open(str(path), "wb") as out:
        out.setnchannels(1)
        out.setsampwidth(2)
        out.setframerate(RATE)
        out.writeframes(samples.tobytes())


def sounds() -> dict[str, np.ndarray]:
    rng = np.random.default_rng(SEED)
    a1 = 55.0  # A1: the song is in A minor
    return {
        "Kick sec.wav": kick(0.35, 160.0, 50.0, 0.08, 0.6, 0.0),
        "Kick rond.wav": kick(0.6, 120.0, 45.0, 0.2, 0.2, 0.0),
        "Kick sale.wav": kick(0.45, 180.0, 52.0, 0.12, 0.8, 2.5),
        "Kick long.wav": kick(0.9, 110.0, 42.0, 0.35, 0.1, 0.5),
        # Its low end well above the 808's A1: the four above sit within a quarter of 55 Hz,
        # and the kit's rule (kit::lowApart) let none of them under an 808: « Ton premier beat » had no kick.
        "Kick serré.wav": kick(0.3, 220.0, 75.0, 0.06, 0.6, 0.5),
        "808 La propre.wav": bass808(1.4, a1, 0.3, 0.0),
        "808 La sale.wav": bass808(1.4, a1, 0.5, 3.0),
        "808 La court.wav": bass808(0.7, a1, 0.2, 1.0),
        "Caisse claire claire.wav": snare(rng, 0.3, 200.0, 0.12, 1.0),
        "Caisse claire sourde.wav": snare(rng, 0.35, 170.0, 0.16, 0.0),
        "Caisse claire sèche.wav": snare(rng, 0.18, 230.0, 0.06, 0.6),
        "Clap large.wav": clap(rng, 0.5, 4, 0.011, 0.4),
        "Clap serré.wav": clap(rng, 0.3, 3, 0.007, 1.0),
        "Clap sombre.wav": clap(rng, 0.45, 4, 0.013, 0.0),
        "Charley fermé brillant.wav": hat(rng, 0.12, 0.03, 1.0),
        "Charley fermé doux.wav": hat(rng, 0.12, 0.04, 0.0),
        "Charley fermé court.wav": hat(rng, 0.06, 0.015, 0.6),
        "Charley ouvert.wav": hat(rng, 0.7, 0.25, 0.7),
        "Charley ouvert sombre.wav": hat(rng, 0.8, 0.3, 0.0),
        "Tom grave.wav": tom(0.5, 90.0, 0.18),
        "Tom aigu.wav": tom(0.4, 160.0, 0.14),
        "Rimshot.wav": snare(rng, 0.08, 420.0, 0.02, 1.0),
    }


def main(argv: list[str]) -> int:
    if len(argv) != 1:
        print(__doc__)
        return 2
    folder = Path(argv[0])
    folder.mkdir(parents=True, exist_ok=True)
    for name, signal in sounds().items():
        _write(folder / name, signal)
    print(f"{len(sounds())} sons dans {folder}")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
