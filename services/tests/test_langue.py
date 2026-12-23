# SPDX-License-Identifier: AGPL-3.0-only
# Copyright (C) 2026 Samy B and contributors

"""What the services say and read when Proof is in English. The French is held by the other
tests, unchanged."""

from __future__ import annotations

import re
from pathlib import Path

import numpy as np
import pytest

from daw_services.copilot import ENGLISH_ANSWER, FRENCH_ANSWER, RULES, answering, beat, removals, simple
from daw_services.langue import LANGUAGE_VARIABLE
from daw_services.mcp import TOOLS, anglais, table_told, told_instructions
from daw_services.voice import Heard, Word
from daw_services.voice.doubt import judge
from daw_services.voice.names import find

FRENCH = re.compile(r"[éèêàùçôîûœ«»]", re.IGNORECASE)


@pytest.fixture
def in_english(monkeypatch):
    monkeypatch.setenv(LANGUAGE_VARIABLE, "en")


STATE = {
    "tracks": [
        {"trackId": "T1", "name": "Kick", "volumeDb": -6.0, "muted": False},
        {"trackId": "T2", "name": "Lead Pluck", "volumeDb": 0.0, "muted": True},
        {"trackId": "T3", "name": "Lead", "volumeDb": 0.0, "muted": False},
        {"trackId": "T4", "name": "Lead Track", "volumeDb": 0.0, "muted": False},
    ],
    "buses": [{"busId": "B1", "name": "Drums", "volumeDb": 0.0}],
    "master": {"trackId": "M", "name": "Master", "volumeDb": 0.0},
    "tempo": {"originPointId": "P", "points": [{"pointId": "P", "beatsPerMinute": 120}]},
}
BOUNDED = [
    {
        "name": "track.set_volume",
        "input_schema": {"properties": {"volumeDb": {"minimum": -100, "maximum": 6}}},
    },
    {
        "name": "tempo.set_bpm",
        "input_schema": {"properties": {"beatsPerMinute": {"minimum": 20, "maximum": 400}}},
    },
]

# Frozen: read as said, or left to the model.
SIMPLE = [
    ("raise the kick by 2 dB", {"trackId": "T1", "volumeDb": -4.0}),
    ("Turn the kick up by 2 dB.", {"trackId": "T1", "volumeDb": -4.0}),
    ("turn down the kick by 3 dB", {"trackId": "T1", "volumeDb": -9.0}),
    ("lower the Drums bus by 1.5 dB", {"trackId": "B1", "volumeDb": -1.5}),
    ("set the master to -3 dB", {"trackId": "M", "volumeDb": -3.0}),
    ("set the kick channel to -10 dB", {"trackId": "T1", "volumeDb": -10.0}),
    ("mute the kick", {"trackId": "T1", "muted": True}),
    ("unmute Lead Pluck", {"trackId": "T2", "muted": False}),
    ("set the tempo to 140", {"pointId": "P", "beatsPerMinute": 140.0}),
    ("tempo at 92 bpm", {"pointId": "P", "beatsPerMinute": 92.0}),
    ("raise the kick a little", None),
    ("mute the kick and the bass", None),
    ("mute the bass", None),
    ("make the kick louder", None),
    ("raise the kick by 40 dB", None),
    ("raise the kick by 2,000 dB", None),
    ("mute the lead track", None),
]


@pytest.mark.parametrize(("request_", "payload"), SIMPLE)
def test_a_simple_request_in_english(in_english, request_, payload):
    read = simple.read(request_, STATE, BOUNDED)
    if payload is None:
        assert read is None
    else:
        assert read is not None and read.commands[0]["payload"] == payload
        assert not FRENCH.search(read.text)


def test_a_beat_asked_in_english():
    for asked in (
        "make me a beat",
        "Make a full track",
        "give me a whole song, sad",
        "Proof, make a beat",
        "make me a dark trap beat at 140",
        "make me an afro beat",
    ):
        assert beat.asks_for_beat(asked), asked
    for other in (
        "make the kick louder",
        "make a loop of it",
        "how do I make a beat?",
        "make me a kick for this song",
        "make me a drum beat",
        "make me a track called Lead",
        "make a track for the vocals",
        "make a song shorter",
        "make a chorus like that song",
    ):
        assert not beat.asks_for_beat(other), other


