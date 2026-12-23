# SPDX-License-Identifier: AGPL-3.0-only
# Copyright (C) 2026 Samy B and contributors

"""The real singer: SoulX-Singer (Soul AI Lab, Apache 2.0), sung from the score, in English.

Its code, its environment, its weights and the voices live on the machine, never in the repository nor the
installer: a folder named by the machine setting holds `chant.json`, which says where each is (a path
relative to the folder, or whole):

  {"python": "soulx-venv/Scripts/python.exe",     torch 2.2, Python 3.10 (Proof starts it)
   "code": "SoulX-Singer",                        the repository at 81aeb3a
   "modele": "SoulX-Singer/pretrained_models/SoulX-Singer/model.pt",
   "voix": {"D": {"extrait": "voix/D.wav", "notes": "voix/D.json", "sha256": "…"}}}

A voice is an excerpt of a singer and its annotation (one word per note, as SoulX-Singer's evaluation set
writes them); Proof names it by its key. The weights and the excerpt are checked against their digests before
anything loads; the folder is the person's own and is trusted (the voices' digests and the Python are
read from it). The phrase is sung at its written pitch, moved by whole octaves towards the voice's register,
with 0.3 s of silence before and after that the model wants and that is cut from what Proof gets: the file
starts at the pattern's time 0. On a GPU when there is one (half precision), else on 4 threads.

A cancel is read at each step of the flow (a hook before its estimator, which runs once or twice a step) and
before the vocoder: the phrase stops within a step, the model stays loaded.
"""

from __future__ import annotations

import hashlib
import json
import os
import sys
from collections.abc import Callable
from pathlib import Path

import numpy as np

from daw_services.chant import seconds_of
from daw_services.langue import tr
from daw_services.sons import Cancelled, Refused
from daw_services.sons.sa3 import _digest

MODEL = "447eaf41f91a6b6659d55e9ec3c9b809221724fb8592aebaec35a23751a5b500"  # model.pt
CODE = "soulx-singer@81aeb3a chant-1"
LEAD = 0.3
THREADS = 4
# soulx-singer@81aeb3a: the flow's estimator, called each step, and the vocoder; a cancel is read before them.
STEPPED = ("DiffLlama", "Vocoder")
LANGUAGES = {"en": "English"}


def _described(folder: Path) -> dict:
    described = folder / "chant.json"
    if not described.is_file():
        raise Refused(
            "absent",
            tr(
                f"Le dossier du chant ({folder}) n'a pas de chant.json.",
                f"The singing folder ({folder}) has no chant.json.",
            ),
        )
    try:
        names = json.loads(described.read_text(encoding="utf-8"))
        paths = {key: (folder / names[key]).resolve() for key in ("python", "code", "modele")}
        paths["voix"] = {
            key: {
                "extrait": (folder / voice["extrait"]).resolve(),
                "notes": (folder / voice["notes"]).resolve(),
                "sha256": voice["sha256"],
            }
            for key, voice in names["voix"].items()
        }
        return paths
    except (KeyError, TypeError, ValueError) as failure:
        raise Refused(
            "absent",
            tr(
                f"chant.json ne dit pas où est {failure} : {described}.",
                f"chant.json does not say where {failure} is: {described}.",
            ),
        ) from failure


def check(folder: Path, said: Callable[[dict], None]) -> str:
    """The weights and every voice present and as written, or Refused naming the first that is not."""
    paths = _described(folder)
    files = [(tr("le modèle", "the model"), paths["modele"], MODEL)]
    files += [
        (tr(f"la voix {key}", f"the voice {key}"), voice["extrait"], voice["sha256"])
        for key, voice in paths["voix"].items()
    ]
    for what, path, _ in files:
        if not path.is_file():
            raise Refused("absent", tr(f"Il manque {what} : {path}.", f"Missing: {what}, {path}."))
    said({"event": "checking", "megabytes": round(sum(p.stat().st_size for _, p, _ in files) / 2**20)})
    for what, path, wanted in files:
        if _digest(path) != wanted:
            raise Refused(
                "wrong",
                tr(
                    f"Ce n'est pas {what} que Proof connaît : {path}.",
                    f"This is not {what} Proof knows: {path}.",
                ),
            )
    recipe = {"model": "SoulX-Singer", "files": {str(p.name): d for _, p, d in files}, "code": CODE}
    signature = "soulx-" + hashlib.sha256(json.dumps(recipe, sort_keys=True).encode()).hexdigest()[:16]
    said({"event": "checked", "signature": signature, "recipe": recipe})
    return signature


