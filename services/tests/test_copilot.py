# SPDX-License-Identifier: AGPL-3.0-only
# Copyright (C) 2026 Samy B and contributors

"""The pipe, tested against a fake DAW and a scripted provider.

What these prove: that a request becomes one group, that a read is answered
before the commands are staged, that a $new: name becomes one identifier used
everywhere, and that every failure says something in French instead of
crashing.

What they cannot prove: that the screen moved. That is checked on the real
binary, with the real model, by looking at it. A test that questions the state
proves the state, never the effect.
"""

from __future__ import annotations

import json
import socket
import threading
import time
from typing import Any

import pytest

from daw_services.copilot import (
    CUT_THINKING,
    MAX_TURNS,
    MEMORY_CHARACTERS,
    MEMORY_EXCHANGES,
    Agent,
    Answer,
    resolve_new_ids,
)
from daw_services.ia_provider import ProviderUnavailable, ScriptedProvider, ToolCall, Turn, Usage
from daw_services.rpc import Peer, RpcError

STATE: dict[str, Any] = {
    "tempo": {"originPointId": "01JBWQ7Z0000000000000TEMP0", "points": []},
    "tracks": [
        {
            "trackId": "01JBWQ7Z0000000000000TRACK",
            "index": 1,
            "name": "Basse",
            "volumeDb": -6.0,
            "clips": [{"clipId": "01JBWQ7Z0000000000000CL1P0", "noteCount": 2}],
            "plugins": [],
        }
    ],
    "transport": {"playing": False},
    "machinePlugins": {"total": 1, "listed": [{"format": "CLAP", "name": "Vital"}]},
}

NOTES: dict[str, Any] = {
    "clipId": "01JBWQ7Z0000000000000CL1P0",
    "notes": [
        {"id": "01JBWQ7Z0000000000000N0TE1", "pitch": 60},
        {"id": "01JBWQ7Z0000000000000N0TE2", "pitch": 64},
    ],
}


LEVELS: dict[str, Any] = {
    "playing": True,
    "windowSeconds": 0.3,
    "strips": [
        {
            "strip": "01JBWQ7Z0000000000000TRACK",
            "name": "Basse",
            "peakDb": -9.5,
            "rmsDb": -18.2,
            "over": False,
        },
        {"strip": "master", "name": "Master", "peakDb": -3.0, "rmsDb": -12.4, "over": False},
    ],
}


GUIDE_TARGETS = [
    {
        "id": "canvas.line_name",
        "what": "déplier le piano-roll d'une ligne",
        "gesture": "clic sur le nom d'une ligne d'un seul canal",
        "subject": "une ligne de la toile",
    },
    {"id": "transport.play", "what": "lancer la lecture", "gesture": "Espace", "subject": ""},
]


class FakeDaw:
    """A DAW that answers the four methods the copilot uses, and remembers."""

    def __init__(
        self,
        refuse: str | None = None,
        check: Any = None,
        unplayed: str = "",
        hold: float = 0.0,
        guide: bool = False,
        tools: list[dict[str, Any]] | None = None,
    ) -> None:
        self.executed: list[dict[str, Any]] = []
        # What tools.list gives; by default without bounds, so that no request is read without the model.
        self.tools = tools
        # « Montre-moi »: a DAW that knows guide.targets and guide.show, and what it showed.
        self.guide = guide
        self.shown: list[dict[str, Any]] = []
        # How long commands.execute takes, and the requests given up on.
        self.hold = hold
        self.cancelled: list[Any] = []
        self.parameters_asked: list[dict[str, Any]] = []
        # What commands.execute says the plugins do not play, once applied.
        self.unplayed = unplayed
        self.mixes: list[dict[str, Any]] = []
        self.separations: list[dict[str, Any]] = []
        self.beats: list[dict[str, Any]] = []
        self.arrangements: list[dict[str, Any]] = []
        # What notes.context was asked for (the model writes the notes).
        self.contexts: list[dict[str, Any]] = []
        self.checked: list[list[dict[str, Any]]] = []
        self.refuse = refuse
        # What commands.check answers; None plays a DAW from before it existed.
        self.check = check
        self._listener = socket.socket()
        self._listener.bind(("127.0.0.1", 0))
        self._listener.listen(1)
        self.port = self._listener.getsockname()[1]
        self._peer: Peer | None = None
        self._thread: threading.Thread | None = None

    def start(self) -> None:
        def serve() -> None:
            connection, _ = self._listener.accept()
            self._peer = Peer(
                connection,
                {
                    "state.get": lambda _params: STATE,
                    "tools.list": lambda _params: (
                        self.tools
                        or [
                            {"name": "track.set_volume", "description": "volume", "input_schema": {}},
                            {"name": "track.add", "description": "piste", "input_schema": {}},
                            {"name": "plugin.insert", "description": "plugin", "input_schema": {}},
                            {"name": "note.quantize", "description": "quantise", "input_schema": {}},
                        ]
                    ),
                    "clip.notes": lambda _params: NOTES,
                    "plugins.find": lambda params: {"query": params.get("query", ""), "found": []},
                    "plugin.parameters": self._parameters,
                    "mix.levels": lambda _params: LEVELS,
                    "gestures.list": lambda _params: {"flux": ["F3 : ouvre le mixer sur son flux"]},
                    "song.read": lambda _params: {"bars": 36, "form": "A B B", "findings": ["Pas de basse."]},
                    "notes.context": self._context,
                    "mix.start": self._mix_start,
                    "stems.separate": self._separate,
                    "beat.make": self._beat,
                    "arrangement.reference": self._arrange,
                    "commands.execute": self._execute,
                    "rpc.cancel": lambda params: self.cancelled.append(params.get("id")),
                    **({"commands.check": self._check} if self.check is not None else {}),
                    **(
                        {
                            "guide.targets": lambda _params: GUIDE_TARGETS,
                            "guide.show": self._show,
                        }
                        if self.guide
                        else {}
                    ),
                },
            )
            self._peer.serve_forever()

        self._thread = threading.Thread(target=serve, daemon=True)
        self._thread.start()

    def _context(self, params: dict[str, Any]) -> dict[str, Any]:
        self.contexts.append(params)
        return {"key": {"tonic": "A", "mode": "minor"}, "bars": [{"bar": 1, "chord": "Am"}], "kick": [0.0]}

    def _show(self, params: dict[str, Any]) -> dict[str, Any]:
        self.shown.append(params)
        return {"shown": True, "steps": len(params.get("steps", []))}

    def _beat(self, params: dict[str, Any]) -> dict[str, Any]:
        self.beats.append(params)
        return {"made": True, "said": "Ton beat : drill"}

    def _separate(self, params: dict[str, Any]) -> dict[str, Any]:
        self.separations.append(params)
        return {"started": True, "status": "Séparation : 0 %"}

    def _arrange(self, params: dict[str, Any]) -> dict[str, Any]:
        self.arrangements.append(params)
        return {"arranged": True, "said": ["A, mesures 1 à 8 : Kick, Accords."]}

    def _mix_start(self, params: dict[str, Any]) -> dict[str, Any]:
        self.mixes.append(params)
        return {"started": True, "status": "Mesure du morceau…", "axes": params}

    def _execute(self, params: dict[str, Any]) -> dict[str, Any]:
        time.sleep(self.hold)
        if self.refuse is not None:
            raise RuntimeError(self.refuse)

        self.executed.append(params)
        done: dict[str, Any] = {
            "groupId": "01JBWQ7Z00000000000GR0UP0",
            "commandIds": ["01JBWQ7Z0000000000000CMD01"],
        }
        if self.unplayed:
            done["unplayed"] = self.unplayed
        return done

    def _parameters(self, params: dict[str, Any]) -> dict[str, Any]:
        self.parameters_asked.append(params)
        return {"plugin": "ValhallaVintageVerb", "parameters": [{"id": "0", "name": "Mix"}]}

    def _check(self, params: dict[str, Any]) -> dict[str, Any]:
        self.checked.append(list(params["commands"]))
        return self.check(params["commands"])

    def stop(self) -> None:
        if self._peer is not None:
            self._peer.close()

        self._listener.close()