def test_what_removes_much_is_asked_in_english(in_english):
    staged = [{"type": "track.remove", "payload": {}}] * 3
    asked = removals.too_much(staged, STATE)
    assert asked == "This removes 3 tracks out of 4. Shall I do it? Answer “yes” to do it."
    for word in ("Yes", "yes, do it", "go ahead", "ok", "yes, remove them"):
        assert removals.confirms(word), word
    for word in ("yes but keep the kick", "Sure?"):
        assert not removals.confirms(word), word


def test_the_prompts_change_only_the_language_of_the_answer(monkeypatch):
    monkeypatch.delenv(LANGUAGE_VARIABLE, raising=False)
    assert answering(RULES) == RULES
    monkeypatch.setenv(LANGUAGE_VARIABLE, "en")
    assert answering(RULES) == RULES.replace(FRENCH_ANSWER, ENGLISH_ANSWER)
    assert answering(RULES) != RULES


def _texts(schema):
    if isinstance(schema, dict):
        for key, value in schema.items():
            if key in ("description", "name") and isinstance(value, str):
                yield value
            yield from _texts(value)
    elif isinstance(schema, list):
        for one in schema:
            yield from _texts(one)


def test_every_mcp_tool_has_its_english_name_and_words(in_english):
    assert [tool["name"] for tool in TOOLS] == list(anglais.TOOLS)
    names = [anglais.tool(tool)["name"] for tool in TOOLS]
    assert len(set(names)) == len(names)
    for tool in TOOLS:
        told = anglais.tool(tool)
        for text in _texts(told):
            assert not FRENCH.search(text), text
    # The rules the copilot is benched with come after, in French.
    door = told_instructions().split("The rules of Proof's copilot")[0]
    assert not FRENCH.search(door)
    for name in re.findall(r"(?<![.\w])[a-z]+_[a-z_]+\b", door):
        assert name in names, name


def test_an_english_call_reaches_the_french_tool():
    given = {"request": "x", "commands": [], "folder": "y", "query": "z"}
    assert anglais.arguments(given) == {"demande": "x", "commandes": [], "dossier": "y", "query": "z"}
    assert anglais.answer({"fait": "Done", "sons": [{"nom": "a"}]}) == {
        "done": "Done",
        "sounds": [{"name": "a"}],
    }
    # The names under « identifiants » are the client's own.
    assert anglais.answer({"identifiants": {"suite": "01M"}}) == {"identifiers": {"suite": "01M"}}


def test_every_name_the_door_answers_with_has_its_english():
    source = Path(__file__).parents[2] / "core/ui/src/model/DoorSamples.cpp"
    names = re.findall(r'(?:sound|out)\.emplace_back\("(\w+)"', source.read_text(encoding="utf-8"))
    assert "sonDeProof" in names
    alike = {"role", "note", "bpm"}
    assert [name for name in names if name not in anglais.KEYS and name not in alike] == []


def test_the_table_of_commands_is_framed_in_english(in_english):
    told = table_told([{"name": "a.b", "input_schema": {"type": "object"}, "description": "x"}])
    assert told.startswith("One command per line") and not FRENCH.search(told)


def _heard(text: str) -> Heard:
    words = text.split()
    return Heard(text, [Word(word, 0.95, 0.3 * at) for at, word in enumerate(words)])


def test_an_english_phrase_is_sure_on_an_english_screen(monkeypatch):
    silence = np.zeros(16000, dtype=np.float32)
    names = ["Lead Pluck", "Kick"]
    monkeypatch.setenv(LANGUAGE_VARIABLE, "en")
    assert not judge(_heard("Raise the Lead Pluck track by three decibels"), silence, names).doubtful
    assert not judge(_heard("Make me a beat in F sharp minor"), silence, names).doubtful
    assert not judge(_heard("Can I hear the kick"), silence, names).doubtful
    assert find("Proof? What key am I in".split(), names) == []
    assert find("Export the song as a WAV file.".split(), names) == []
    french = judge(_heard("Monte le kick de trois décibels"), silence, names)
    assert french.doubtful and "this is not English" in french.reasons
    assert find("mute the Lead Plug track".split(), names)[0].name == "Lead Pluck"
    monkeypatch.delenv(LANGUAGE_VARIABLE)
    assert judge(_heard("Raise the kick by three decibels"), silence, names).doubtful
    assert not judge(_heard("Do mineur"), silence, names).doubtful
