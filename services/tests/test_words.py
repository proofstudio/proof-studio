# SPDX-License-Identifier: AGPL-3.0-only
# Copyright (C) 2026 Samy B and contributors

"""« Remplacer ce son »: a phrase read into the closed list of words, by a scripted provider.

What these prove: the tool's only answer is an enum of the DAW's words, a word
outside it never comes back even when the model writes it, the call is short
and light, and every failure is a French sentence. That the model reads the
phrases well is measured with the real key, apart.
"""

from __future__ import annotations

from typing import Any

from daw_services.copilot.words import (
    WORDS,
    WORDS_EFFORT,
    WORDS_MAX_TOKENS,
    WORDS_TOOL,
    WordsReader,
    words_tool,
)
from daw_services.ia_provider import ProviderUnavailable, ScriptedProvider, ToolCall, Turn, Usage


def words_turn(arguments: dict[str, Any], stop: str = "tool_use") -> Turn:
    call = ToolCall(call_id="toolu_1", name=WORDS_TOOL, arguments=arguments)
    return Turn(
        tool_calls=[call],
        usage=Usage(input_tokens=500, output_tokens=20),
        raw_content=[{"type": "tool_use", "id": "toolu_1", "name": WORDS_TOOL, "input": arguments}],
        stop_reason=stop,
    )


def test_the_tool_answers_only_with_the_words_of_the_daw() -> None:
    schema = words_tool()["input_schema"]
    assert schema["properties"]["words"]["items"]["enum"] == list(WORDS)
    assert schema["additionalProperties"] is False
    # The DAW's words, domain/kit/Replace.h, in its order.
    assert list(WORDS) == [
        "brighter",
        "darker",
        "shorter",
        "longer",
        "lower",
        "higher",
        "softer",
        "drier",
        "alike",
    ]


def test_a_phrase_comes_back_as_words_once_each_and_never_another() -> None:
    answer = {"words": ["softer", "drier", "softer", "dirtier"], "refused": ["sale", " "]}
    provider = ScriptedProvider([words_turn(answer)])
    read = WordsReader(provider).read("un clap moins agressif, plus sec et sale")
    assert read["words"] == ["softer", "drier"]
    assert read["refused"] == ["sale"]
    assert read["usage"]["inputTokens"] == 500
    assert [tool["name"] for tool in provider.calls[0]] == [WORDS_TOOL]
    assert provider.options[0] == {"max_tokens": WORDS_MAX_TOKENS, "effort": WORDS_EFFORT}


def test_a_cut_call_or_a_model_that_talks_fails_in_french() -> None:
    cut = WordsReader(ScriptedProvider([words_turn({"words": ["dar"]}, stop="max_tokens")])).read("x")
    assert cut["failed"] is True
    talks = WordsReader(ScriptedProvider([Turn(text="Je ne sais pas.")])).read("x")
    assert talks == {"failed": True, "message": "Je ne sais pas.", "usage": talks["usage"]}


def test_no_key_is_a_failure_the_card_can_say() -> None:
    class Unavailable(ScriptedProvider):
        def converse(self, *args: Any, **kwargs: Any) -> Turn:
            raise ProviderUnavailable("Pas de clé d'API.")

    assert WordsReader(Unavailable([])).read("plus sec") == {"failed": True, "message": "Pas de clé d'API."}