@pytest.fixture
def daw() -> Any:
    fake = FakeDaw()
    fake.start()
    yield fake
    fake.stop()


def connected(daw: FakeDaw) -> Peer:
    peer = Peer.connect(daw.port)
    threading.Thread(target=peer.serve_forever, daemon=True).start()
    return peer


def tool_turn(*calls: ToolCall, text: str = "") -> Turn:
    return Turn(
        text=text,
        tool_calls=list(calls),
        usage=Usage(input_tokens=1200, output_tokens=80),
        raw_content=[
            {"type": "tool_use", "id": call.call_id, "name": call.name, "input": call.arguments}
            for call in calls
        ],
        stop_reason="tool_use",
    )


def test_a_request_becomes_one_group(daw: FakeDaw) -> None:
    provider = ScriptedProvider(
        [
            tool_turn(
                ToolCall("a", "track.add", {"trackId": "$new:basse", "name": "Basse", "volumeDb": 0.0}),
                ToolCall("b", "plugin.insert", {"trackId": "$new:basse", "plugin": {"id": "$new:vital"}}),
            ),
            Turn(text="Piste Basse ajoutée avec Vital.", usage=Usage(input_tokens=900, output_tokens=30)),
        ]
    )

    answer = Agent(connected(daw), provider).answer("ajoute une piste Basse et mets-y Vital")

    assert not answer.failed
    assert answer.group_id
    assert len(daw.executed) == 1

    sent = daw.executed[0]
    assert sent["label"] == "ajoute une piste Basse et mets-y Vital"
    assert [command["type"] for command in sent["commands"]] == ["track.add", "plugin.insert"]

    # The same $new: name is the same identifier in both commands, or the
    # plugin would land on a track that does not exist.
    first = sent["commands"][0]["payload"]["trackId"]
    second = sent["commands"][1]["payload"]["trackId"]
    assert first == second
    assert len(first) == 26
    assert "$new" not in json.dumps(sent)

    # And the cost of both turns is counted, not just the last one.
    assert answer.usage.input_tokens == 2100
    assert answer.usage.output_tokens == 110


def test_an_answer_to_its_own_question_is_read_with_that_question(daw: FakeDaw) -> None:
    provider = ScriptedProvider(
        [
            Turn(text="Sur quelle piste veux-tu l'ajouter ?"),
            Turn(text="Compresseur posé."),
        ]
    )
    agent = Agent(connected(daw), provider)

    agent.answer("ajoute un compresseur")
    agent.answer("sur les accords")

    first, second = (messages[0]["content"] for messages in provider.messages)
    assert "Échanges précédents" not in first
    assert "Utilisateur : ajoute un compresseur\nToi : Sur quelle piste veux-tu l'ajouter ?" in second
    assert second.endswith("Demande de l'utilisateur : sur les accords")


def test_it_remembers_only_the_last_exchanges_and_cuts_a_long_sentence(daw: FakeDaw) -> None:
    provider = ScriptedProvider(
        [Turn(text=f"Réponse {rank} " + "x" * MEMORY_CHARACTERS) for rank in range(7)]
    )
    agent = Agent(connected(daw), provider)

    for rank in range(7):
        agent.answer(f"demande {rank}")

    last = provider.messages[-1][0]["content"]
    assert "demande 1\n" not in last
    assert last.count("Utilisateur : ") == MEMORY_EXCHANGES
    assert "x" * MEMORY_CHARACTERS not in last


def test_a_breakdown_is_not_remembered_and_a_new_project_starts_empty(daw: FakeDaw) -> None:
    class Down:
        model = "none"
        seen: list[Any] = []

        def __init__(self) -> None:
            self.calls = 0

        def converse(self, system: str, messages: Any, tools: Any, **options: Any) -> Turn:
            del system, tools, options
            self.calls += 1
            self.seen.append(messages[0]["content"])
            if self.calls == 1:
                raise ProviderUnavailable("Le modèle est injoignable.")
            return Turn(text="Fait.")

    provider = Down()
    agent = Agent(connected(daw), provider)

    agent.answer("monte le kick")
    agent.answer("baisse le clap")
    assert "monte le kick" not in provider.seen[1]

    agent.forget()
    agent.answer("quel tempo ?")
    assert "baisse le clap" not in provider.seen[2]


