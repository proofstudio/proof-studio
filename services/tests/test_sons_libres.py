# SPDX-License-Identifier: AGPL-3.0-only
# Copyright (C) 2026 Samy B and contributors

"""The six drums of the free version (tools/sons_libres.py): Proof's names, readable, the same bytes."""

from __future__ import annotations

import importlib.util
import wave
from pathlib import Path

spec = importlib.util.spec_from_file_location(
    "sons_libres", Path(__file__).resolve().parents[1] / "tools" / "sons_libres.py"
)
assert spec is not None and spec.loader is not None
sons_libres = importlib.util.module_from_spec(spec)
spec.loader.exec_module(sons_libres)

SHIPPED = Path(__file__).resolve().parents[2] / "assets" / "sons-livres"


def test_the_names_of_the_shipped_kit(tmp_path: Path) -> None:
    written = sons_libres.write(tmp_path)
    assert sorted(path.name for path in written) == sorted(path.name for path in SHIPPED.glob("*.wav"))
    for path in written:
        with wave.open(str(path)) as sound:
            assert (sound.getnchannels(), sound.getsampwidth(), sound.getframerate()) == (1, 2, 48_000)
            assert sound.getnframes() > 0


def test_the_same_bytes_on_every_run(tmp_path: Path) -> None:
    first = {path.name: path.read_bytes() for path in sons_libres.write(tmp_path / "a")}
    second = {path.name: path.read_bytes() for path in sons_libres.write(tmp_path / "b")}
    assert first == second
