# SPDX-License-Identifier: AGPL-3.0-only
# Copyright (C) 2026 Samy B and contributors

"""Basic Pitch (Spotify, ICASSP 2022, Apache-2.0): a melody or a bass as notes, by ONNX Runtime and numpy.

Its inference and its note creation are copied from basic-pitch 0.4.0 (`basic_pitch/inference.py`,
`basic_pitch/note_creation.py`, Copyright 2022 Spotify AB, Apache License 2.0), without the package:
under Python 3.11 and later on Windows it pulls TensorFlow. Pitch bends are left out (Proof writes none).
The audio is resampled to 22 050 Hz by torchaudio where librosa uses soxr: on a file already at that rate the
notes are the package's, compared one by one.

Its model (230 KB) is downloaded from Spotify's repository on first use, its digest checked, never shipped.
"""

from __future__ import annotations

import hashlib
import urllib.request
from pathlib import Path

import numpy as np

from daw_services import tls
from daw_services.langue import tr

URL = "https://raw.githubusercontent.com/spotify/basic-pitch/v0.4.0/basic_pitch/saved_models/icassp_2022/nmp.onnx"
DIGEST = "2c3c1d144bfa61ad236e92e169c13535c880469a12a047d4e73451f2c059a0ec"
SIGNATURE = "basic-pitch-0.4.0"

RATE = 22050
HOP = 256
WINDOW = RATE * 2 - HOP  # AUDIO_N_SAMPLES
OVERLAP_FRAMES = 30
OVERLAP = OVERLAP_FRAMES * HOP
STEP = WINDOW - OVERLAP
FPS = RATE // HOP
WINDOW_FRAMES = FPS * 2  # ANNOT_N_FRAMES
MIDI_OFFSET = 21
MAX_FREQ_IDX = 87
ENERGY_TOL = 11


def model(folder: Path) -> Path:
    """The ONNX model, downloaded and checked once."""
    path = folder / "basic-pitch" / "nmp.onnx"
    if path.exists():
        return path
    path.parent.mkdir(parents=True, exist_ok=True)
    partial = path.with_suffix(".partiel")
    with (
        urllib.request.urlopen(URL, timeout=60, context=tls.context()) as response,
        partial.open("wb") as out,
    ):  # noqa: S310
        out.write(response.read())
    digest = hashlib.sha256(partial.read_bytes()).hexdigest()
    if digest != DIGEST:
        partial.unlink()
        raise ValueError(
            tr(
                f"le modèle de Basic Pitch téléchargé n'est pas celui de Spotify ({digest[:12]})",
                f"the Basic Pitch model downloaded is not Spotify's ({digest[:12]})",
            )
        )
    partial.replace(path)
    return path


