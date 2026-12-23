# SPDX-License-Identifier: AGPL-3.0-only
# Copyright (C) 2026 Samy B and contributors

"""Proof's piano, reduced from a free sampled piano.

A sampled instrument of Proof is a folder: `instrument.json` and FLAC files. This tool makes that folder
from a source piano, the same folder to the byte from the same source (the same Python, numpy and
libsndfile, written in the manifest): it keeps some velocity layers, cuts the long tails, writes 16 bits,
and says for every sample which keys and velocities it plays and at which gain. It also plays a phrase
on such a folder by the rule the engine's player follows (`core/engine/src/SampledInstrument.cpp`), so
that what is listened to here is what Proof will play.

    python tools/piano_reduire.py reduire --source salamander --dossier <archive unpacked> --sortie <folder>
        --couches 4,8,12,16 --secondes 8
    python tools/piano_reduire.py reduire --source vcsl --dossier <the Steinway B « NoSus » files> ...
    python tools/piano_reduire.py phrase --instrument <folder> --wav <file.wav>
    python tools/piano_reduire.py ecoute --instruments <a> <b> <c> --sortie <folder> --cle <file outside it>

The sources stay out of git; the one Proof ships is inscribed in `docs/third-party-licenses.md`.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import random
import re
import sys
from pathlib import Path

import numpy as np
import soundfile as sf

NOTE = {"C": 0, "D": 2, "E": 4, "F": 5, "G": 7, "A": 9, "B": 11}

# What the engine's player reads; a change here is a change there.
MANIFEST = "instrument.json"
OUT_RATE = 48000  # the phrase is rendered at the rate the mix is measured at (engine::measureRate)


def key_of(name: str) -> int:
    """« D#5 » is 75: the MIDI key of a note name, C4 being 60."""
    match = re.fullmatch(r"([A-G])(#?)(-?\d)", name)
    if not match:
        raise ValueError(f"not a note name: {name}")
    return NOTE[match[1]] + (1 if match[2] else 0) + 12 * (int(match[3]) + 1)


def db(value: float) -> float:
    return 20.0 * float(np.log10(max(value, 1e-9)))


# --- the sources -----------------------------------------------------------------------------------------


def salamander(folder: Path, layers: list[int]) -> tuple[list[dict], dict]:
    """The regions of the Salamander's own SFZ, for the layers kept.

    A kept layer plays from the velocity after the kept layer below it up to its own top velocity. The
    level asked at a velocity is the one the sixteen recorded layers have there (measured, joined by
    straight lines in dB), under the SFZ's own velocity curve (amp_veltrack=73).
    """
    sfz = (folder / "SalamanderGrandPiano-V3+20200602.sfz").read_text(encoding="utf-8")
    notes: dict[int, dict] = {}
    release = 0.0
    for line in sfz.splitlines():
        group = re.match(r"<group>.*ampeg_release=(\d+)", line)
        if group:
            release = float(group[1])
        elif line.startswith("<group>"):
            release = 0.0  # the release, harmonic and pedal samples: not kept
        region = re.match(
            r"<region> sample=samples/(([A-G]#?\d)v(\d+)\.flac) lokey=(\d+) hikey=(\d+) "
            r"lovel=(\d+)(?: hivel=(\d+))?(?: pitch_keycenter=(\d+))?",
            line,
        )
        if region and release:
            note = notes.setdefault(
                int(region[8] or 60),  # the SFZ leaves the key centre of C4 unsaid: its default
                {"lokey": int(region[4]), "hikey": int(region[5]), "release": release, "layers": {}},
            )
            note["layers"][int(region[3])] = {
                "file": folder / "samples" / region[1],
                "lovel": int(region[6]),
                "hivel": int(region[7] or 127),
            }
    regions = []
    for root, note in sorted(notes.items()):
        every = sorted(note["layers"])
        centres = [(note["layers"][k]["lovel"] + note["layers"][k]["hivel"]) / 2 for k in every]
        levels = np.maximum.accumulate([onset_level(note["layers"][k]["file"]) for k in every])

        def asked(velocity: int, centres=centres, levels=levels) -> float:
            curve = 1.0 - 0.73 * (1.0 - (velocity / 127.0) ** 2)
            return float(np.interp(velocity, centres, levels)) + db(curve)

        low = 1
        for layer in layers:
            sample = note["layers"][layer]
            high = 127 if layer == layers[-1] else sample["hivel"]
            own = float(levels[every.index(layer)])
            regions.append(
                {
                    "source": sample["file"],
                    "name": f"{root:03d}-{layers.index(layer) + 1}.flac",
                    "root": root,
                    # Every key plays: the first and the last note take what is beyond the piano.
                    "lokey": 0 if root == min(notes) else note["lokey"],
                    "hikey": 127 if root == max(notes) else note["hikey"],
                    "lovel": low,
                    "hivel": high,
                    "gain_lo_db": round(asked(low) - own, 2),
                    "gain_hi_db": round(asked(high) - own, 2),
                    # Above the dampers the SFZ lets a note ring 5 s; under them its release samples
                    # carry the end of a note, which this player does not have: a short fall instead.
                    "release": 2.0 if note["release"] > 1 else 0.35,
                }
            )
            low = high + 1
    credit = {
        "name": "Piano",
        "source": "Salamander Grand Piano V3+20200602 (Alexander Holm), FreePats, FLAC",
        "licence": "CC-BY 3.0",
        "changed": f"layers {layers} of 16, tails cut, 16 bits, by Proof",
    }
    return regions, credit


