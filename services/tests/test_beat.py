# SPDX-License-Identifier: AGPL-3.0-only
# Copyright (C) 2026 Samy B and contributors

"""« Fais-moi un beat »: the plan read from a sentence through a scripted model."""

from __future__ import annotations

from daw_services.copilot.beat import PLAN_TOOL, Planner, asks_for_beat, checked
from daw_services.ia_provider import ProviderUnavailable, ScriptedProvider, ToolCall, Turn, Usage


def test_a_tempo_said_is_kept_and_only_bounded():
    assert checked({"family": "trap", "bpm": 70})["bpm"] == 70.0
    bounded = checked({"family": "trap", "bpm": 300})
    assert bounded["bpm"] == 180.0
    assert any("300" in note for note in bounded["notes"])


def test_a_field_out_of_its_list_falls_back_and_is_said():
    plan = checked({"family": "dubstep", "tonic": "H", "mode": "dorian", "words": ["loud", "dark", "dark"]})
    assert (plan["family"], plan["tonic"], plan["mode"], plan["words"]) == ("trap", "A", "minor", ["dark"])
    assert any("dubstep" in note for note in plan["notes"])


def test_the_model_reads_the_sentence_and_its_plan_is_checked():
    answer = {
        "family": "drill",
        "bpm": 142,
        "tonic": "C#",
        "mode": "minor",
        "words": ["dark"],
        "form": "courte",
        "lyrics": ["cold night", "no light"],
        "said": "Une drill sombre et courte.",
    }
    turn = Turn(
        text="", tool_calls=[ToolCall("1", PLAN_TOOL, answer)], stop_reason="tool_use", usage=Usage(10, 5)
    )
    read = Planner(ScriptedProvider([turn])).read("drill froide courte en do dièse mineur")
    assert read["usage"] == Usage(10, 5)  # summed by the bench as it is
    assert read["plan"]["lyrics"] == ["cold night", "no light"]
    assert read["plan"]["notes"] == []


def test_a_model_that_does_not_call_the_tool_gives_no_plan():
    turn = Turn(text="Je ne sais pas.", tool_calls=[], stop_reason="end_turn", usage=Usage(10, 5))
    assert Planner(ScriptedProvider([turn])).read("lofi 80") == {"plan": None, "usage": Usage(10, 5)}
    assert Planner(None).read("lofi 80")["plan"] is None


def test_a_model_that_cannot_be_asked_says_why():
    class Down:
        def converse(self, *_, **__):
            raise ProviderUnavailable("Pas de réseau.")

    assert Planner(Down()).read("lofi 80") == {"plan": None, "usage": Usage(), "failure": "Pas de réseau."}


def test_a_beat_is_asked_for_in_the_words_the_daw_knows():
    """The same as core/tests/BeatTests.cpp, « what a sentence asks for »."""
    for asked in (
        "Fais-moi un beat",
        "  proof, fais moi un morceau triste",
        "Fais-moi une prod drill",
        "fais-moi un son entier",
        "Proof : fais-moi  un beat",
    ):
        assert asks_for_beat(asked), asked
    for other in ("fais-moi un son de kick", "un beat trap", "montre-moi comment faire un beat", ""):
        assert not asks_for_beat(other), other