def test_a_question_on_a_gesture_reads_the_gestures_and_changes_nothing(daw: FakeDaw) -> None:
    provider = ScriptedProvider(
        [tool_turn(ToolCall("g", "gestures.read", {})), Turn(text="F3 ouvre le mixer sur son flux.")]
    )

    answer = Agent(connected(daw), provider).answer("que fait cette touche ?")

    assert answer.text == "F3 ouvre le mixer sur son flux."
    assert daw.executed == []
    # What the model reads next is what the DAW answered, not a word of its own.
    assert "F3 : ouvre le mixer sur son flux" in json.dumps(provider.messages[1], ensure_ascii=False)


def test_a_question_on_the_song_reads_it_and_changes_nothing(daw: FakeDaw) -> None:
    provider = ScriptedProvider(
        [tool_turn(ToolCall("s", "song.read", {})), Turn(text="Il manque une basse.")]
    )

    answer = Agent(connected(daw), provider).answer("qu'est-ce que tu entends ?")

    assert answer.text == "Il manque une basse."
    assert daw.executed == []
    assert "Pas de basse." in json.dumps(provider.messages[1], ensure_ascii=False)


def test_song_read_says_an_audio_clip_is_read_by_its_level_only() -> None:
    # A section an audio clip carries alone was said frozen, its content never read.
    from daw_services.copilot import READ_TOOLS

    description = next(tool["description"] for tool in READ_TOOLS if tool["name"] == "song.read")
    assert "jamais ce qu'il contient" in description
    assert "seuls des clips audio jouent" in description
    assert "jamais figée, vide ni sans batterie" in description


def test_a_request_asks_the_provider_to_cache_its_turns(daw: FakeDaw) -> None:
    provider = ScriptedProvider([Turn(text="Rien à faire.")])

    Agent(connected(daw), provider).answer("quel tempo ?")

    assert provider.cached_turns == [True]


def test_a_long_request_with_accents_still_fits_the_label(daw: FakeDaw) -> None:
    """The DAW refused « the group label is too long » after every turn was paid (bench, l01)."""
    provider = ScriptedProvider(
        [
            tool_turn(ToolCall("a", "track.add", {"trackId": "$new:b", "name": "B", "volumeDb": 0.0})),
            Turn(text="Fait."),
        ]
    )
    request = "é" * 119

    Agent(connected(daw), provider).answer(request)

    label = daw.executed[0]["label"]
    assert len(label.encode("utf-8")) <= 120
    assert label == "é" * 60  # cut on a whole letter, never in the middle of one


def test_a_read_is_answered_before_the_commands_are_staged(daw: FakeDaw) -> None:
    provider = ScriptedProvider(
        [
            tool_turn(ToolCall("a", "clip.get_notes", {"clipId": "01JBWQ7Z0000000000000CL1P0"})),
            tool_turn(
                ToolCall(
                    "b",
                    "note.quantize",
                    {
                        "clipId": "01JBWQ7Z0000000000000CL1P0",
                        "noteIds": ["01JBWQ7Z0000000000000N0TE1", "01JBWQ7Z0000000000000N0TE2"],
                        "gridBeats": 0.25,
                    },
                )
            ),
            Turn(text="Notes quantifiées en doubles-croches."),
        ]
    )

    answer = Agent(connected(daw), provider).answer("quantifie les notes du clip en doubles-croches")

    assert not answer.failed
    assert len(daw.executed) == 1
    assert daw.executed[0]["commands"][0]["payload"]["noteIds"] == [
        "01JBWQ7Z0000000000000N0TE1",
        "01JBWQ7Z0000000000000N0TE2",
    ]


def test_levels_are_read_from_the_daw_and_handed_to_the_model(daw: FakeDaw) -> None:
    provider = ScriptedProvider(
        [
            tool_turn(ToolCall("a", "mix.get_levels", {})),
            Turn(text="Le master culmine à -3 dBFS, sans saturation."),
        ]
    )

    answer = Agent(connected(daw), provider).answer("le master sature ?")

    assert not answer.failed
    assert daw.executed == []

    # What the model was handed back is what the DAW measured, not a summary.
    handed = provider.messages[-1][-1]["content"][0]["content"]
    assert '"peakDb":-3.0' in handed
    assert '"strip":"master"' in handed


def test_mixing_the_song_starts_the_mix_and_writes_nothing(daw: FakeDaw) -> None:
    provider = ScriptedProvider(
        [
            tool_turn(ToolCall("a", "mix.start", {"punch": 0.5})),
            Turn(text="Je mesure le morceau ; la proposition s'affiche dans la console."),
        ]
    )

    answer = Agent(connected(daw), provider).answer("mixe le morceau, plus percutant")

    assert not answer.failed
    assert daw.mixes == [{"punch": 0.5}]
    assert daw.executed == []
    handed = provider.messages[-1][-1]["content"][0]["content"]
    assert '"started":true' in handed


def test_arranging_like_the_reference_asks_the_daw_and_writes_nothing_itself(daw: FakeDaw) -> None:
    provider = ScriptedProvider(
        [
            tool_turn(ToolCall("a", "arrangement.reference", {})),
            Turn(text="J'ai posé les patterns sur les sections de la référence ; garde-le ou refuse-le."),
        ]
    )

    answer = Agent(connected(daw), provider).answer("arrange le morceau comme la référence")

    assert not answer.failed
    assert daw.arrangements == [{}]
    assert daw.executed == []


def test_separating_a_clip_asks_the_daw_and_writes_nothing_itself(daw: FakeDaw) -> None:
    provider = ScriptedProvider(
        [
            tool_turn(ToolCall("a", "stems.separate", {"clipId": "01JBWQ7Z0000000000000CLIP1"})),
            Turn(text="Je sépare le clip ; la progression s'affiche dans la toile."),
        ]
    )

    answer = Agent(connected(daw), provider).answer("sépare ce morceau en stems, vite")

    assert not answer.failed
    assert daw.separations == [{"clipId": "01JBWQ7Z0000000000000CLIP1"}]
    assert daw.executed == []
    assert "stems.separate" in [tool["name"] for tool in provider.calls[0]]


