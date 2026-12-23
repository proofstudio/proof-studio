# SPDX-License-Identifier: AGPL-3.0-only
# Copyright (C) 2026 Samy B and contributors

"""The real model: Stable Audio 3 Small-SFX post-trained at 8 steps, guidance 1, the margin
of 6 s as PyTorch gives it, the drums LoRA merged once at strength 0.5, 4 threads (they change the sound).

Its code, its environment and its weights live on the machine, never in the repository nor the installer: a
folder named by the machine setting holds `sons.json`, which says where each is (a path relative to the
folder, or whole):

  {"python": ".../code/.venv/Scripts/python.exe",   Stable Audio 3 at 790793b, torch 2.7.1 (Proof starts it)
   "modele": ".../poids-post/small-sfx",             model_config.json, model.safetensors
   "encodeur": ".../t5gemma-b-b-ul2",                the text encoder, T5Gemma (Gemma's terms)
   "lora": ".../batterie/epoch=3-step=6000.ckpt"}    the drums LoRA

Every file is checked against the digest written here before anything loads: a file missing or changed is
said, never loaded nor replaced. The LoRA is a pickle, read by torch.load(weights_only=False) in their code:
the digest is what keeps an unknown one out. A digest read once is remembered beside Proof's cache, by the
file's size and time, so a card does not read 3.5 GB each time it opens. The models are in
docs/third-party-licenses.md; the drums LoRA is not distributed.
"""

from __future__ import annotations

import hashlib
import json
import os
from collections.abc import Callable
from pathlib import Path

import numpy as np

from daw_services.langue import tr
from daw_services.sons import Cancelled, Refused, told

# The files this code accepts, by their sha256.
EXPECTED = {
    "modele": {
        "model_config.json": "a8aa5d45ae3d6524d3cd4e85e0d6e7d8d401267e7c6f28214bca8aae7b77bdeb",
        "model.safetensors": "ed9cf1b6172f1a8c2921a9560c21109ff3239524563ced9dce6dcdef41e2f515",
    },
    "encodeur": {
        "config.json": "575334409716886ac2952f5a275ed92868deef8a0ea560258d9970a431c6fb3a",
        "generation_config.json": "1068b94599a94ceea097dd3936819f108c2e70806d7c6cc5ec425610af347625",
        "special_tokens_map.json": "baec30ea10906f16adb8c18af7a34023002c1746542612b8b41c9f09e1351351",
        "tokenizer_config.json": "9546baec0dfefec0e29873edea9488ecde153f846e18c06ea48cb44587bf408f",
        "tokenizer.model": "61a7b147390c64585d6c3543dd6fc636906c9af3865a5548f27f31aee1d4c8e2",
        "tokenizer.json": "7794135caa3ea73918949c902a781cc61dab674a4b59c17d85931c77c1114cbd",
        "model.safetensors": "9b05ea5a4f211d023832f706fb2c0e83e4fc721b6da35ab69ceb0b55eb7800d3",
    },
    "lora": "9e282e0dd4ebda94bf0ac5f70800efeff0ccc72ac7856ca54026bf9109fbbdd8",
}

STRENGTH = 0.5
STEPS = 8
GUIDANCE = 1.0
MARGIN = 6.0
THREADS = 4
CODE = "stable-audio-3@790793b sons-1"

WHAT = {"modele": "le modèle", "encodeur": "l'encodeur de texte", "lora": "la LoRA de la batterie"}
ENGLISH_WHAT = {"modele": "The model", "encodeur": "The text encoder", "lora": "The drum LoRA"}
NOT_KNOWN = {
    "modele": "Le modèle n'est pas celui que Proof connaît",
    "encodeur": "L'encodeur de texte n'est pas celui que Proof connaît",
    "lora": "La LoRA de la batterie n'est pas celle que Proof connaît",
}


def _described(folder: Path) -> dict[str, Path]:
    """The paths `sons.json` names, whole."""
    described = folder / "sons.json"
    if not described.is_file():
        raise Refused(
            "absent",
            tr(
                f"Le dossier des sons ({folder}) n'a pas de sons.json.",
                f"The sounds folder ({folder}) has no sons.json.",
            ),
        )
    try:
        names = json.loads(described.read_text(encoding="utf-8"))
        return {key: (folder / names[key]).resolve() for key in ("python", "modele", "encodeur", "lora")}
    except (KeyError, TypeError, ValueError) as failure:
        raise Refused(
            "absent",
            tr(
                f"sons.json ne dit pas où est {failure} : {described}.",
                f"sons.json does not say where {failure} is: {described}.",
            ),
        ) from failure


def python_of(folder: Path) -> Path:
    """The interpreter of the model's environment: what Proof starts this service with."""
    return _described(folder)["python"]


def files_of(folder: Path, expected: dict = EXPECTED) -> list[tuple[str, Path, str]]:
    """Each file to check: what it is, where, and the digest it must have."""
    paths = _described(folder)
    files = []
    for key, wanted in expected.items():
        if isinstance(wanted, dict):
            files += [(key, paths[key] / name, digest) for name, digest in wanted.items()]
        else:
            files.append((key, paths[key], wanted))
    return files


