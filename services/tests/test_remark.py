# SPDX-License-Identifier: AGPL-3.0-only
# Copyright (C) 2026 Samy B and contributors

from __future__ import annotations

import json
from typing import Any

from daw_services.copilot.remark import NONE, REMARK_TOOL, Remarker
from daw_services.ia_provider import ProviderUnavailable, ToolCall, Turn, Usage

FINDINGS = [
    {"id": "sans-melodie", "phrase": "Ton morceau n'a pas de mélodie."},
    {"id": "meme-contenu", "phrase": "« Refrain » rejoue « Couplet » note pour note."},
]


class Scripted:
    model = "claude-sonnet-5-5"

    def __init__(self, turn: Turn | None) -> None:
        self.turn = turn
        self.seen: list[Any] = []
        self.tools: list[Any] = []
        self.system = ""

    def converse(self, system, messages, tools, **_options) -> Turn:
        self.seen.append(messages)
        self.tools = tools
        self.system = system
        if self.turn is None:
            raise ProviderUnavailable("réseau parti")
        return self.turn


def chose(choice: str, **turn: Any) -> Turn:
    return Turn(tool_calls=[ToolCall("r", REMARK_TOOL, {"choix": choice})], usage=Usage(10, 5), **turn)


def test_the_model_sees_the_song_and_the_findings_and_names_one() -> None:
    provider = Scripted(chose("meme-contenu"))

    decided = Remarker(provider).choose({"bars": 36, "missing": ["mélodie"]}, FINDINGS)

    assert decided["choice"] == "meme-contenu"
    sent = json.loads(provider.seen[0][0]["content"])
    assert sent["lecture"]["missing"] == ["mélodie"]
    assert sent["constats"] == FINDINGS
    allowed = provider.tools[0]["input_schema"]["properties"]["choix"]["enum"]
    assert allowed == ["sans-melodie", "meme-contenu", NONE]


def test_the_model_writes_no_sentence() -> None:
    # « ton clip sature », « ton pont arrive comme une outro ». Nothing the model writes is heard.
    assert list(Remarker(Scripted(chose(NONE))).choose({}, FINDINGS)) == ["choice", "usage"]
    provider = Scripted(chose(NONE))
    Remarker(provider).choose({}, FINDINGS)
    assert list(provider.tools[0]["input_schema"]["properties"]) == ["choix"]


def test_a_breakdown_is_a_failure_not_a_silence() -> None:
    assert Remarker(Scripted(None)).choose({}, FINDINGS)["failed"]
    assert Remarker(Scripted(Turn(text="Bonjour"))).choose({}, FINDINGS)["failed"]
    assert Remarker(Scripted(chose("sans-melodie", stop_reason="max_tokens"))).choose({}, FINDINGS)["failed"]