def test_a_request_out_of_reach_changes_nothing(daw: FakeDaw) -> None:
    provider = ScriptedProvider([Turn(text="Je ne sais pas faire ça pour l'instant.")])

    answer = Agent(connected(daw), provider).answer("masterise le morceau")

    assert not answer.failed
    assert answer.text == "Je ne sais pas faire ça pour l'instant."
    assert daw.executed == []


def test_a_missing_key_is_said_in_french(daw: FakeDaw) -> None:
    class NoKey:
        model = "none"

        def converse(self, system: str, messages: Any, tools: Any, **options: Any) -> Turn:
            del system, messages, tools, options
            raise ProviderUnavailable("Aucune clé d'API.")

    answer = Agent(connected(daw), NoKey()).answer("monte le volume de la piste 2 de 3 dB")

    assert answer.failed
    assert "clé" in answer.text
    assert daw.executed == []


def test_a_refused_command_is_reported_and_leaves_nothing() -> None:
    refusing = FakeDaw(refuse="la piste n'existe pas")
    refusing.start()
    try:
        provider = ScriptedProvider(
            [
                tool_turn(ToolCall("a", "track.set_volume", {"trackId": "absent", "volumeDb": 0.0})),
                Turn(text="Volume monté."),
            ]
        )

        answer = Agent(connected(refusing), provider).answer("monte le volume de la piste 2 de 3 dB")

        assert answer.failed
        assert "refusé" in answer.text
        assert refusing.executed == []
    finally:
        refusing.stop()


def test_a_dead_daw_is_said_rather_than_raised() -> None:
    dead = FakeDaw()
    dead.start()
    peer = connected(dead)
    dead.stop()
    peer.close()

    answer = Agent(peer, ScriptedProvider([])).answer("monte le volume")

    assert answer.failed
    assert "DAW" in answer.text


def test_new_identifiers_are_minted_once_per_name() -> None:
    minted: dict[str, str] = {}
    payload = {"a": "$new:basse", "b": ["$new:basse", "$new:vital"], "c": "01JBWQ7Z0000000000000TRACK"}

    resolved = resolve_new_ids(payload, minted)

    assert resolved["a"] == resolved["b"][0]
    assert resolved["b"][1] != resolved["a"]
    assert resolved["c"] == "01JBWQ7Z0000000000000TRACK"
    assert all(len(value) == 26 for value in minted.values())


def test_an_answer_carries_its_cost() -> None:
    answer = Answer(text="fait", usage=Usage(input_tokens=10, output_tokens=2))
    assert answer.as_dict()["usage"] == {
        "inputTokens": 10,
        "outputTokens": 2,
        "cacheReadTokens": 0,
        "cacheWriteTokens": 0,
        "cacheWriteHourTokens": 0,
    }


def test_a_peer_reports_a_broken_link_instead_of_hanging() -> None:
    fake = FakeDaw()
    fake.start()
    peer = connected(fake)
    fake.stop()
    peer.close()

    with pytest.raises(RpcError):
        peer.request("state.get", timeout=2.0)


def test_a_command_name_survives_the_vendor_rule() -> None:
    """The API refuses a dot in a tool name; the DAW names every command with one."""
    from daw_services.ia_provider import _original_tool_name, _safe_tool_name

    assert _safe_tool_name("track.set_volume") == "track__set_volume"
    assert _original_tool_name("track__set_volume", {}) == "track.set_volume"

    # And the map wins over the guess, so a name that already held two
    # underscores comes back as it left.
    assert _original_tool_name("odd__name", {"odd__name": "odd__name"}) == "odd__name"


# --- a request that writes music -------------------------------------------------


def checked_daw(check: Any) -> FakeDaw:
    fake = FakeDaw(check=check)
    fake.start()
    return fake


def test_a_call_cut_by_the_length_limit_is_not_staged_and_is_asked_again() -> None:
    daw = checked_daw(lambda _commands: {"ok": True})
    try:
        cut = tool_turn(
            ToolCall("a", "track.add", {"trackId": "$new:keys", "name": "Keys", "volumeDb": 0.0}),
            ToolCall("b", "note.add", {}),
        )
        cut.stop_reason = "max_tokens"
        provider = ScriptedProvider([cut, Turn(text="Piste ajoutée.")])

        answer = Agent(connected(daw), provider).answer("ajoute une piste Keys")

        assert not answer.failed
        assert [command["type"] for command in daw.executed[0]["commands"]] == ["track.add"]
        told = provider.messages[-1][-1]["content"]
        assert told[1]["is_error"] is True
        assert "coupé" in told[1]["content"]
    finally:
        daw.stop()


def test_a_call_the_copy_refuses_is_taken_back_and_corrected_in_the_same_request() -> None:
    def check(commands: list[dict[str, Any]]) -> dict[str, Any]:
        for index, command in enumerate(commands):
            if command["payload"].get("volumeDb", 0.0) > 6.0:
                return {
                    "ok": False,
                    "index": index,
                    "message": "appel 1 (track.set_volume) : volume trop haut",
                }
        return {"ok": True}

    daw = checked_daw(check)
    try:
        provider = ScriptedProvider(
            [
                tool_turn(ToolCall("a", "track.set_volume", {"trackId": "T", "volumeDb": 40.0})),
                tool_turn(ToolCall("b", "track.set_volume", {"trackId": "T", "volumeDb": 6.0})),
                Turn(text="Volume à 6 dB."),
            ]
        )

        answer = Agent(connected(daw), provider).answer("monte la basse à fond")

        assert not answer.failed
        # The refused call went back to the model as its own result...
        first_results = provider.messages[1][-1]["content"]
        assert first_results[0]["is_error"] is True
        assert "volume trop haut" in first_results[0]["content"]
        # ...and only the corrected one was applied.
        assert [command["payload"]["volumeDb"] for command in daw.executed[0]["commands"]] == [6.0]
        # Corrected: nothing is left for the DAW to say as not done.
        assert answer.refused == []
        assert answer.out_of_turns is False
    finally:
        daw.stop()


def _too_loud(commands: list[dict[str, Any]]) -> dict[str, Any]:
    for index, command in enumerate(commands):
        if command["payload"].get("volumeDb", 0.0) > 6.0:
            return {"ok": False, "index": index, "message": "volume trop haut"}
    return {"ok": True}