def activations(samples: np.ndarray, session) -> tuple[np.ndarray, np.ndarray]:
    """The model's frames and onsets (n_times, 88) for mono samples at RATE: run_inference, its windows of
    two seconds overlapping by 30 frames, half of the overlap dropped at each side."""
    original = samples.shape[0]
    padded = np.concatenate([np.zeros(OVERLAP // 2, dtype=np.float32), samples.astype(np.float32)])
    notes, onsets = [], []
    for start in range(0, padded.shape[0], STEP):
        window = padded[start : start + WINDOW]
        if window.shape[0] < WINDOW:
            window = np.pad(window, (0, WINDOW - window.shape[0]))
        note, onset = session.run(
            ["StatefulPartitionedCall:1", "StatefulPartitionedCall:2"],
            {"serving_default_input_2:0": window[None, :, None]},
        )
        notes.append(note)
        onsets.append(onset)

    def unwrap(output: list[np.ndarray]) -> np.ndarray:
        joined = np.concatenate(output)
        half = OVERLAP_FRAMES // 2
        joined = joined[:, half:-half, :]
        frames = int(np.floor(original * (FPS / RATE)))
        return joined.reshape(joined.shape[0] * joined.shape[1], joined.shape[2])[:frames, :]

    return unwrap(notes), unwrap(onsets)


def _hz_to_midi(hertz: float) -> float:
    return 12 * (np.log2(hertz) - np.log2(440.0)) + 69


def _frame_times(count: int) -> np.ndarray:
    """model_frames_to_time: each window's frames moved back by the part of a frame its hop does not cover."""
    original = np.arange(count) * HOP / RATE
    windows = np.floor(np.arange(count) / WINDOW_FRAMES)
    offset = (HOP / RATE) * (WINDOW_FRAMES - (WINDOW / HOP)) + 0.0018  # the package's own constant
    return original - offset * windows


def _inferred_onsets(onsets: np.ndarray, frames: np.ndarray, n_diff: int = 2) -> np.ndarray:
    diffs = []
    for n in range(1, n_diff + 1):
        appended = np.concatenate([np.zeros((n, frames.shape[1])), frames])
        diffs.append(appended[n:, :] - appended[:-n, :])
    frame_diff = np.min(diffs, axis=0)
    frame_diff[frame_diff < 0] = 0
    frame_diff[:n_diff, :] = 0
    peak = np.max(frame_diff)
    if peak > 0:  # the package divides by it, and gives NaN on silence
        frame_diff = np.max(onsets) * frame_diff / peak
    return np.max([onsets, frame_diff], axis=0)


def _relative_maxima(x: np.ndarray) -> tuple[np.ndarray, np.ndarray]:
    """scipy.signal.argrelmax(x, axis=0): strictly above both neighbours in time, the edges never."""
    inside = (x[1:-1] > x[:-2]) & (x[1:-1] > x[2:])
    rows, columns = np.nonzero(inside)
    return rows + 1, columns


def notes(
    frames: np.ndarray,
    onsets: np.ndarray,
    onset_threshold: float = 0.5,
    frame_threshold: float = 0.3,
    minimum_note_ms: float = 127.70,
    minimum_hz: float | None = None,
    maximum_hz: float | None = None,
) -> list[tuple[float, float, int, float]]:
    """output_to_notes_polyphonic and its melodia trick: (onset s, offset s, pitch, amplitude 0..1)."""
    frames = frames.copy()
    onsets = onsets.copy()
    count = frames.shape[0]
    min_note_len = int(np.round(minimum_note_ms / 1000 * (RATE / HOP)))
    if maximum_hz is not None:
        top = int(np.round(_hz_to_midi(maximum_hz) - MIDI_OFFSET))
        onsets[:, top:] = 0
        frames[:, top:] = 0
    if minimum_hz is not None:
        bottom = int(np.round(_hz_to_midi(minimum_hz) - MIDI_OFFSET))
        onsets[:, :bottom] = 0
        frames[:, :bottom] = 0
    onsets = _inferred_onsets(onsets, frames)

    peaks = np.zeros(onsets.shape)
    rows, columns = _relative_maxima(onsets)
    peaks[rows, columns] = onsets[rows, columns]
    onset_rows, onset_columns = np.where(peaks >= onset_threshold)
    remaining = frames.copy()
    events: list[tuple[int, int, int, float]] = []

    def clear(start: int, end: int, column: int) -> None:
        remaining[start:end, column] = 0
        if column < MAX_FREQ_IDX:
            remaining[start:end, column + 1] = 0
        if column > 0:
            remaining[start:end, column - 1] = 0

    for start, column in zip(onset_rows[::-1], onset_columns[::-1], strict=True):  # backwards in time
        if start >= count - 1:
            continue
        i, k = start + 1, 0
        while i < count - 1 and k < ENERGY_TOL:
            k = k + 1 if remaining[i, column] < frame_threshold else 0
            i += 1
        i -= k
        if i - start <= min_note_len:
            continue
        clear(start, i, column)
        events.append(
            (int(start), int(i), int(column) + MIDI_OFFSET, float(np.mean(frames[start:i, column])))
        )

    while (
        np.max(remaining) > frame_threshold
    ):  # the melodia trick: what onsets missed, from its loudest frame
        middle, column = np.unravel_index(np.argmax(remaining), remaining.shape)
        remaining[middle, column] = 0
        i, k = middle + 1, 0
        while i < count - 1 and k < ENERGY_TOL:
            k = k + 1 if remaining[i, column] < frame_threshold else 0
            clear(i, i + 1, column)
            i += 1
        end = i - 1 - k
        i, k = middle - 1, 0
        while i > 0 and k < ENERGY_TOL:
            k = k + 1 if remaining[i, column] < frame_threshold else 0
            clear(i, i + 1, column)
            i -= 1
        begin = i + 1 + k
        if end - begin <= min_note_len:
            continue
        events.append(
            (int(begin), int(end), int(column) + MIDI_OFFSET, float(np.mean(frames[begin:end, column])))
        )

    times = _frame_times(count)
    return [(float(times[a]), float(times[b]), pitch, amplitude) for a, b, pitch, amplitude in events]


def session(path: Path, threads: int = 4):
    import onnxruntime

    options = onnxruntime.SessionOptions()
    options.intra_op_num_threads = threads
    return onnxruntime.InferenceSession(str(path), options, providers=["CPUExecutionProvider"])