def _digest(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as file:
        while chunk := file.read(1 << 22):
            digest.update(chunk)
    return digest.hexdigest()


def check(folder: Path, memo: Path | None, said: Callable[[dict], None], expected: dict = EXPECTED) -> str:
    """Every file present and as written here, or Refused naming the first that is not. The signature: what
    the cache keys a sound by, with the phrase, the seed and the seconds."""
    files = files_of(folder, expected)
    for key, path, _ in files:
        if not path.is_file():
            raise Refused(
                "absent", tr(f"Il manque {WHAT[key]} : {path}.", f"{ENGLISH_WHAT[key]} is missing: {path}.")
            )
    remembered: dict = {}
    if memo is not None and memo.is_file():
        try:
            remembered = json.loads(memo.read_text(encoding="utf-8"))
        except ValueError:
            remembered = {}
    unread = [
        (key, path, wanted)
        for key, path, wanted in files
        if remembered.get(str(path)) != [path.stat().st_size, path.stat().st_mtime_ns, wanted]
    ]
    if unread:
        said({"event": "checking", "megabytes": round(sum(p.stat().st_size for _, p, _ in unread) / 2**20)})
    for key, path, wanted in unread:
        if _digest(path) != wanted:
            raise Refused(
                "wrong",
                tr(f"{NOT_KNOWN[key]} : {path}.", f"{ENGLISH_WHAT[key]} is not the one Proof knows: {path}."),
            )
        remembered[str(path)] = [path.stat().st_size, path.stat().st_mtime_ns, wanted]
    if unread and memo is not None:
        memo.parent.mkdir(parents=True, exist_ok=True)
        memo.write_text(json.dumps(remembered, indent=1), encoding="utf-8")
    recipe = {
        "model": "Stable Audio 3 Small-SFX, post-entraîné",
        "lora": "batterie",
        "files": {f"{key}/{path.name}": wanted for key, path, wanted in files},
        "strength": STRENGTH,
        "steps": STEPS,
        "guidance": GUIDANCE,
        "margin": MARGIN,
        "threads": THREADS,
        "code": CODE,
    }
    signature = "sa3-sfx-" + hashlib.sha256(json.dumps(recipe, sort_keys=True).encode()).hexdigest()[:16]
    said({"event": "checked", "signature": signature, "recipe": recipe})
    return signature


class StableAudio:
    """Loaded once, kept while the card is open."""

    sample_rate = 44100

    def __init__(self, folder: Path, signature: str):
        os.environ["HF_HUB_OFFLINE"] = "1"  # nothing comes from the network: every file is the one checked
        os.environ["TOKENIZERS_PARALLELISM"] = "false"
        import torch

        torch.set_num_threads(THREADS)
        from stable_audio_3.loading_utils import load_diffusion_cond
        from stable_audio_3.model import StableAudioModel
        from stable_audio_3.models.lora.model import merge_lora

        paths = _described(folder)
        config = json.loads((paths["modele"] / "model_config.json").read_text(encoding="utf-8"))
        # The text encoder from its checked folder, not from Hugging Face's cache.
        for conditioner in config["model"]["conditioning"]["configs"]:
            if conditioner["type"] == "t5gemma":
                conditioner["config"].pop("repo_id", None)
                conditioner["config"].pop("subfolder", None)
                conditioner["config"]["model_path"] = str(paths["encodeur"])
        # As StableAudioModel.from_pretrained does on a CPU: 32 bits.
        diffusion = load_diffusion_cond(
            config, str(paths["modele"] / "model.safetensors"), device="cpu", model_half=False
        )
        diffusion.use_lora = False
        diffusion.lora_names = []
        self.model = StableAudioModel(diffusion, config, "cpu", False)
        self.model.load_lora([str(paths["lora"])])
        self.model.set_lora_strength(STRENGTH)
        # Merged once: the same sound to the byte, a third of the time less.
        merge_lora(self.model.model.model)
        merge_lora(self.model.model.conditioner)
        self.sample_rate = int(self.model.model.sample_rate)
        self.signature = signature

    def render(self, prompt: str, seconds: int, seed: int, stopped: Callable[[], bool]) -> np.ndarray:
        done = 0

        def step(_state: dict) -> None:
            nonlocal done
            if stopped():
                raise Cancelled
            done += 1
            told(stopped, min(done, STEPS), STEPS)

        audio = self.model.generate(
            prompt=prompt,
            duration=seconds,
            seed=seed,
            steps=STEPS,
            cfg_scale=GUIDANCE,
            duration_padding_sec=MARGIN,
            callback=step,
        )
        return audio[0].float().cpu().numpy()


def load(folder: Path, memo: Path | None, said: Callable[[dict], None]) -> StableAudio:
    return StableAudio(folder, check(folder, memo, said))
