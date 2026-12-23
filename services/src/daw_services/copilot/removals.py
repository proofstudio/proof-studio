# SPDX-License-Identifier: AGPL-3.0-only
# Copyright (C) 2026 Samy B and contributors

"""What removes much is asked before it is done, whatever the model.

Sonnet 5.5 took « supprime tout » at its word: a Ctrl+Z gives it back, but a
person who meant something else has watched the project vanish. The rule is the code's, not the prompt's:
a group that would remove more than half of the tracks, patterns, placements or audio clips is held, said,
and applied only on a « oui » to the next request.
"""

from __future__ import annotations

import re
import unicodedata
from typing import Any

from daw_services.langue import tr

# The kinds of the project a group can empty: (removal, addition, what the state lists, one and many in
# French, in English).
# A group that puts back what it removes rebuilds (« refais la structure ») : only what is lost counts.
KINDS = (
    ("track.remove", "track.add", "tracks", ("piste", "pistes"), ("track", "tracks")),
    ("pattern.remove", "pattern.create", "patterns", ("pattern", "patterns"), ("pattern", "patterns")),
    ("placement.remove", "pattern.place", "placements", ("pose", "poses"), ("clip", "clips")),
    (
        "audio.remove",
        "audio.place",
        "audioClips",
        ("clip audio", "clips audio"),
        ("audio clip", "audio clips"),
    ),
)

# A yes, and nothing else: « oui, mais garde la basse » is a new request, for the model.
YES = re.compile(
    r"(oui|ouais|vas[ -]y|fais[ -]le|confirme|c'est bon|d'accord|ok)( (vas[ -]y|fais[ -]le|retire[ -]les))*"
    r"|(yes|yeah|yep|go ahead|do it|confirm|ok|okay|sure)( (go ahead|do it|please|remove (it|them)))*"
)


def _fold(text: str) -> str:
    decomposed = unicodedata.normalize("NFD", text.lower())
    bare = "".join(c for c in decomposed if unicodedata.category(c) != "Mn")
    return " ".join(re.sub(r"[^a-z0-9' -]", " ", bare.replace("’", "'")).split())


def confirms(request: str) -> bool:
    return "?" not in request and YES.fullmatch(_fold(request)) is not None


def _counts(state: dict[str, Any]) -> dict[str, int]:
    patterns = state.get("patterns") or []
    return {
        "tracks": len(state.get("tracks") or []),
        "patterns": len(patterns),
        "placements": sum(len(p.get("placements") or []) for p in patterns),
        "audioClips": len(state.get("audioClips") or []),
    }


def too_much(staged: list[dict[str, Any]], state: dict[str, Any]) -> str | None:
    """What the group removes, said, when it loses more than half of a kind (two at least); None otherwise."""
    there = _counts(state)
    told: list[str] = []
    held = False
    for removal, addition, listed, french, in_english in KINDS:
        removed = sum(1 for step in staged if step.get("type") == removal)
        if removed == 0:
            continue
        many = removed != 1
        told.append(
            tr(f"{removed} {french[many]} sur", f"{removed} {in_english[many]} out of") + f" {there[listed]}"
        )
        lost = removed - sum(1 for step in staged if step.get("type") == addition)
        if lost >= 2 and lost * 2 > there[listed]:
            held = True
    if not held:
        return None
    listed_all = ", ".join(told)
    return tr(
        f"Ça retire {listed_all}. Je le fais ? Réponds « oui » pour le faire.",
        f"This removes {listed_all}. Shall I do it? Answer “yes” to do it.",
    )
