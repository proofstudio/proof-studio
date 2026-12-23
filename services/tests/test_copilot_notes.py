# SPDX-License-Identifier: AGPL-3.0-only
# Copyright (C) 2026 Samy B and contributors

"""The model writes the notes: the pipe, against a fake DAW and a scripted provider.

What these prove: that the consigne and the read change only while the DAW offers notes.write, that a line
goes to the DAW as one staged call and is told back what Proof wrote, that a refused or cut line is written
by the rules and said so, and that a request that shows keeps what it was judged with.

What they cannot prove: that the notes are music. A bench counts them, an ear decides.
"""

from __future__ import annotations

import json
from typing import Any

import pytest
from test_copilot import FakeDaw, connected, tool_turn

from daw_services.copilot import (
    CUT_CALL,
    CUT_NOTES,
    FELL_BACK,
    FELL_SILENT,
    GENERATOR_TOOL,
    NOTES_CONTEXT,
    NOTES_PROMPT,
    NOTES_TOOL,
    READ_TOOLS,
    SHOW_PROMPT,
    SYSTEM_PROMPT,
    Agent,
)
from daw_services.ia_provider import ProviderUnavailable, ScriptedProvider, ToolCall, Turn

GENERATE = {"name": GENERATOR_TOOL, "description": "le générateur", "input_schema": {}}
WRITE = {"name": NOTES_TOOL, "description": "les notes", "input_schema": {}}
OTHERS = [
    {"name": "clip.create_midi", "description": "une ligne", "input_schema": {}},
    {"name": "track.add", "description": "piste", "input_schema": {}},
]
LINE = "01JBWQ7Z0000000000000CL1P0"
NOTES = [[0, 1, 69, 100], [1, 0.5, 72, 90], [4, 2, 65, 96]]


def writing_daw(check: Any = None, writes: bool = True) -> FakeDaw:
    """A DAW whose setting says the model writes the notes (or the rules, `writes` false)."""
    fake = FakeDaw(
        check=check or (lambda _commands: {"ok": True}),
        tools=[*OTHERS, GENERATE, *([WRITE] if writes else [])],
        guide=True,
    )
    fake.start()
    return fake


def write_call(call_id: str = "w", notes: list[list[float]] | None = None, clip: str = LINE) -> ToolCall:
    return ToolCall(call_id, NOTES_TOOL, {"clipId": clip, "role": "melody", "notes": notes or NOTES})


def names(tools: list[dict[str, Any]]) -> list[str]:
    return [tool["name"] for tool in tools]


def test_the_consigne_of_the_notes_replaces_the_generator_s_and_nothing_else() -> None:
    start = SYSTEM_PROMPT.index("- Pour écrire de la musique")
    end = SYSTEM_PROMPT.index("- Un instrument se charge")
    assert NOTES_PROMPT.startswith(SYSTEM_PROMPT[:start])
    assert NOTES_PROMPT.endswith(SYSTEM_PROMPT[end:])
    written = NOTES_PROMPT[start : len(NOTES_PROMPT) - len(SYSTEM_PROMPT[end:])]
    # The model composes melody, bass and chords; drums stay the generator's.
    assert "notes.write" in written and "notes.context" in written
    assert "role rhythm" in written
    assert "qu'un accord" not in written  # the generator's one chord a bar is not its rule
    # What a person expects of « une autre » and « trop simple ».
    assert "même tonalité" in written and "jamais moins" in written
    # The rules' prompt does not know the tool: it is today's, untouched.
    assert "notes.write" not in SYSTEM_PROMPT and "notes.context" not in SYSTEM_PROMPT
    assert NOTES_CONTEXT not in [tool["name"] for tool in READ_TOOLS]


def test_while_the_daw_offers_it_the_model_is_given_the_consigne_and_the_read() -> None:
    daw = writing_daw()
    try:
        provider = ScriptedProvider([Turn(text="Rien à faire.")])
        Agent(connected(daw), provider).answer("une mélodie")
        assert provider.systems == [NOTES_PROMPT]
        offered = names(provider.calls[0])
        assert NOTES_TOOL in offered and NOTES_CONTEXT in offered and GENERATOR_TOOL in offered
    finally:
        daw.stop()