def vcsl(folder: Path, layers: list[int]) -> tuple[list[dict], dict]:
    """The Steinway B of VCSL, « NoSus »: a note every tone, three layers, each normalised.

    Its NORMALIZED.txt asks for a velocity curve to give the dynamics back: the amplitude follows the
    velocity to the power 1.6, the same inside every layer.
    """
    found: dict[int, dict[int, Path]] = {}
    for path in sorted(folder.glob("JHPiano_NoSus_Close_*_vl*_rr1.wav")):
        match = re.fullmatch(r"JHPiano_NoSus_Close_([A-G]#?\d)_vl(\d)_rr1\.wav", path.name)
        found.setdefault(key_of(match[1]), {})[int(match[2])] = path
    roots = sorted(found)
    tops = {2: 60, 3: 100, 4: 127}
    regions = []
    for index, root in enumerate(roots):
        low = 1
        for layer in layers:
            high = 127 if layer == layers[-1] else tops[layer]
            regions.append(
                {
                    "source": found[root][layer],
                    "name": f"{root:03d}-{layers.index(layer) + 1}.flac",
                    "root": root,
                    "lokey": 0 if index == 0 else root,
                    "hikey": 127 if index == len(roots) - 1 else roots[index + 1] - 1,
                    "lovel": low,
                    "hivel": high,
                    "gain_lo_db": round(1.6 * db(low / 127.0), 2),
                    "gain_hi_db": round(1.6 * db(high / 127.0), 2),
                    "release": 2.0 if root >= 90 else 0.35,
                }
            )
            low = high + 1
    credit = {
        "name": "Piano",
        "source": "VCSL (Versilian Studios), Grand Piano, Steinway B, NoSus, c1ea7bcc",
        "licence": "CC0 1.0",
        "changed": f"layers {layers} of 2 to 4, tails cut, 16 bits, by Proof",
    }
    return regions, credit


SOURCES = {"salamander": salamander, "vcsl": vcsl}


# --- the reduction ---------------------------------------------------------------------------------------


