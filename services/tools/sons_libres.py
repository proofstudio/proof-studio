# SPDX-License-Identifier: AGPL-3.0-only
# Copyright (C) 2026 Samy B and contributors

"""The six drums of the free version: synthesised here, given to the public domain (CC0).

Six drums of assets/sons-livres, made by numbers alone, the same bytes on every run.
Their roles are read from their names (kit::roleOf), and Proof's own measure does not refuse them.

    uv run python tools/sons_libres.py <dossier>
"""

from __future__ import annotations

import argparse
import struct
import sys
from pathlib import Path

import numpy as np

RATE = 48_000


def _seconds(length: float) -> np.ndarray:
    return np.arange(int(RATE * length)) / RATE


def _noise(count: int, seed: int) -> np.ndarray:
    return np.random.default_rng(seed).uniform(-1.0, 1.0, count)


def _highpass(signal: np.ndarray, cutoff: float) -> np.ndarray:
    """A one-pole high-pass: enough to take the body out of noise for a hat."""
    alpha = 1.0 / (1.0 + 2.0 * np.pi * cutoff / RATE)
    out = np.empty_like(signal)
    previous_in = previous_out = 0.0
    for index, value in enumerate(signal):
        previous_out = alpha * (previous_out + value - previous_in)
        previous_in = value
        out[index] = previous_out
    return out


def kick() -> np.ndarray:
    t = _seconds(0.45)
    # Its low end at 68 Hz, a third above the 808's G1: Proof's kit leaves the 808 its own (domain::kit).
    pitch = 68.0 + 110.0 * np.exp(-t / 0.035)
    phase = 2.0 * np.pi * np.cumsum(pitch) / RATE
    click = _noise(t.size, 1) * np.exp(-t / 0.002) * 0.3
    return np.sin(phase) * np.exp(-t / 0.16) + click


def snare() -> np.ndarray:
    t = _seconds(0.3)
    body = np.sin(2.0 * np.pi * 190.0 * t) * np.exp(-t / 0.05) * 0.6
    rattle = _highpass(_noise(t.size, 2), 1500.0) * np.exp(-t / 0.09)
    return body + rattle


def clap() -> np.ndarray:
    t = _seconds(0.35)
    noise = _highpass(_noise(t.size, 3), 900.0)
    envelope = np.exp(-t / 0.08)
    for start in (0.0, 0.011, 0.022):
        late = np.clip(t - start, 0.0, None)
        envelope += np.where(t >= start, np.exp(-late / 0.006), 0.0) * 0.8
    return noise * envelope


def closed_hat() -> np.ndarray:
    t = _seconds(0.09)
    return _highpass(_noise(t.size, 4), 7000.0) * np.exp(-t / 0.018)


def open_hat() -> np.ndarray:
    t = _seconds(0.6)
    return _highpass(_noise(t.size, 5), 6500.0) * np.exp(-t / 0.18)


def bass_808() -> np.ndarray:
    t = _seconds(1.6)
    pitch = 49.0 + 60.0 * np.exp(-t / 0.02)  # G1, with a short drop from above
    phase = 2.0 * np.pi * np.cumsum(pitch) / RATE
    tone = np.tanh(1.5 * np.sin(phase))
    return tone * np.exp(-t / 0.7)


SOUNDS = {
    "Kick.wav": kick,
    "Caisse claire.wav": snare,
    "Clap.wav": clap,
    "Charley fermé.wav": closed_hat,
    "Charley ouvert.wav": open_hat,
    "808.wav": bass_808,
}


def to_wav(signal: np.ndarray) -> bytes:
    """Mono 16-bit PCM at 48 kHz, peak at -1 dBFS, a 2 ms fade at the end: no click."""
    fade = min(signal.size, int(RATE * 0.002))
    signal = signal.copy()
    signal[-fade:] *= np.linspace(1.0, 0.0, fade)
    signal *= 10 ** (-1 / 20) / np.max(np.abs(signal))
    pcm = np.round(signal * 32767).astype("<i2").tobytes()
    header = b"RIFF" + struct.pack("<I", 36 + len(pcm)) + b"WAVE"
    header += b"fmt " + struct.pack("<IHHIIHH", 16, 1, 1, RATE, RATE * 2, 2, 16)
    return header + b"data" + struct.pack("<I", len(pcm)) + pcm


def write(folder: Path) -> list[Path]:
    folder.mkdir(parents=True, exist_ok=True)
    written = []
    for name, make in SOUNDS.items():
        path = folder / name
        path.write_bytes(to_wav(make()))
        written.append(path)
    return written


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter
    )
    parser.add_argument("dossier", type=Path)
    for path in write(parser.parse_args(argv).dossier):
        print(f"{path.name}: {path.stat().st_size} octets")
    return 0


if __name__ == "__main__":
    sys.exit(main())