def test_one_setting_gives_the_rules_back_prompt_and_tools() -> None:
    daw = writing_daw(writes=False)
    try:
        provider = ScriptedProvider([Turn(text="Rien à faire.")])
        Agent(connected(daw), provider).answer("une mélodie")
        assert provider.systems == [SYSTEM_PROMPT]
        offered = names(provider.calls[0])
        assert NOTES_TOOL not in offered and NOTES_CONTEXT not in offered
        assert GENERATOR_TOOL in offered
    finally:
        daw.stop()


def test_a_request_that_shows_keeps_the_prompt_and_the_tools_it_was_judged_with() -> None:
    daw = writing_daw()
    try:
        copilot = ScriptedProvider([], model="copilote")
        showing = ScriptedProvider([Turn(text="Regarde.")], model="montre")
        Agent(connected(daw), copilot, showing=showing).answer("montre-moi comment écrire une mélodie")
        assert showing.systems == [SHOW_PROMPT] and copilot.systems == []
        offered = names(showing.calls[0])
        assert NOTES_TOOL not in offered and NOTES_CONTEXT not in offered
    finally:
        daw.stop()


def test_the_context_is_read_from_the_daw_with_what_was_named_only() -> None:
    daw = writing_daw()
    try:
        provider = ScriptedProvider(
            [
                tool_turn(ToolCall("c", NOTES_CONTEXT, {"clipId": LINE, "patternId": ""})),
                Turn(text="La mineur, un accord par mesure."),
            ]
        )
        answer = Agent(connected(daw), provider).answer("qu'est-ce qui joue sous ma mélodie ?")
        assert not answer.failed and not daw.executed
        assert daw.contexts == [{"clipId": LINE}]
        handed = json.loads(provider.messages[-1][-1]["content"][0]["content"])
        assert handed["key"] == {"tonic": "A", "mode": "minor"}
    finally:
        daw.stop()


def test_a_line_goes_to_the_daw_as_one_call_and_the_model_is_told_what_proof_wrote() -> None:
    def check(commands: list[dict[str, Any]]) -> dict[str, Any]:
        written = [
            {"index": index, "notes": {"written": len(command["payload"]["notes"]), "lengthBeats": 16.0}}
            for index, command in enumerate(commands)
            if command["type"] == NOTES_TOOL
        ]
        return {"ok": True, "steps": 9, "written": written}

    daw = writing_daw(check)
    try:
        provider = ScriptedProvider(
            [
                tool_turn(
                    ToolCall("a", "clip.create_midi", {"trackId": "T", "clipId": "$new:lead"}),
                    write_call("w", clip="$new:lead"),
                ),
                Turn(text="Une mélodie en la mineur, quatre mesures."),
            ]
        )
        answer = Agent(connected(daw), provider).answer("écris une mélodie")

        assert not answer.failed and answer.refused == []
        assert answer.text == "Une mélodie en la mineur, quatre mesures."
        sent = daw.executed[0]["commands"]
        assert [command["type"] for command in sent] == ["clip.create_midi", NOTES_TOOL]
        # The line it created and the line it wrote on are the same one, minted once.
        assert sent[1]["payload"]["clipId"] == sent[0]["payload"]["clipId"] != "$new:lead"
        assert sent[1]["payload"]["notes"] == NOTES
        results = provider.messages[-1][-1]["content"]
        assert json.loads(results[1]["content"]) == {"staged": True, "written": 3, "lengthBeats": 16.0}
        assert json.loads(results[0]["content"]) == {"staged": True}
    finally:
        daw.stop()


def _refusing_high_notes(commands: list[dict[str, Any]]) -> dict[str, Any]:
    for index, command in enumerate(commands):
        if command["type"] == NOTES_TOOL and any(note[2] > 127 for note in command["payload"]["notes"]):
            return {"ok": False, "index": index, "message": "notes[0] : la hauteur 130 n'existe pas"}
    return {"ok": True}