def test_a_refusal_the_model_does_not_correct_is_handed_to_the_daw() -> None:
    """The model may say it did what the DAW refused."""
    daw = checked_daw(_too_loud)
    try:
        provider = ScriptedProvider(
            [
                tool_turn(ToolCall("a", "track.set_volume", {"trackId": "T", "volumeDb": 40.0})),
                Turn(text="Basse à fond, c'est fait."),
            ]
        )
        answer = Agent(connected(daw), provider).answer("monte la basse à fond")
        assert answer.text == "Basse à fond, c'est fait."
        assert answer.as_dict()["refused"] == ["track.set_volume : volume trop haut"]
        assert answer.as_dict()["outOfTurns"] is False
    finally:
        daw.stop()


def test_the_last_turn_with_a_refusal_pending_is_said() -> None:
    daw = checked_daw(_too_loud)
    try:
        provider = ScriptedProvider(
            [
                tool_turn(ToolCall(f"c{turn}", "track.set_volume", {"trackId": "T", "volumeDb": 40.0}))
                for turn in range(MAX_TURNS)
            ]
        )
        answer = Agent(connected(daw), provider).answer("monte la basse à fond")
        assert answer.out_of_turns is True
        assert answer.refused == ["track.set_volume : volume trop haut"]
    finally:
        daw.stop()


def test_a_turn_cut_while_thinking_is_told_to_act_and_goes_on(daw: FakeDaw) -> None:
    call = ToolCall("c", "track.set_volume", {"trackId": "T", "volumeDb": -3.0})
    provider = ScriptedProvider([Turn(stop_reason="max_tokens"), tool_turn(call), Turn(text="Décalé.")])

    answer = Agent(connected(daw), provider).answer("décale tout")

    assert answer.text == "Décalé."
    assert len(daw.executed) == 1
    # The turn that was cut is not sent back: its thinking has no end.
    assert [message["role"] for message in provider.messages[1]] == ["user", "user"]
    assert provider.messages[1][1]["content"] == CUT_THINKING


def test_a_long_answer_cut_in_its_text_is_not_asked_again(daw: FakeDaw) -> None:
    provider = ScriptedProvider([Turn(text="Le début d'une longue", stop_reason="max_tokens")])

    answer = Agent(connected(daw), provider).answer("explique le mixage")

    assert answer.text == "Le début d'une longue"
    assert len(provider.messages) == 1


def test_a_request_stopped_by_the_turn_limit_says_so_and_keeps_what_it_did(daw: FakeDaw) -> None:
    call = ToolCall("c", "track.set_volume", {"trackId": "T", "volumeDb": -3.0})
    provider = ScriptedProvider([tool_turn(call) for _ in range(MAX_TURNS)])

    answer = Agent(connected(daw), provider).answer("décale tout")

    assert answer.out_of_turns is True
    assert answer.refused == []
    assert len(daw.executed) == 1


def test_a_request_that_ends_on_its_last_turn_is_not_stopped(daw: FakeDaw) -> None:
    call = ToolCall("c", "track.set_volume", {"trackId": "T", "volumeDb": -3.0})
    provider = ScriptedProvider([*[tool_turn(call) for _ in range(MAX_TURNS - 1)], Turn(text="Fini.")])

    answer = Agent(connected(daw), provider).answer("décale tout")

    assert answer.out_of_turns is False
    assert answer.text == "Fini."


def test_the_omnisphere_request_is_one_group_ending_in_one_generation() -> None:
    daw = checked_daw(lambda _commands: {"ok": True})
    try:
        omnisphere = {"format": "VST3", "identifier": "spectrasonics-omnisphere", "name": "Omnisphere"}
        provider = ScriptedProvider(
            [
                tool_turn(ToolCall("a", "plugins.search", {"query": "omnisphere"})),
                tool_turn(
                    ToolCall(
                        "b", "tempo.set_bpm", {"pointId": "01JBWQ7Z0000000000000TEMP0", "beatsPerMinute": 140}
                    ),
                    ToolCall(
                        "c", "track.add", {"trackId": "$new:omni", "name": "Omnisphere", "volumeDb": 0.0}
                    ),
                    ToolCall(
                        "d",
                        "plugin.insert",
                        {
                            "trackId": "$new:omni",
                            "plugin": {"id": "$new:synth", "ref": omnisphere, "bypassed": False},
                        },
                    ),
                    ToolCall(
                        "e",
                        "clip.create_midi",
                        {
                            "trackId": "$new:omni",
                            "clipId": "$new:accords",
                            "startBeats": 0.0,
                            "lengthBeats": 16.0,
                        },
                    ),
                    ToolCall(
                        "f",
                        "pattern.generate",
                        {"clipId": "$new:accords", "role": "chords", "key": {"tonic": "A", "mode": "minor"}},
                    ),
                ),
                Turn(text="Omnisphere chargé, tempo à 140, quatre mesures d'accords en la mineur."),
            ]
        )

        answer = Agent(connected(daw), provider).answer(
            "ouvre un omnisphere et cree des accords triste dans un pattern en 140 bpm"
        )

        assert not answer.failed
        sent = daw.executed[0]["commands"]
        assert [command["type"] for command in sent] == [
            "tempo.set_bpm",
            "track.add",
            "plugin.insert",
            "clip.create_midi",
            "pattern.generate",
        ]
        # The generation writes into the row created two calls before.
        assert sent[4]["payload"]["clipId"] == sent[3]["payload"]["clipId"]
        assert len(sent[4]["payload"]["clipId"]) == 26
        # Every turn with commands was tried on the copy first.
        assert daw.checked
    finally:
        daw.stop()


def test_the_model_is_told_that_a_progression_needs_several_bars() -> None:
    # The generator changes chord once per bar: asked for chords on a pattern of
    # one bar, it gives one chord. The rule that prevents it lives in the prompt,
    # since only the model decides the range it generates on.
    from daw_services.copilot import SYSTEM_PROMPT

    assert "qu'un accord" in SYSTEM_PROMPT
    assert "pattern.set_length" in SYSTEM_PROMPT
    assert "lengthBeats 16" in SYSTEM_PROMPT


