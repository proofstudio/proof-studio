# SPDX-License-Identifier: AGPL-3.0-only
# Copyright (C) 2026 Samy B and contributors

"""The audio made notes: « En faire des notes » on an audio clip.

    daw-services transcrire --role melodie|basse|batterie --input <audio> [--input <audio>] [--models <d>]

A melody or a bass by Basic Pitch, a drum loop by ADTOF where its reader is here,
on the reference laptop in about a thirtieth of the sound's length.
The DAW separates a clip first (its stems kept in its cache) and gives the stems of the
role: the melody hears the voice and the rest, summed, the bass its stem, the drums theirs. What the bench
of the transcription settled is applied here: the notes too faint are left
out and counted.

One JSON object per line on stdout, as `separate`:
  {"event": "download", "megabytes": 4}        a model, before it comes (first use only)
  {"event": "done", "model": "<signature>", "notes": [[onset s, offset s, pitch, velocity], ...],
   "left": 3, "seconds": 1.2}
  {"event": "error", "message": "<sentence in French>"}
The DAW turns the notes into commands; nothing here knows the project.
"""

from __future__ import annotations

import json
import sys
import time
from importlib.util import find_spec
from pathlib import Path

import numpy as np

from daw_services.failures import reason
from daw_services.langue import tr
from daw_services.stems.audio import Audio, read

ROLES = ("melodie", "basse", "batterie")
RANGE = {"melodie": (55.0, None), "basse": (27.5, 400.0)}  # Hz
STEMS = {"melodie": ("vocals", "other"), "basse": ("bass",), "batterie": ("drums",)}
# Settled on the bench of the transcription, each measured alone: an onset of
# Basic Pitch at 0.6 and not 0.5; a melody's note under 0.4 of amplitude too faint to be written (an 808's
# faint notes are notes: none left out); a bass's onset moved back to the attack heard just before it.
ONSET = 0.6
AMPLITUDE = {"melodie": 0.4, "basse": 0.0}
ATTACK = {"melodie": False, "basse": True}
DRUM_LENGTH = 0.1  # seconds: a hit has no length; ADTOF-pytorch writes this one
NO_DRUMS = tr(
    "La batterie en notes n'est pas dans cette version de Proof. La mélodie et la basse, oui.",
    "Turning drums into notes is not in this version of Proof. The melody and the bass are.",
)


def drums_here() -> bool:
    """ADTOF is for non-commercial use only: a free version of Proof does not carry it (adtof.py absent)."""
    return find_spec("daw_services.transcription.adtof") is not None


def _say(event: dict) -> None:
    # ASCII escapes: a piped stdout on Windows writes in the ANSI code page, the DAW reads UTF-8.
    print(json.dumps(event), flush=True)


def mono(audio: Audio) -> np.ndarray:
    return audio.samples.mean(axis=0).astype(np.float32)


def at_rate(samples: np.ndarray, rate: int, wanted: int) -> np.ndarray:
    if rate == wanted:
        return samples
    import torch
    import torchaudio

    return torchaudio.functional.resample(
        torch.from_numpy(np.ascontiguousarray(samples)), rate, wanted
    ).numpy()


