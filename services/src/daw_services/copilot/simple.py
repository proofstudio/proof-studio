# SPDX-License-Identifier: AGPL-3.0-only
# Copyright (C) 2026 Samy B and contributors

"""The simple requests, read without a model: « monte le kick de 2 dB », « coupe la basse »,
« mets le tempo à 140 », and the same in English.

Safe means all of it, or the model takes the request:
  - the whole sentence has one of a few closed shapes, nothing more (« un peu », « et », « mais » are out);
  - the name it says is the name of exactly one strip of the project, accents and capitals aside: a channel
    first, a bus or an insert when the sentence says so or no channel has that name, « le master » the master;
  - the value lands inside the bounds the DAW's own tools declare, and the command changes something.

What it gives is the commands the model would have staged; they go to the DAW as one group, and the DAW
writes the « Fait : … » under them as for the model. It never asks, never explains, never says no: a
request it cannot read whole is the model's, which can.
"""

from __future__ import annotations

import re
import unicodedata
from collections.abc import Iterator
from dataclasses import dataclass
from typing import Any

from daw_services.langue import tr


@dataclass(frozen=True)
class Read:
    """A request read: the commands, and what to say of them (the memory of the next request hears it)."""

    commands: list[dict[str, Any]]
    text: str


def fold(text: str) -> str:
    """Lower case, without accents, typographic apostrophes straight, spaces single."""
    bare = unicodedata.normalize("NFKD", text.replace("’", "'")).encode("ascii", "ignore").decode("ascii")
    return " ".join(bare.lower().split())


ARTICLE = r"(?:(?:le|la|les) |l' ?)?"
KIND = r"(?:(?P<kind>bus|insert|canal|piste) )?"
NAME = r"(?P<name>[a-z0-9][a-z0-9 '_#+-]*?)"
NUMBER = r"(?P<number>[+-]?\d+(?:[.,]\d+)?)"
DB = r" ?(?:db|decibels?)"

THE = r"(?:the )?"
KIND_BEFORE = r"(?:(?P<kind>bus|insert|channel|track) )?"
KIND_AFTER = r"(?: (?P<after>bus|insert|channel|track))?"
UP = ("monte", "augmente", "remonte", "hausse", "raise", "turn up", "increase", "boost")
DOWN = ("baisse", "descends", "diminue", "rabaisse", "lower", "turn down", "decrease", "reduce")
SHAPES: dict[str, tuple[re.Pattern[str], ...]] = {
    "relative": (
        re.compile(rf"^(?P<verb>{'|'.join(UP + DOWN)}) {ARTICLE}{KIND}{NAME} de {NUMBER}{DB}$"),
        re.compile(
            rf"^(?P<verb>{'|'.join(UP + DOWN)}) {THE}{KIND_BEFORE}{NAME}{KIND_AFTER} by {NUMBER}{DB}$"
        ),
        # « turn the kick up by 2 dB »: the verb in two pieces.
        re.compile(rf"^turn {THE}{KIND_BEFORE}{NAME}{KIND_AFTER} (?P<verb>up|down) (?:by )?{NUMBER}{DB}$"),
    ),
    "absolute": (
        re.compile(rf"^(?:mets|met|regle|passe) {ARTICLE}{KIND}{NAME} a {NUMBER}{DB}$"),
        re.compile(rf"^(?:set|put) {THE}{KIND_BEFORE}{NAME}{KIND_AFTER} (?:to|at) {NUMBER}{DB}$"),
    ),
    "mute": (
        re.compile(rf"^(?:coupe|mute) {ARTICLE}{KIND}{NAME}$"),
        re.compile(rf"^(?:mute|silence) {THE}{KIND_BEFORE}{NAME}{KIND_AFTER}$"),
    ),
    "unmute": (
        re.compile(rf"^(?:remets|rallume|reactive|demute|unmute) {ARTICLE}{KIND}{NAME}$"),
        re.compile(rf"^unmute {THE}{KIND_BEFORE}{NAME}{KIND_AFTER}$"),
    ),
    "tempo": (
        re.compile(rf"^(?:(?:mets|met|passe|regle|change) )?(?:le )?tempo (?:a|en|sur) {NUMBER}(?: ?bpm)?$"),
        re.compile(rf"^(?:(?:set|put|change) )?(?:the )?tempo (?:to|at) {NUMBER}(?: ?bpm)?$"),
    ),
}


def _number(text: str) -> float:
    return float(text.replace(",", "."))