def test_a_refused_line_the_model_corrects_is_its_own_and_nothing_falls_back() -> None:
    daw = writing_daw(_refusing_high_notes)
    try:
        provider = ScriptedProvider(
            [
                tool_turn(write_call("a", [[0, 1, 130, 100]])),
                tool_turn(write_call("b")),
                Turn(text="Une mélodie."),
            ]
        )
        answer = Agent(connected(daw), provider).answer("écris une mélodie")

        assert answer.text == "Une mélodie." and answer.refused == []
        refused = provider.messages[1][-1]["content"][0]
        assert refused["is_error"] is True and "hauteur 130" in refused["content"]
        assert [command["type"] for command in daw.executed[0]["commands"]] == [NOTES_TOOL]
    finally:
        daw.stop()


def test_a_line_refused_to_the_end_is_written_by_the_rules_and_proof_says_so() -> None:
    daw = writing_daw(_refusing_high_notes)
    try:
        provider = ScriptedProvider(
            [
                tool_turn(
                    ToolCall("t", "track.add", {"trackId": "$new:lead", "name": "Lead"}),
                    write_call("a", [[0, 1, 130, 100]]),
                ),
                Turn(text="Une mélodie en la mineur, c'est écrit."),
            ]
        )
        answer = Agent(connected(daw), provider).answer("écris une mélodie")

        assert not answer.failed
        # Never the model's sentence over notes that are not its own.
        assert answer.text == FELL_BACK and "par les règles" in answer.text
        assert answer.refused == ["notes.write : notes[0] : la hauteur 130 n'existe pas"]
        sent = daw.executed[0]["commands"]
        assert [command["type"] for command in sent] == ["track.add", GENERATOR_TOOL]
        assert sent[1]["payload"] == {"clipId": LINE, "role": "melody"}
    finally:
        daw.stop()


def test_a_line_cut_by_the_length_is_written_by_the_rules_on_the_line_the_request_opened() -> None:
    daw = writing_daw()
    try:
        cut = tool_turn(
            ToolCall("a", "clip.create_midi", {"trackId": "T", "clipId": "$new:lead"}),
            ToolCall("w", NOTES_TOOL, {}),  # its arguments were lost with the cut
        )
        cut.stop_reason = "max_tokens"
        provider = ScriptedProvider([cut, Turn(text="Une mélodie, c'est écrit.")])
        answer = Agent(connected(daw), provider).answer("écris une mélodie")

        # Nothing was refused: the sentence says it did not get to the end.
        assert answer.text == FELL_SILENT
        assert CUT_NOTES in provider.messages[-1][-1]["content"][1]["content"]
        sent = daw.executed[0]["commands"]
        assert [command["type"] for command in sent] == ["clip.create_midi", GENERATOR_TOOL]
        assert sent[1]["payload"] == {"clipId": sent[0]["payload"]["clipId"]}
    finally:
        daw.stop()


def test_a_cut_call_is_told_as_before_while_the_rules_write() -> None:
    daw = writing_daw(writes=False)
    try:
        cut = tool_turn(ToolCall("g", GENERATOR_TOOL, {}))
        cut.stop_reason = "max_tokens"
        provider = ScriptedProvider([cut, Turn(text="Rien.")])
        Agent(connected(daw), provider).answer("écris une mélodie")
        assert provider.messages[-1][-1]["content"][0]["content"] == CUT_CALL
        assert NOTES_TOOL not in CUT_CALL
    finally:
        daw.stop()


def test_a_line_left_empty_on_purpose_after_a_cut_sent_again_stays_empty() -> None:
    daw = writing_daw()
    try:
        cut = tool_turn(
            ToolCall("a", "clip.create_midi", {"trackId": "T", "clipId": "$new:lead"}),
            ToolCall("e", "clip.create_midi", {"trackId": "U", "clipId": "$new:vide"}),
            ToolCall("w", NOTES_TOOL, {}),
        )
        cut.stop_reason = "max_tokens"
        provider = ScriptedProvider([cut, tool_turn(write_call("x", clip="$new:lead")), Turn(text="Écrite.")])
        answer = Agent(connected(daw), provider).answer("une mélodie, et une ligne vide à côté")
        assert answer.text == "Écrite."
        sent = [command["type"] for command in daw.executed[0]["commands"]]
        assert sent == ["clip.create_midi", "clip.create_midi", NOTES_TOOL]
    finally:
        daw.stop()


