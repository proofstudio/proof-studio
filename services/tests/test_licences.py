# SPDX-License-Identifier: AGPL-3.0-only
# Copyright (C) 2026 Samy B and contributors

"""docs/third-party-licenses.md names every third party linked, fetched, drawn with or installed."""

from __future__ import annotations

import re
import tomllib
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
# One page of them, in French or in English.
PAGE = next(
    page.read_text(encoding="utf-8")
    for page in (ROOT / "docs" / "licences-tierces.md", ROOT / "docs" / "third-party-licenses.md")
    if page.exists()
)


def plain(name: str) -> str:
    return re.sub(r"[^a-z0-9]", "", name.lower())


def third_parties() -> list[str]:
    names = re.findall(r"path = external/(\S+)", (ROOT / ".gitmodules").read_text(encoding="utf-8"))
    names += [folder.name for folder in (ROOT / "external").iterdir() if folder.is_dir()]
    for cmake in (ROOT / "cmake").glob("*.cmake"):
        names += re.findall(r"FetchContent_Declare\((\w+)", cmake.read_text(encoding="utf-8"))
    names += [font.name.split("-")[0] for font in (ROOT / "core" / "ui" / "fonts").glob("*.ttf")]
    lock = tomllib.loads((ROOT / "services" / "uv.lock").read_text(encoding="utf-8"))
    names += [package["name"] for package in lock["package"] if package["name"] != "daw-services"]
    return sorted(set(names))


def test_every_third_party_is_named() -> None:
    names, said = third_parties(), plain(PAGE)
    assert len(names) > 20
    assert [name for name in names if plain(name) not in said] == []