def meta_of(request: dict, shift: int, g2p) -> dict:
    """The phrase as SoulX-Singer reads it: a word per note, 2 where a word starts, 3 where it is held
    (`held`, said by Proof: the same word twice is two words)."""
    language = LANGUAGES[request.get("language", "en")]
    second = 60.0 / request["bpm"]
    words, durations, pitches, types = ["<SP>"], [LEAD], [0], [1]
    at, before = 0.0, None
    notes = sorted(request["notes"], key=lambda n: n["start"])
    for index, note in enumerate(notes):
        start = note["start"] * second
        if start - at > 0.02:
            words, durations, pitches, types = (
                [*words, "<SP>"],
                [*durations, start - at],
                [*pitches, 0],
                [*types, 1],
            )
        end = (note["start"] + note["length"]) * second
        if index + 1 < len(notes):  # a note that runs over the next one stops where it starts
            end = min(end, notes[index + 1]["start"] * second)
        if end - start <= 0.0:  # struck with the next one: nothing to sing
            continue
        held = bool(note.get("held")) and before is not None
        words.append(before if held else note["word"])
        durations.append(end - start)
        pitches.append(note["pitch"] + shift)
        types.append(3 if held else 2)
        at, before = end, words[-1]
    words, durations, pitches, types = [*words, "<SP>"], [*durations, LEAD], [*pitches, 0], [*types, 1]
    return {
        "index": "phrase",
        "language": language,
        "time": [0, int(sum(durations) * 1000)],
        "duration": " ".join(f"{d:.3f}" for d in durations),
        "text": " ".join(words),
        "phoneme": " ".join(g2p(words, language)),
        "note_pitch": " ".join(map(str, pitches)),
        "note_type": " ".join(map(str, types)),
        "f0": "",
    }


def _median(pitches: list[int]) -> int:
    sung = sorted(p for p in pitches if p > 0)
    return sung[len(sung) // 2] if sung else 0


class SoulX:
    """Loaded once, kept while the card is open."""

    def __init__(self, folder: Path, signature: str):
        self.signature = signature
        paths = _described(folder)
        os.environ["HF_HUB_OFFLINE"] = "1"  # nothing comes from the network: every file is the one checked
        sys.path.insert(0, str(paths["code"]))
        os.chdir(paths["code"])  # its phoneme tables are read by relative paths
        import torch
        from cli.inference import build_model
        from preprocess.tools.g2p import g2p_transform
        from soulxsinger.utils.data_processor import DataProcessor
        from soulxsinger.utils.file_utils import load_config

        self._torch, self._g2p = torch, g2p_transform
        self.gpu = torch.cuda.is_available()
        self.device = "cuda" if self.gpu else "cpu"
        if not self.gpu:
            torch.set_num_threads(THREADS)
        self.config = load_config("soulxsinger/config/soulxsinger.yaml")
        self.sample_rate = int(self.config.audio.sample_rate)
        self.model = build_model(str(paths["modele"]), self.config, self.device, use_fp16=self.gpu)
        self.processor = DataProcessor(
            hop_size=self.config.audio.hop_size,
            sample_rate=self.sample_rate,
            phoneset_path="soulxsinger/utils/phoneme/phone_set.json",
            device=self.device,
        )
        self.voices = {}
        for key, voice in paths["voix"].items():
            row = json.loads(voice["notes"].read_text(encoding="utf-8"))
            meta = {
                "language": row["language"],
                "duration": " ".join(f"{d:.3f}" for d in row["note_dur"]),
                "text": " ".join(row["note_text"]),
                "phoneme": " ".join(g2p_transform(row["note_text"], row["language"])),
                "note_pitch": " ".join(map(str, row["note_pitch"])),
                "note_type": " ".join(map(str, row["note_type"])),
                "f0": "",
            }
            prompt = self.processor.process(dict(meta), str(voice["extrait"]))
            self.voices[key] = (prompt, _median(row["note_pitch"]))

    def sing(self, request: dict, stopped: Callable[[], bool]) -> np.ndarray:
        if stopped():
            raise Cancelled
        # No voice named (a folder that only names the endpoint): the folder's first, one voice today.
        voice = request.get("voice") or next(iter(self.voices), None)
        if voice not in self.voices:
            raise ValueError(
                tr(
                    f"le dossier du chant n'a pas la voix « {voice} »",
                    f"the vocals folder does not have the voice “{voice}”",
                )
            )
        prompt, register = self.voices[voice]
        written = _median([n["pitch"] for n in request["notes"]])
        shift = 12 * round((register - written) / 12) if written else 0
        target = self.processor.process(meta_of(request, shift, self._g2p), None)
        torch = self._torch
        torch.manual_seed(int(request.get("seed", 0)))

        def halt(_module, _inputs):
            if stopped():
                raise Cancelled

        hooks = [
            module.register_forward_pre_hook(halt)
            for module in self.model.modules()
            if type(module).__name__ in STEPPED
        ]
        try:
            with torch.no_grad():
                audio = self.model.infer(
                    {"prompt": prompt, "target": target},
                    n_steps=int(request.get("steps", 32 if self.gpu else 8)),
                    cfg=self.config.infer.cfg,
                    control="score",
                    use_fp16=self.gpu,
                )
        finally:
            for hook in hooks:
                hook.remove()
        sung = audio.float().cpu().numpy().reshape(-1)  # mono, whatever its shape
        first = int(LEAD * self.sample_rate)
        frames = int(round(seconds_of(request) * self.sample_rate))
        phrase = np.zeros(frames, dtype=np.float32)
        kept = sung[first : first + frames]
        phrase[: len(kept)] = kept
        return phrase[np.newaxis, :]


def load(folder: Path, said: Callable[[dict], None]) -> SoulX:
    return SoulX(folder, check(folder, said))