def test_a_table_answers_a_request_it_holds_and_nothing_else(daw: FakeDaw, tmp_path) -> None:
    from daw_services.ia_provider import TableProvider

    table = tmp_path / "table.json"
    table.write_text(
        json.dumps(
            {
                "Ajoute une piste de basse.": [
                    {
                        "name": "track.add",
                        "arguments": {"trackId": "$new:basse", "name": "Basse", "volumeDb": 0.0},
                    }
                ]
            }
        ),
        encoding="utf-8",
    )
    agent = Agent(connected(daw), TableProvider(table))
    done = agent.answer("Ajoute une piste de basse.")
    assert not done.failed
    assert [c["type"] for c in daw.executed[-1]["commands"]] == ["track.add"]

    before = len(daw.executed)
    nothing = agent.answer("Supprime tout.")
    assert len(daw.executed) == before
    assert "rien n'est fait" in nothing.text


def test_a_table_can_play_a_silent_model(daw: FakeDaw, tmp_path) -> None:
    from daw_services.ia_provider import TableProvider

    table = tmp_path / "table.json"
    table.write_text(json.dumps({"mixe tout": {"error": "silence"}}), encoding="utf-8")
    before = len(daw.executed)

    done = Agent(connected(daw), TableProvider(table)).answer("mixe tout")

    assert done.failed
    assert "n'a plus rien envoyé" in done.text
    assert len(daw.executed) == before


def test_the_model_sentence_stays_its_own_and_the_daw_says_what_is_not_played() -> None:
    """« mix à 0 » said done, the plugin still at 100 %.

    The model's sentence is not the last word: what the DAW read from the
    plugin once the group was applied is written by the DAW under it,
     not mixed into the model's text.
    """
    daw = FakeDaw(
        unplayed="Attention : ValhallaVintageVerb n'a pas de paramètre « Mix » ; ce réglage n'est pas joué."
    )
    daw.start()
    try:
        provider = ScriptedProvider(
            [
                tool_turn(
                    ToolCall("a", "plugin.set_parameter", {"pluginId": "P", "paramId": "Mix", "value": 0.0})
                ),
                Turn(text="J'ai mis le mix de la réverbe à 0."),
            ]
        )

        answer = Agent(connected(daw), provider).answer("mets le mix de la réverbe à 0")

        assert answer.text == "J'ai mis le mix de la réverbe à 0."
        assert answer.as_dict()["refused"] == []
    finally:
        daw.stop()


def test_the_parameters_of_a_plugin_are_read_from_the_daw(daw: FakeDaw) -> None:
    provider = ScriptedProvider(
        [
            tool_turn(ToolCall("a", "plugin.parameters", {"format": "VST3", "identifier": "VVV"})),
            tool_turn(ToolCall("b", "plugin.set_parameter", {"pluginId": "P", "paramId": "0", "value": 0.0})),
            Turn(text="Mix à 0."),
        ]
    )

    answer = Agent(connected(daw), provider).answer("mets le mix à 0")

    assert daw.parameters_asked == [{"format": "VST3", "identifier": "VVV"}]
    first_results = provider.messages[1][-1]["content"]
    assert '"id":"0"' in first_results[0]["content"]
    assert answer.text == "Mix à 0."


def test_a_daw_that_answers_too_late_is_said_and_told_to_apply_nothing() -> None:
    # The delay raised TimeoutError, which no one
    # caught, and the panel showed an empty failure while the DAW applied the
    # group later. Now a French failure, and the DAW is told to drop it.
    late = FakeDaw(hold=1.0)
    late.start()
    try:
        provider = ScriptedProvider(
            [
                tool_turn(ToolCall("a", "track.set_volume", {"trackId": "x", "volumeDb": -3.0})),
                Turn(text="Volume baissé."),
            ]
        )
        peer = connected(late)
        answer = Agent(peer, provider, execute_timeout=0.3).answer("baisse la basse")

        assert answer.failed
        assert answer.text == "le DAW n'a pas répondu à temps ; regardez l'historique"
        deadline = time.monotonic() + 2.0
        while not late.cancelled and time.monotonic() < deadline:
            time.sleep(0.02)
        assert len(late.cancelled) == 1 and isinstance(late.cancelled[0], int)
    finally:
        late.stop()


def test_a_request_past_its_delay_raises_an_rpc_error(daw: FakeDaw) -> None:
    peer = connected(daw)
    daw.hold = 0.5
    with pytest.raises(RpcError) as raised:
        peer.request("commands.execute", {"commands": []}, timeout=0.1)
    assert raised.value.code == "timeout"


def test_the_first_line_says_the_token_the_daw_gave(monkeypatch: pytest.MonkeyPatch) -> None:
    # The DAW closes a connection whose first
    # line is not this hello, so no other local process can pose as the copilot.
    from daw_services.copilot import run

    monkeypatch.setenv("DAW_IA_COPILOT_JETON", "0123abcd")
    listener = socket.socket()
    listener.bind(("127.0.0.1", 0))
    listener.listen(1)
    port = listener.getsockname()[1]
    threading.Thread(target=run, args=(port, ScriptedProvider([])), daemon=True).start()

    connection, _ = listener.accept()
    connection.settimeout(5.0)
    first = b""
    while b"\n" not in first:
        first += connection.recv(1024)
    connection.close()
    listener.close()

    hello = json.loads(first.split(b"\n", 1)[0])
    assert hello["method"] == "copilot.hello"
    assert hello["params"] == {"token": "0123abcd"}
    assert "id" not in hello


def test_the_key_comes_on_the_socket_and_not_from_the_environment(monkeypatch: pytest.MonkeyPatch) -> None:
    # The DAW keeps the key out of the environment its children
    # inherit, and gives it to the copilot alone, after the hello.
    from daw_services import ia_provider
    from daw_services.copilot import run

    monkeypatch.delenv(ia_provider.API_KEY_VARIABLE, raising=False)
    monkeypatch.setattr(ia_provider, "_given_key", "")
    listener = socket.socket()
    listener.bind(("127.0.0.1", 0))
    listener.listen(1)
    port = listener.getsockname()[1]
    threading.Thread(target=run, args=(port, ScriptedProvider([])), daemon=True).start()

    connection, _ = listener.accept()
    connection.settimeout(5.0)
    first = b""
    while b"\n" not in first:
        first += connection.recv(1024)
    assert ia_provider.api_key() == ""
    connection.sendall(
        (
            json.dumps({"jsonrpc": "2.0", "method": "copilot.key", "params": {"key": "sk-essai"}}) + "\n"
        ).encode()
    )
    deadline = time.monotonic() + 5.0
    while ia_provider.api_key() != "sk-essai" and time.monotonic() < deadline:
        time.sleep(0.01)
    connection.close()
    listener.close()
    assert ia_provider.api_key() == "sk-essai"