def test_notes_refused_that_were_to_be_added_never_let_the_rules_write_over_the_line() -> None:
    daw = writing_daw(_refusing_high_notes)
    try:
        added = write_call("a", [[0, 1, 130, 100]])
        added.arguments["replace"] = False
        provider = ScriptedProvider([tool_turn(added), Turn(text="Je n'y arrive pas.")])
        answer = Agent(connected(daw), provider).answer("ajoute un contre-chant sur la même ligne")
        assert answer.text == "Je n'y arrive pas."
        assert not daw.executed
    finally:
        daw.stop()


def test_a_request_that_showed_is_never_written_by_the_rules() -> None:
    daw = writing_daw(_refusing_high_notes)
    try:
        refused = write_call("a", [[0, 1, 130, 100]])
        shown = ToolCall("s", "guide.show", {"steps": [{"target": "transport.play"}]})
        provider = ScriptedProvider([tool_turn(refused), tool_turn(shown), Turn(text="Regarde.")])
        answer = Agent(connected(daw), provider).answer("comment j'écris une mélodie ?")
        assert answer.text == "Regarde."
        assert not daw.executed
    finally:
        daw.stop()


def test_a_model_forced_that_shows_is_not_offered_the_notes() -> None:
    daw = writing_daw()
    try:
        forced = ScriptedProvider([Turn(text="Regarde.")])
        Agent(connected(daw), forced).answer("montre-moi comment écrire une mélodie")
        offered = names(forced.calls[0])
        assert NOTES_TOOL not in offered and NOTES_CONTEXT not in offered
        assert forced.systems == [SYSTEM_PROMPT]
    finally:
        daw.stop()


def test_a_cut_line_sent_again_whole_is_the_model_s() -> None:
    daw = writing_daw()
    try:
        cut = tool_turn(
            ToolCall("a", "clip.create_midi", {"trackId": "T", "clipId": "$new:lead"}),
            ToolCall("w", NOTES_TOOL, {}),
        )
        cut.stop_reason = "max_tokens"
        provider = ScriptedProvider([cut, tool_turn(write_call("x", clip="$new:lead")), Turn(text="Écrite.")])
        answer = Agent(connected(daw), provider).answer("écris une mélodie")

        assert answer.text == "Écrite."
        sent = daw.executed[0]["commands"]
        assert [command["type"] for command in sent] == ["clip.create_midi", NOTES_TOOL]
    finally:
        daw.stop()


def test_a_line_refused_then_written_elsewhere_is_left_as_the_person_had_it() -> None:
    other = "01JBWQ7Z0000000000000CL1P1"

    def check(commands: list[dict[str, Any]]) -> dict[str, Any]:
        for index, command in enumerate(commands):
            if command["type"] == NOTES_TOOL and command["payload"]["clipId"] == LINE:
                return {"ok": False, "index": index, "message": "notes[2] : fixés à la main"}
        return {"ok": True}

    daw = writing_daw(check)
    try:
        provider = ScriptedProvider(
            [tool_turn(write_call("a")), tool_turn(write_call("b", clip=other)), Turn(text="Sur une autre.")]
        )
        answer = Agent(connected(daw), provider).answer("écris une mélodie")
        # The model's melody is in: the rules do not write a second one on the line it gave up.
        assert answer.text == "Sur une autre."
        sent = daw.executed[0]["commands"]
        assert [(command["type"], command["payload"]["clipId"]) for command in sent] == [(NOTES_TOOL, other)]
    finally:
        daw.stop()


