# SPDX-License-Identifier: AGPL-3.0-only
# Copyright (C) 2026 Samy B and contributors

"""The real separators, by the names the DAW, the copilot and the caches ask for.

  best   HTDemucs (Meta), htdemucs.py: of the models
         that separate three minutes in ten on a four-core laptop, the
         highest SDR on MUSDB18. "Séparer en
         stems" and the copilot ask for it.
  fast   Spleeter 4 stems (Deezer), spleeter.py: no better model separates a
         song in less than its length there. The readings ask for it (the
         front door, a Direction reference, "mixer comme ce morceau"), and
         the DAW's light mode for everything.

Both names ran Spleeter. Each model's
weights are downloaded from its authors on first use into the DAW's models
folder, their digest checked, never shipped, never in the repository; their
licences are in docs/third-party-licenses.md.

Nothing here is imported by asking for a signature: torch loads only when a
separation runs.
"""

from __future__ import annotations

import os
from pathlib import Path

from daw_services.stems import htdemucs, spleeter

NAMES = ("best", "fast")


def signature_of(name: str) -> str:
    """`htdemucs-955717e8`: names a separation's model without loading it."""
    if name not in NAMES:
        raise KeyError(name)
    return htdemucs.SIGNATURE if name == "best" else spleeter.SIGNATURE


def default_folder() -> Path:
    base = os.environ.get("LOCALAPPDATA") or str(Path.home() / ".cache")
    return Path(base) / "DAW IA" / "models"


def separator(name: str, folder: Path | None = None, told=None):
    """`told` hears the size, in megabytes, of weights about to be downloaded."""
    if name not in NAMES:
        raise ValueError(f"modèle inconnu : {name}")
    if name == "best":
        return htdemucs.HTDemucsSeparator(folder or default_folder(), told)
    return spleeter.SpleeterSeparator(folder or default_folder(), told)