def test_show_me_shows_and_never_does_in_the_person_s_place() -> None:
    """Guide.show is offered from the DAW's table; a command staged with it is dropped."""
    guided = FakeDaw(guide=True)
    guided.start()
    try:
        step = {"target": "canvas.line_name", "subject": "Lead", "phrase": "Clique sur le nom « Lead »"}
        provider = ScriptedProvider(
            [
                tool_turn(
                    ToolCall("g", "guide.show", {"steps": [step]}),
                    ToolCall("a", "track.add", {"trackId": "$new:b", "name": "B", "volumeDb": 0.0}),
                ),
                Turn(text="Je te montre."),
            ]
        )

        answer = Agent(connected(guided), provider).answer("montre-moi comment déplier le piano-roll du lead")

        offered = [tool["name"] for tool in provider.calls[0]]
        assert "guide.show" in offered
        guide = next(tool for tool in provider.calls[0] if tool["name"] == "guide.show")
        assert "clic sur le nom d'une ligne d'un seul canal" in guide["description"]
        assert guide["input_schema"]["properties"]["steps"]["items"]["properties"]["target"]["enum"] == [
            "canvas.line_name",
            "transport.play",
        ]
        assert guided.shown == [{"steps": [step]}]
        assert guided.executed == []
        assert answer.text == "Je te montre."
        assert not answer.failed
    finally:
        guided.stop()


def test_a_daw_without_the_guide_offers_no_guide(daw: FakeDaw) -> None:
    provider = ScriptedProvider([Turn(text="Rien.")])

    Agent(connected(daw), provider).answer("montre-moi le tempo")

    assert "guide.show" not in [tool["name"] for tool in provider.calls[0]]


BOUNDED_VOLUME = [
    {
        "name": "track.set_volume",
        "description": "volume",
        "input_schema": {"properties": {"volumeDb": {"type": "number", "minimum": -100.0, "maximum": 6.0}}},
    }
]


def test_a_simple_request_is_done_without_the_model_and_costs_nothing() -> None:
    daw = FakeDaw(tools=BOUNDED_VOLUME, check=lambda _commands: {"ok": True})
    daw.start()
    try:
        provider = ScriptedProvider([Turn(text="jamais lu")])
        agent = Agent(connected(daw), provider)
        answer = agent.answer("monte la basse de 2 dB")

        assert not answer.failed and answer.group_id and answer.simple
        assert provider.calls == []  # not one turn of the model
        assert answer.usage == Usage()
        assert daw.executed == [
            {
                "label": "monte la basse de 2 dB",
                "commands": [
                    {
                        "type": "track.set_volume",
                        "payload": {"trackId": "01JBWQ7Z0000000000000TRACK", "volumeDb": -4.0},
                    }
                ],
            }
        ]
        # The next request hears what was done, as after the model.
        assert "Toi : Basse : de -6 à -4 dB." in agent._recalled()  # noqa: SLF001
    finally:
        daw.stop()


def test_a_simple_request_the_daw_would_refuse_goes_to_the_model() -> None:
    daw = FakeDaw(tools=BOUNDED_VOLUME, check=lambda _commands: {"ok": False, "index": 0, "message": "non"})
    daw.start()
    try:
        provider = ScriptedProvider([Turn(text="Je ne peux pas.")])
        answer = Agent(connected(daw), provider).answer("monte la basse de 2 dB")
        assert answer.text == "Je ne peux pas."
        assert len(provider.calls) == 1 and daw.executed == []
    finally:
        daw.stop()


def test_the_model_reads_how_many_plugins_the_machine_has_not_their_list(daw: FakeDaw) -> None:
    provider = ScriptedProvider([Turn(text="Rien à faire.")])
    Agent(connected(daw), provider).answer("quels plugins j'ai ?")
    sent = provider.messages[0][0]["content"]
    assert '"machinePlugins":{"total":1}' in sent
    assert "Vital" not in sent


def test_a_request_stopped_while_the_model_thinks_applies_nothing(daw: FakeDaw) -> None:
    class Stopping(ScriptedProvider):
        agent: Agent

        def converse(self, *arguments: Any, **options: Any) -> Turn:
            self.agent.stop()  # the person presses « Arrêter » while this turn is written
            return super().converse(*arguments, **options)

    provider = Stopping(
        [tool_turn(ToolCall("a", "track.set_volume", {"trackId": "x", "volumeDb": -3.0})), Turn(text="Fait.")]
    )
    agent = Agent(connected(daw), provider)
    provider.agent = agent
    stopped = agent.answer("baisse tout de 3 dB, puis le reste")

    assert stopped.failed and stopped.text == "Arrêté à ta demande."
    assert daw.executed == []
    assert len(provider.calls) == 1  # no turn after the stop
    assert stopped.usage.input_tokens == 1200  # the turn under way is still counted
    # The next request is not stopped by the one before.
    provider.agent = type("Quiet", (), {"stop": lambda self: None})()  # type: ignore[assignment]
    provider._turns = [Turn(text="Rien à faire.")]  # noqa: SLF001
    assert agent.answer("et maintenant ?").text == "Rien à faire."


def test_what_a_request_cost_is_its_tokens_at_the_models_price() -> None:
    spent = Usage(
        input_tokens=1_000_000, output_tokens=100_000, cache_read_tokens=1_000_000, cache_write_tokens=0
    )
    assert spent.dollars("claude-sonnet-5") == pytest.approx(2.0 + 1.0 + 0.2)
    assert spent.dollars("claude-haiku-5-5") == pytest.approx(0.1 + 0.05 + 0.01)
    assert spent.dollars("table") == 0.0
    # Written to the cache: 1.25 times the input for five minutes, twice for an hour.
    written = Usage(cache_write_tokens=1_000_000, cache_write_hour_tokens=400_000)
    assert written.dollars("claude-sonnet-5") == pytest.approx(0.6 * 2.5 + 0.4 * 4.0)