def onset(audio: np.ndarray, rate: int) -> int:
    """Where the note starts: 2 ms before the first frame within 45 dB of the peak."""
    peak = np.abs(audio).max(axis=1)
    first = int(np.argmax(peak >= peak.max() * 10 ** (-45 / 20)))
    return max(0, first - rate // 500)


def onset_level(path: Path) -> float:
    """How loud a recorded layer is: the RMS of its first half second, in dB."""
    audio, rate = sf.read(path, dtype="float64", always_2d=True)
    start = onset(audio, rate)
    return db(float(np.sqrt(np.mean(audio[start : start + rate // 2] ** 2))))


def reduced(path: Path, seconds: float) -> tuple[np.ndarray, int]:
    """One sample as it ships: from its onset, `seconds` at most, faded to nothing, 16 bits."""
    audio, rate = sf.read(path, dtype="float64", always_2d=True)
    audio = audio[onset(audio, rate) :]
    # The end of what is heard: the last frame above -72 dBFS.
    loud = np.nonzero(np.abs(audio).max(axis=1) > 10 ** (-72 / 20))[0]
    length = min(len(audio), int(seconds * rate), int(loud[-1]) + 1 if len(loud) else 0)
    audio = audio[:length].copy()
    fade = min(length, int(min(3.0, 0.4 * length / rate) * rate))
    if fade:
        audio[length - fade :] *= (0.5 + 0.5 * np.cos(np.linspace(0.0, np.pi, fade)))[:, None]
    return np.clip(np.rint(audio * 32768.0), -32768, 32767).astype(np.int16), rate


def sha256_of(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def reduce(args: argparse.Namespace) -> int:
    layers = [int(layer) for layer in args.couches.split(",")]
    regions, credit = SOURCES[args.source](Path(args.dossier), layers)
    out = Path(args.sortie)
    out.mkdir(parents=True, exist_ok=True)
    samples, rate, frames = [], 0, 0
    for region in regions:
        audio, rate = reduced(region.pop("source"), args.secondes)
        target = out / region.pop("name")
        sf.write(target, audio, rate, format="FLAC", subtype="PCM_16", compression_level=1.0)
        frames += len(audio)
        samples.append({"file": target.name, "sha256": sha256_of(target), "frames": len(audio), **region})
    manifest = {
        **credit,
        "made_by": "piano_reduire.py reduire "
        f"--source {args.source} --couches {args.couches} --secondes {args.secondes:g}",
        "made_with": f"numpy {np.__version__}, libsndfile {sf.__libsndfile_version__}",
        "rate": rate,
        "samples": samples,
    }
    (out / MANIFEST).write_text(json.dumps(manifest, indent=1) + "\n", encoding="utf-8", newline="")
    size = sum(path.stat().st_size for path in out.iterdir())
    print(
        f"{out}: {len(samples)} samples, {size / 1e6:.1f} Mo on disk, "
        f"{frames / rate:.0f} s, {frames * 4 / 1e6:.0f} Mo in memory (16 bits, stereo), "
        f"sha256 of the manifest {sha256_of(out / MANIFEST)}"
    )
    return 0


# --- the player's rule, in Python ------------------------------------------------------------------------


class Instrument:
    def __init__(self, folder: Path):
        self.manifest = json.loads((folder / MANIFEST).read_text(encoding="utf-8"))
        self.rate = self.manifest["rate"]
        self.audio = {}
        for sample in self.manifest["samples"]:
            if sha256_of(folder / sample["file"]) != sample["sha256"]:
                raise ValueError(f"{sample['file']}: not the file of the manifest")
            self.audio[sample["file"]] = sf.read(folder / sample["file"], dtype="float64", always_2d=True)[0]

    def sample_for(self, key: int, velocity: int) -> dict:
        for sample in self.manifest["samples"]:
            if sample["lokey"] <= key <= sample["hikey"] and sample["lovel"] <= velocity <= sample["hivel"]:
                return sample
        raise ValueError(f"no sample for key {key} at velocity {velocity}")

    def note(self, key: int, velocity: int, seconds: float) -> np.ndarray:
        """One note at OUT_RATE: the sample read at its ratio (four points, Hermite), its gain, its fall.

        The engine's rule, but for the last three frames of a sample (faded to nothing): it stops before
        them, the engine reads them against two frames of silence.
        """
        sample = self.sample_for(key, velocity)
        audio = self.audio[sample["file"]]
        ratio = 2.0 ** ((key - sample["root"]) / 12.0) * self.rate / OUT_RATE
        held = int(seconds * OUT_RATE)
        total = min(held + int(sample["release"] * OUT_RATE), int((len(audio) - 3) / ratio))
        position = np.arange(total) * ratio
        index = position.astype(np.int64)
        t = (position - index)[:, None]
        padded = np.vstack([audio[:1], audio, audio[-1:], audio[-1:]])
        y0, y1, y2, y3 = (padded[index + offset] for offset in range(4))
        c1 = 0.5 * (y2 - y0)
        c2 = y0 - 2.5 * y1 + 2.0 * y2 - 0.5 * y3
        c3 = 0.5 * (y3 - y0) + 1.5 * (y1 - y2)
        out = ((c3 * t + c2) * t + c1) * t + y1
        span = max(1, sample["hivel"] - sample["lovel"])
        gain_db = sample["gain_lo_db"] + (sample["gain_hi_db"] - sample["gain_lo_db"]) * (
            (velocity - sample["lovel"]) / span
        )
        out *= 10 ** (gain_db / 20)
        if total > held:  # released: 60 dB down over the release, then nothing
            fall = np.arange(total - held) / (sample["release"] * OUT_RATE)
            out[held:] *= (10 ** (-3.0 * fall))[:, None]
        return out


def phrase() -> list[tuple[float, float, int, int]]:
    """The phrase every candidate plays: (start, length, key, velocity) in beats, at 90 BPM.

    One note from soft to loud (the layers and their joints), a held bass and the top, the chords of the
    front door at its velocity (100, `base::Chord`), a scale that crosses every stretched key, then a
    soft accompaniment under a melody.
    """
    notes: list[tuple[float, float, int, int]] = []
    beat = 0.0
    for velocity in (20, 40, 60, 80, 100, 120):
        notes.append((beat, 1.0, 60, velocity))
        beat += 1.0
    beat += 1.0
    notes.append((beat, 6.0, 33, 90))
    for step, key in enumerate((84, 88, 91, 96, 103)):
        notes.append((beat + 1.5 + step * 0.5, 0.5, key, 85))
    beat += 7.0
    for chord in ((57, 60, 64, 69), (53, 57, 60, 65), (48, 55, 60, 64), (55, 59, 62, 67)):
        notes += [(beat, 2.0, key, 100) for key in chord]
        beat += 2.0
    beat += 1.0
    for step, key in enumerate(range(48, 73)):
        notes.append((beat + step * 0.25, 0.3, key, 80))
    beat += 7.5
    melody = (76, 74, 72, 69, 72, 74, 76, 79, 77, 76, 74, 72, 71, 72, 74, 71)
    for bar, chord in enumerate(((45, 57, 60, 64), (41, 53, 57, 60), (36, 48, 52, 55), (43, 55, 59, 62))):
        for half in range(2):
            notes += [(beat + bar * 4 + half * 2, 2.0, key, 55) for key in chord]
        for step in range(4):
            notes.append((beat + bar * 4 + step, 0.9, melody[bar * 4 + step], 70 + 12 * (step % 2) + 6 * bar))
    return notes


def render(folder: Path) -> np.ndarray:
    instrument = Instrument(folder)
    seconds_per_beat = 60.0 / 90.0
    notes = phrase()
    end = max(start + length for start, length, _, _ in notes) * seconds_per_beat + 3.0
    out = np.zeros((int(end * OUT_RATE), 2))
    for start, length, key, velocity in notes:
        audio = instrument.note(key, velocity, length * seconds_per_beat)
        at = int(start * seconds_per_beat * OUT_RATE)
        audio = audio[: len(out) - at]
        out[at : at + len(audio)] += audio
    return out


def write_wav(path: Path, audio: np.ndarray, level_db: float = -23.0) -> float:
    """The phrase at one loudness for every candidate (its RMS), so the loudest does not win."""
    gain = 10 ** (level_db / 20) / float(np.sqrt(np.mean(audio**2)))
    sf.write(path, audio * gain, OUT_RATE, subtype="PCM_24")
    return db(float(np.abs(audio * gain).max()))


def play_phrase(args: argparse.Namespace) -> int:
    peak = write_wav(Path(args.wav), render(Path(args.instrument)))
    print(f"{args.wav}: peak {peak:.1f} dBFS")
    return 0 if peak < -0.5 else 1


def listening(args: argparse.Namespace) -> int:
    """The same phrase on each candidate, under names that say nothing; the key goes outside the folder."""
    out = Path(args.sortie)
    out.mkdir(parents=True, exist_ok=True)
    folders = [Path(folder) for folder in args.instruments]
    random.Random(args.graine).shuffle(folders)
    key = {}
    # One loudness (RMS) for all, as high as the candidate with the sharpest peaks allows under -1 dBFS.
    rendered = [render(folder) for folder in folders]
    crests = [float(np.sqrt(np.mean(audio**2))) / float(np.abs(audio).max()) for audio in rendered]
    level = db(min(crests)) - 1.0
    for letter, folder, audio in zip("ABCDEFGH", folders, rendered, strict=False):
        peak = write_wav(out / f"piano-{letter}.wav", audio, level)
        key[f"piano-{letter}.wav"] = {"instrument": str(folder), "peak_dbfs": round(peak, 1)}
    Path(args.cle).write_text(json.dumps(key, indent=1) + "\n", encoding="utf-8", newline="")
    print(f"{len(key)} files in {out}, the key in {args.cle}")
    return 0


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    commands = parser.add_subparsers(dest="command", required=True)
    one = commands.add_parser("reduire")
    one.add_argument("--source", choices=sorted(SOURCES), required=True)
    one.add_argument("--dossier", required=True)
    one.add_argument("--sortie", required=True)
    one.add_argument("--couches", required=True, help="the layers kept, soft to loud: 4,8,12,16")
    one.add_argument("--secondes", type=float, required=True, help="the longest a sample stays")
    one.set_defaults(run=reduce)
    two = commands.add_parser("phrase")
    two.add_argument("--instrument", required=True)
    two.add_argument("--wav", required=True)
    two.set_defaults(run=play_phrase)
    three = commands.add_parser("ecoute")
    three.add_argument("--instruments", nargs="+", required=True)
    three.add_argument("--sortie", required=True)
    three.add_argument("--cle", required=True)
    three.add_argument("--graine", type=int, default=16)
    three.set_defaults(run=listening)
    args = parser.parse_args()
    return args.run(args)


if __name__ == "__main__":
    sys.exit(main())
