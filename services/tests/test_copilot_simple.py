# SPDX-License-Identifier: AGPL-3.0-only
# Copyright (C) 2026 Samy B and contributors

"""The simple requests read without a model: what it takes, and above all what it leaves to the model."""

from __future__ import annotations

import copy
from typing import Any

import pytest

from daw_services.copilot.simple import read

ORIGIN = "01JBWQ7Z0000000000000TEMP0"
STATE: dict[str, Any] = {
    "tempo": {
        "originPointId": ORIGIN,
        "points": [{"pointId": ORIGIN, "startBeats": 0.0, "beatsPerMinute": 107.0}],
    },
    "tracks": [
        {"trackId": "T-KICK", "name": "Kick", "volumeDb": 0.0, "muted": False},
        {"trackId": "T-CHARLEYS", "name": "Charleys", "volumeDb": -6.0, "muted": False},
        {"trackId": "T-BASSE", "name": "Basse", "volumeDb": -3.0, "muted": True},
        {"trackId": "T-808", "name": "808", "volumeDb": 0.0, "muted": False},
        {"trackId": "T-ACCORDS", "name": "Accords à l'octave", "volumeDb": 0.0, "muted": False},
    ],
    "buses": [
        {"busId": "B-KICK", "name": "Kick", "volumeDb": 0.0, "muted": False},
        {"busId": "B-BATTERIE", "name": "Batterie", "volumeDb": -1.0, "muted": False},
    ],
    "master": {"trackId": "MASTER", "name": "Master", "volumeDb": 0.0, "muted": False},
}


def bounded(name: str, field: str, low: float, high: float) -> dict[str, Any]:
    schema = {"properties": {field: {"type": "number", "minimum": low, "maximum": high}}}
    return {"name": name, "description": "", "input_schema": schema}


TOOLS = [
    bounded("track.set_volume", "volumeDb", -100.0, 6.0),
    bounded("tempo.set_bpm", "beatsPerMinute", 20.0, 300.0),
]


def commands(request: str, state: dict[str, Any] = STATE, tools: list[dict[str, Any]] = TOOLS) -> Any:
    found = read(request, state, tools)
    return None if found is None else found.commands


def test_a_volume_up_or_down_is_the_current_volume_plus_the_amount() -> None:
    assert commands("monte le kick de 3 dB") == [
        {"type": "track.set_volume", "payload": {"trackId": "T-KICK", "volumeDb": 3.0}}
    ]
    assert commands("Baisse les charleys de 2,5 dB.") == [
        {"type": "track.set_volume", "payload": {"trackId": "T-CHARLEYS", "volumeDb": -8.5}}
    ]
    assert commands("mets le 808 à -4 dB") == [
        {"type": "track.set_volume", "payload": {"trackId": "T-808", "volumeDb": -4.0}}
    ]
    assert read("monte le kick de 3 dB", STATE, TOOLS).text == "Kick : de 0 à 3 dB."


def test_a_name_is_read_without_accents_or_capitals_and_a_channel_comes_before_its_insert() -> None:
    assert commands("monte les ACCORDS A L'OCTAVE de 1 db")[0]["payload"]["trackId"] == "T-ACCORDS"
    assert commands("monte le bus Batterie de 1,5 dB")[0]["payload"] == {
        "trackId": "B-BATTERIE",
        "volumeDb": 0.5,
    }
    assert commands("baisse l'insert kick de 1 dB")[0]["payload"]["trackId"] == "B-KICK"
    assert commands("baisse le master de 1 dB")[0]["payload"]["trackId"] == "MASTER"


def test_mute_and_back_and_the_tempo() -> None:
    assert commands("coupe le kick") == [
        {"type": "track.set_muted", "payload": {"trackId": "T-KICK", "muted": True}}
    ]
    assert commands("remets la basse") == [
        {"type": "track.set_muted", "payload": {"trackId": "T-BASSE", "muted": False}}
    ]
    assert commands("passe le tempo à 140") == [
        {"type": "tempo.set_bpm", "payload": {"pointId": ORIGIN, "beatsPerMinute": 140.0}}
    ]
    assert commands("tempo à 92 bpm")[0]["payload"]["beatsPerMinute"] == 92.0


@pytest.mark.parametrize(
    "request_",
    [
        "baisse un peu la basse",  # how much is the model's to say
        "baisse le saxophone de 3 dB",  # no such strip: the model says so
        "baisse une piste de 3 dB",  # which one: the model asks
        "mets le kick à -3 dB mais surtout ne touche pas au kick",  # a word more
        "monte le kick et le clap de 2 dB",  # two at once
        "monte le kick de 9 dB",  # past the DAW's bound
        "baisse le kick de -3 dB",  # two directions in one
        "mets le tempo à 5000",  # past the bound: the model tells the limit
        "mets le kick à 0 dB",  # already so
        "coupe la basse",  # already muted
        "remets le kick",  # not muted
        "montre-moi comment monter le kick de 3 dB",  # « Montre-moi » never does
        "coupe le bloc en deux",
    ],
)
def test_anything_more_than_a_simple_safe_request_is_the_models(request_: str) -> None:
    assert commands(request_) is None


def test_a_name_two_strips_answer_to_is_the_models() -> None:
    twice = copy.deepcopy(STATE)
    twice["tracks"].append({"trackId": "T-KICK2", "name": "kick", "volumeDb": 0.0, "muted": False})
    assert commands("monte le kick de 1 dB", twice) is None


def test_a_song_with_tempo_changes_is_the_models() -> None:
    changing = copy.deepcopy(STATE)
    changing["tempo"]["points"].append({"pointId": "P2", "startBeats": 64.0, "beatsPerMinute": 90.0})
    assert commands("passe le tempo à 140", changing) is None


def test_without_the_bounds_of_the_daw_nothing_is_read() -> None:
    assert commands("monte le kick de 3 dB", tools=[]) is None
    assert commands("passe le tempo à 140", tools=[]) is None