TWO_PATTERNS = [
    {"patternId": "P1", "placements": [{"placementId": "A"}, {"placementId": "B"}]},
    {"patternId": "P2", "placements": [{"placementId": "C"}]},
]


def test_what_removes_most_of_the_project_waits_for_a_yes(monkeypatch: pytest.MonkeyPatch) -> None:
    monkeypatch.setitem(STATE, "patterns", TWO_PATTERNS)
    daw = FakeDaw(check=lambda _commands: {"ok": True})
    daw.start()
    try:
        removing = tool_turn(
            ToolCall("a", "pattern.remove", {"patternId": "P1"}),
            ToolCall("b", "pattern.remove", {"patternId": "P2"}),
        )
        provider = ScriptedProvider([removing, Turn(text="Tout est retiré."), removing, Turn(text="Retiré.")])
        agent = Agent(connected(daw), provider)

        asked = agent.answer("supprime tout")
        assert "2 patterns sur 2" in asked.text and asked.text.endswith("pour le faire.")
        assert daw.executed == [] and not asked.group_id

        done = agent.answer("oui")
        assert done.group_id and done.simple  # applied without asking the model again
        assert len(provider.calls) == 2
        assert daw.executed[0]["label"] == "supprime tout"
        assert [c["type"] for c in daw.executed[0]["commands"]] == ["pattern.remove", "pattern.remove"]

        # Anything but a yes drops what was held: the model hears the new request.
        agent.answer("supprime tout")
        agent.answer("oui, mais garde la basse")
        assert len(daw.executed) == 1
    finally:
        daw.stop()


def test_removing_a_little_is_done_at_once() -> None:
    from daw_services.copilot import removals

    state = {"tracks": [{}, {}, {}, {}], "patterns": TWO_PATTERNS}
    one_track = [{"type": "track.remove"}]
    two_tracks = [{"type": "track.remove"}, {"type": "track.remove"}]
    three_tracks = [*two_tracks, {"type": "track.remove"}]
    assert removals.too_much(one_track, {"tracks": [{}]}) is None  # one thing is never « much »
    assert removals.too_much(two_tracks, state) is None  # half is not more than half
    assert removals.too_much(three_tracks, state) == (
        "Ça retire 3 pistes sur 4. Je le fais ? Réponds « oui » pour le faire."
    )
    assert removals.too_much([{"type": "placement.remove"}] * 2, state) is not None
    # « Refais la structure » (l04 of the bench): every placement removed, then placed again elsewhere.
    rebuilt = [{"type": "placement.remove"}] * 2 + [{"type": "pattern.place"}] * 2
    assert removals.too_much(rebuilt, state) is None
    assert removals.confirms("Oui, vas-y !") and removals.confirms("ok")
    assert not removals.confirms("oui mais pas la basse")


def test_show_me_goes_to_its_own_model() -> None:
    copilot = ScriptedProvider([], model="copilote")
    showing = ScriptedProvider([], model="montre")
    agent = Agent(None, copilot, showing=showing)  # type: ignore[arg-type]
    for asked in ("Montre-moi comment ouvrir le mixer", "apprends-moi à boucler", "guide moi pour le tempo"):
        assert agent.provider_for(asked) is showing
    for asked in (
        "monte le kick de 3 dB",
        "fais-moi un beat et montre-moi comment tu fais",
        "comment je boucle ?",
    ):
        assert agent.provider_for(asked) is copilot
    assert Agent(None, copilot).provider_for("montre-moi le mixer") is copilot  # type: ignore[arg-type]


def test_show_me_keeps_the_prompt_it_was_judged_with(daw: FakeDaw) -> None:
    from daw_services.copilot import SHOW_PROMPT, SYSTEM_PROMPT

    copilot = ScriptedProvider([Turn(text="Fait.")], model="copilote")
    showing = ScriptedProvider([Turn(text="Regarde.")], model="montre")
    agent = Agent(connected(daw), copilot, showing=showing)
    agent.answer("montre-moi comment ouvrir le mixer")
    agent.answer("comment je boucle ?")
    assert showing.systems == [SHOW_PROMPT] and copilot.systems == [SYSTEM_PROMPT]
    assert "vingt mots" in SYSTEM_PROMPT and "vingt mots" not in SHOW_PROMPT
    assert SYSTEM_PROMPT.startswith(SHOW_PROMPT[: SHOW_PROMPT.rindex("- Termine")])


def test_make_me_a_beat_reads_a_plan_and_gives_it_to_the_daw_never_its_tools(daw: FakeDaw) -> None:
    plan = {
        "family": "drill",
        "bpm": 142,
        "tonic": "C#",
        "mode": "minor",
        "words": ["dark"],
        "form": "courte",
        "lyrics": ["Cold night"],
        "said": "Une drill sombre et courte.",
    }
    provider = ScriptedProvider(
        [Turn(tool_calls=[ToolCall("1", "beat.plan", plan)], stop_reason="tool_use", usage=Usage(30, 20))]
    )
    agent = Agent(connected(daw), provider)

    answer = agent.answer("Fais-moi un beat drill sombre et court")

    assert not answer.failed
    assert answer.text == "Une drill sombre et courte.\nTon beat : drill"  # the DAW has the last word
    assert answer.usage == Usage(30, 20)
    assert len(daw.beats) == 1 and not daw.executed
    sent = daw.beats[0]
    assert (sent["family"], sent["tonic"], sent["form"], sent["sentence"]) == (
        "drill",
        "C#",
        "courte",
        "Fais-moi un beat drill sombre et court",
    )
    # Read as a sentence for the plan alone: no state, no command tools.
    assert provider.messages == [
        [{"role": "user", "content": "Phrase : Fais-moi un beat drill sombre et court"}]
    ]


def test_without_the_model_s_plan_the_daw_reads_the_sentence(daw: FakeDaw) -> None:
    provider = ScriptedProvider([Turn(text="Je ne sais pas.", usage=Usage(30, 20))])
    answer = Agent(connected(daw), provider).answer("Fais-moi un beat drill")
    assert daw.beats == [{"sentence": "Fais-moi un beat drill"}]
    assert (answer.text, answer.failed, answer.usage) == ("Ton beat : drill", False, Usage(30, 20))