def attacks(samples: np.ndarray, hop: int = 128) -> np.ndarray:
    """Where the sound strikes, a value every `hop` samples: the spectral flux of the log-magnitude (dB under
    the loudest, 80 dB of range), its rises averaged over the bands, as librosa's onset strength reads it."""
    size = 2048
    padded = np.pad(samples.astype(np.float32), (size // 2, size // 2))
    count = 1 + (padded.shape[0] - size) // hop
    frames = np.lib.stride_tricks.as_strided(
        padded, shape=(count, size), strides=(padded.strides[0] * hop, padded.strides[0])
    )
    power = np.abs(np.fft.rfft(frames * np.hanning(size).astype(np.float32), axis=1)) ** 2
    decibels = 10 * np.log10(np.maximum(power, 1e-10))
    decibels = np.maximum(decibels, decibels.max() - 80)
    rises = np.maximum(0.0, np.diff(decibels, axis=0)).mean(axis=1)
    return np.concatenate([[0.0], rises])


def recaled(notes: list, envelope: np.ndarray, rate: int, hop: int = 128) -> list:
    """Each onset moved back to the strongest attack heard in the 250 ms before it, or at it: an 808 is heard
    as a note once its pitch has settled, up to 185 ms after it struck. Never back to the attack given to the
    note of the same pitch heard before it: in a fast roll, that attack is its own. Other pitches may share an
    attack: an 808 is heard with its octave, a chord strikes once."""
    step = hop / rate
    floor = 0.3 * envelope.max() if envelope.size else 0.0
    given = {}  # pitch -> the attack its last note was given
    out = [None] * len(notes)
    for index in sorted(range(len(notes)), key=lambda i: notes[i][0]):
        onset, offset, pitch, amplitude = notes[index]
        high, low = int(onset / step) + 1, max(0, int((onset - 0.25) / step))
        if pitch in given:
            low = max(low, int(round(given[pitch] / step)) + 1)
        if high > low:
            strongest = low + int(np.argmax(envelope[low:high]))
            if envelope[strongest] > floor:
                onset = strongest * step
        given[pitch] = onset
        out[index] = (onset, offset, pitch, amplitude)
    return out


def transcribe(audio: Audio, role: str, models: Path, told=lambda megabytes: None) -> tuple[list[list], int]:
    """The notes of `audio` heard as `role`, and how many were too faint to be written."""
    from daw_services.stems.models import default_folder

    folder = models or default_folder()
    if role == "batterie":
        from daw_services.transcription import adtof

        if not (folder / "adtof").exists():
            told(4)
        hits = adtof.hits(at_rate(mono(audio), audio.rate, adtof.RATE), adtof.weights(folder))
        return [[round(t, 4), round(t + DRUM_LENGTH, 4), key, 100] for t, key in hits], 0

    from daw_services.transcription import basic_pitch

    if not (folder / "basic-pitch").exists():
        told(1)
    session = basic_pitch.session(basic_pitch.model(folder))
    samples = at_rate(mono(audio), audio.rate, basic_pitch.RATE)
    frames, onsets = basic_pitch.activations(samples, session)
    low, high = RANGE[role]
    found = basic_pitch.notes(frames, onsets, onset_threshold=ONSET, minimum_hz=low, maximum_hz=high)
    kept = [n for n in found if n[3] >= AMPLITUDE[role]]
    if ATTACK[role]:
        kept = recaled(kept, attacks(samples), basic_pitch.RATE)
    notes = [
        [round(a, 4), round(b, 4), pitch, int(np.clip(round(amp * 127), 1, 127))] for a, b, pitch, amp in kept
    ]
    return sorted(notes), len(found) - len(kept)


def signature_of(role: str) -> str:
    if role == "batterie":
        from daw_services.transcription import adtof

        return adtof.SIGNATURE
    from daw_services.transcription import basic_pitch

    return basic_pitch.SIGNATURE


def run(role: str, sources: list[Path], models: Path | None = None) -> int:
    """`daw-services transcrire`: the sources summed (a melody hears the voice and the rest of a song), then
    transcribed."""
    started = time.perf_counter()
    told = lambda megabytes: _say({"event": "download", "megabytes": megabytes})  # noqa: E731
    if role == "batterie" and not drums_here():
        _say({"event": "error", "message": NO_DRUMS})
        return 1
    try:
        if role not in ROLES:
            raise ValueError(tr(f"rôle inconnu : {role}", f"unknown role: {role}"))
        parts = [read(source) for source in sources]
        if any(part.rate != parts[0].rate for part in parts):
            raise ValueError(
                tr(
                    "les sons à transcrire n'ont pas la même fréquence",
                    "the sounds to transcribe do not have the same sample rate",
                )
            )
        frames = max(part.samples.shape[1] for part in parts)
        heard = sum(np.pad(mono(part), (0, frames - part.samples.shape[1])) for part in parts)
        notes, left = transcribe(Audio(heard[None, :].astype(np.float32), parts[0].rate), role, models, told)
        done = {"event": "done", "model": signature_of(role), "notes": notes, "left": left}
        _say(done | {"seconds": round(time.perf_counter() - started, 2)})
        return 0
    except Exception as failure:  # one sentence for the DAW, the trace for daw.log
        _say(
            {
                "event": "error",
                "message": tr(
                    f"La transcription a échoué : {reason(failure)}",
                    f"The transcription failed: {reason(failure)}",
                ),
            }
        )
        print(repr(failure), file=sys.stderr, flush=True)
        return 1