def test_a_refused_line_the_model_then_gives_to_the_generator_is_not_written_twice() -> None:
    daw = writing_daw(_refusing_high_notes)
    try:
        generated = ToolCall("g", GENERATOR_TOOL, {"clipId": LINE, "role": "melody"})
        refused = tool_turn(write_call("a", [[0, 1, 130, 100]]))
        provider = ScriptedProvider([refused, tool_turn(generated), Turn(text="Par le générateur.")])
        answer = Agent(connected(daw), provider).answer("écris une mélodie")
        assert answer.text == "Par le générateur."
        sent = [(command["type"], command["payload"]["clipId"]) for command in daw.executed[0]["commands"]]
        assert sent == [(GENERATOR_TOOL, LINE)]
    finally:
        daw.stop()


class Silent:
    """A model that answers its first turns, then falls silent."""

    model = "muet"

    def __init__(self, turns: list[Turn]) -> None:
        self._turns = list(turns)

    def converse(self, system: str, messages: Any, tools: Any, **options: Any) -> Turn:
        del system, messages, tools, options
        if not self._turns:
            raise ProviderUnavailable("Le modèle est injoignable.")
        return self._turns.pop(0)


def test_a_model_fallen_silent_with_a_line_open_leaves_it_to_the_rules_and_proof_says_so() -> None:
    daw = writing_daw()
    try:
        opened = tool_turn(ToolCall("a", "clip.create_midi", {"trackId": "T", "clipId": "$new:lead"}))
        answer = Agent(connected(daw), Silent([opened])).answer("écris une mélodie")
        assert not answer.failed
        assert answer.text == FELL_SILENT and "par les règles" in answer.text
        sent = daw.executed[0]["commands"]
        assert [command["type"] for command in sent] == ["clip.create_midi", GENERATOR_TOOL]
        assert sent[1]["payload"] == {"clipId": sent[0]["payload"]["clipId"]}
    finally:
        daw.stop()


OPENED = ToolCall("a", "clip.create_midi", {"trackId": "T", "clipId": "$new:lead"})
GENERATED = ToolCall("g", GENERATOR_TOOL, {"clipId": "$new:lead", "role": "melody"})


@pytest.mark.parametrize(
    ("writes", "calls"),
    [
        (True, []),  # silent from its first turn: nothing is known of what it would have written
        (True, [OPENED, GENERATED]),  # the line it opened is already written
        (False, [OPENED]),  # the rules write the notes: that path is today's, to the letter
    ],
)
def test_a_model_fallen_silent_with_no_line_to_write_is_said_as_before(writes: bool, calls: list) -> None:
    daw = writing_daw(writes=writes)
    try:
        answer = Agent(connected(daw), Silent([tool_turn(*calls)] if calls else [])).answer("une mélodie")
        assert answer.failed and answer.text == "Le modèle est injoignable."
        assert not daw.executed
    finally:
        daw.stop()


def test_the_rules_do_not_write_a_line_the_daw_would_refuse_them_too() -> None:
    def check(commands: list[dict[str, Any]]) -> dict[str, Any]:
        for index, command in enumerate(commands):
            if command["type"] in (NOTES_TOOL, GENERATOR_TOOL):
                return {"ok": False, "index": index, "message": "clipId : aucune ligne de ce nom"}
        return {"ok": True}

    daw = writing_daw(check)
    try:
        provider = ScriptedProvider([tool_turn(write_call("a")), Turn(text="Je n'ai pas trouvé la ligne.")])
        answer = Agent(connected(daw), provider).answer("écris une mélodie")
        assert answer.text == "Je n'ai pas trouvé la ligne."
        assert answer.refused == ["notes.write : clipId : aucune ligne de ce nom"]
        assert not daw.executed
    finally:
        daw.stop()


@pytest.mark.parametrize("writes", [True, False])
def test_without_a_refusal_nothing_is_added_to_what_the_model_staged(writes: bool) -> None:
    daw = writing_daw(writes=writes)
    try:
        call = ToolCall("a", "clip.create_midi", {"trackId": "T", "clipId": "$new:vide"})
        provider = ScriptedProvider([tool_turn(call), Turn(text="Une ligne vide.")])
        answer = Agent(connected(daw), provider).answer("ouvre une ligne vide")
        assert answer.text == "Une ligne vide."
        assert [command["type"] for command in daw.executed[0]["commands"]] == ["clip.create_midi"]
    finally:
        daw.stop()