def _bounds(tools: list[dict[str, Any]], tool: str, field: str) -> tuple[float, float] | None:
    """The bounds the DAW declares for one field of one of its tools: no number is written here."""
    for declared in tools:
        if declared.get("name") == tool:
            schema = ((declared.get("input_schema") or {}).get("properties") or {}).get(field) or {}
            if "minimum" in schema and "maximum" in schema:
                return float(schema["minimum"]), float(schema["maximum"])
    return None


def _strip(state: dict[str, Any], name: str, kind: str | None) -> tuple[str, dict[str, Any]] | None:
    """The one strip the name designates, with its identifier; None when it is none or more than one."""
    channels = [(str(t.get("trackId", "")), t) for t in state.get("tracks") or []]
    buses = [(str(b.get("busId", "")), b) for b in state.get("buses") or []]
    master = state.get("master") or {}
    if kind is None and name == "master" and master.get("trackId"):
        return str(master["trackId"]), master

    def named(strips: list[tuple[str, dict[str, Any]]]) -> list[tuple[str, dict[str, Any]]]:
        return [(key, strip) for key, strip in strips if key and fold(str(strip.get("name", ""))) == name]

    if kind in ("bus", "insert"):
        found = named(buses)
    elif kind in ("canal", "piste", "channel", "track"):
        found = named(channels)
    else:
        found = named(channels) or named(buses)
    return found[0] if len(found) == 1 else None


def _named(state: dict[str, Any], name: str) -> bool:
    strips = [*(state.get("tracks") or []), *(state.get("buses") or [])]
    return any(fold(str(strip.get("name", ""))) == name for strip in strips)


def _shown(value: float) -> str:
    return tr(f"{value:g}".replace(".", ","), f"{value:g}")


def _matches(said: str) -> Iterator[tuple[str, re.Match[str]]]:
    for shape, patterns in SHAPES.items():
        for pattern in patterns:
            if (matched := pattern.match(said)) is not None:
                yield shape, matched


def read(request: str, state: dict[str, Any], tools: list[dict[str, Any]]) -> Read | None:
    """The commands of a simple, safe request, or None: then it is the model's."""
    said = fold(request).rstrip(" .!")
    for shape, matched in _matches(said):
        if shape == "tempo":
            return _tempo(_number(matched["number"]), state, tools)

        given = matched.groupdict()
        name, after = matched["name"].strip(), given.get("after")
        if after and _named(state, f"{name} {after}"):
            return None  # « the kick bus »: a strip of that whole name, or the bus « Kick »?
        if re.search(r",\d{3}$", given.get("number") or ""):
            return None  # « 2,000 » is two thousand in English
        found = _strip(state, name, given["kind"] or after)
        if found is None:
            continue  # « mute the bass » in the French shape names « the bass »: the English one is next
        key, strip = found
        label = str(strip.get("name", ""))

        if shape in ("mute", "unmute"):
            muted = shape == "mute"
            if bool(strip.get("muted")) == muted:
                return None  # already so: the model says it
            command = {"type": "track.set_muted", "payload": {"trackId": key, "muted": muted}}
            return Read([command], f"{label} {tr('coupé', 'muted') if muted else tr('remis', 'back on')}.")

        current = float(strip.get("volumeDb", 0.0))
        amount = _number(matched["number"])
        if shape == "relative":
            if amount <= 0:
                return None  # « baisse de -3 » says two things
            target = current + (amount if matched["verb"] in (*UP, "up") else -amount)
        else:
            target = amount
        bounds = _bounds(tools, "track.set_volume", "volumeDb")
        if bounds is None or not bounds[0] <= target <= bounds[1] or target == current:
            return None
        command = {"type": "track.set_volume", "payload": {"trackId": key, "volumeDb": target}}
        return Read(
            [command],
            tr(
                f"{label} : de {_shown(current)} à {_shown(target)} dB.",
                f"{label}: from {_shown(current)} to {_shown(target)} dB.",
            ),
        )
    return None


def _tempo(bpm: float, state: dict[str, Any], tools: list[dict[str, Any]]) -> Read | None:
    tempo = state.get("tempo") or {}
    points = tempo.get("points") or []
    # One tempo for the whole song: « le tempo » is then the point at its start, and nothing else.
    if len(points) != 1 or points[0].get("pointId") != tempo.get("originPointId"):
        return None
    bounds = _bounds(tools, "tempo.set_bpm", "beatsPerMinute")
    if bounds is None or not bounds[0] <= bpm <= bounds[1] or bpm == points[0].get("beatsPerMinute"):
        return None
    command = {"type": "tempo.set_bpm", "payload": {"pointId": points[0]["pointId"], "beatsPerMinute": bpm}}
    return Read([command], tr(f"Tempo à {_shown(bpm)} BPM.", f"Tempo at {_shown(bpm)} BPM."))
