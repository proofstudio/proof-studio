# SPDX-License-Identifier: AGPL-3.0-only
# Copyright (C) 2026 Samy B and contributors

"""The MCP server: Claude's tools on a fake Proof door, and the protocol around them."""

from __future__ import annotations

import io
import json
import re
import socket
import threading
import time
from pathlib import Path
from typing import Any

import pytest

from daw_services import mcp
from daw_services.mcp import INSTRUCTIONS, NOT_OPEN, UNKNOWN_CLIENT, Door, client_name, handle, serve
from daw_services.rpc import Peer

STATE = {
    "tracks": [{"trackId": "T1", "name": "Kick"}, {"trackId": "T2", "name": "Basse"}, {"trackId": "T3"}],
    "patterns": [],
    "audioClips": [],
    "machinePlugins": {"total": 2, "list": [{"name": "Vital"}, {"name": "Serum"}]},
}


class FakeProof:
    """Proof's MCP door: the token first, then the bridge's methods."""

    def __init__(self, token: str = "abc123", refuse: str = "") -> None:
        self.token = token
        self.refuse = refuse
        self.hellos: list[str] = []
        self.greetings: list[dict[str, Any]] = []
        self.asked: list[tuple[str, dict[str, Any]]] = []
        self.script: dict[str, list[Any]] = {}
        self.executed: list[dict[str, Any]] = []
        self.checked: list[list[dict[str, Any]]] = []
        self.searched: list[dict[str, Any]] = []
        self.folders: list[dict[str, Any]] = []
        self.nothing_applied = False
        self._listener = socket.socket()
        self._listener.bind(("127.0.0.1", 0))
        self._listener.listen(1)
        self.port = self._listener.getsockname()[1]
        self._peer: Peer | None = None
        threading.Thread(target=self._serve, daemon=True).start()

    def _serve(self) -> None:
        try:
            connection, _ = self._listener.accept()
        except OSError:
            return  # stopped before any tool asked
        self._peer = Peer(
            connection,
            {
                "mcp.hello": self._hello,
                "state.get": lambda _params: STATE,
                "tools.list": lambda _params: [
                    {"name": "track.add", "description": "piste", "input_schema": {}}
                ],
                "commands.check": self._check,
                "commands.execute": self._execute,
                "samples.search": self._search,
                "samples.folders": lambda _params: {"dossiers": [], "mesure": "prête"},
                "samples.add_folder": self._add_folder,
                "mix.measure": lambda params: self._scripted("mix.measure", params),
                "mix.propose": lambda params: self._scripted("mix.propose", params),
                "mix.progress": lambda params: self._scripted("mix.progress", params),
                "beat.make": lambda params: self._scripted("beat.make", params),
                "guide.show": lambda params: self._scripted("guide.show", params),
            },
        )
        self._peer.serve_forever()

    def _hello(self, params: dict[str, Any]) -> None:
        self.hellos.append(params.get("token", ""))
        self.greetings.append(params)

    def _scripted(self, method: str, params: dict[str, Any]) -> Any:
        """The next answer written for `method` by the test, and what was asked kept."""
        self.asked.append((method, params))
        return self.script[method].pop(0)

    def _check(self, params: dict[str, Any]) -> dict[str, Any]:
        self.checked.append(params["commands"])
        if self.refuse:
            return {"ok": False, "index": 0, "message": self.refuse}
        return {"ok": True, "steps": len(params["commands"]), "written": []}

    def _execute(self, params: dict[str, Any]) -> dict[str, Any]:
        self.executed.append(params)
        if self.nothing_applied:
            return {"said": "Rien n'a été changé dans le projet.\n« 808 » accordé : déjà en do♯."}
        return {"groupId": "G1", "commandIds": ["C1"], "said": "Fait : piste ajoutée."}

    def _search(self, params: dict[str, Any]) -> dict[str, Any]:
        self.searched.append(params)
        return {"sons": [{"sample": "C:\\sons\\kick.wav", "role": "kick"}], "trouves": 1}

    def _add_folder(self, params: dict[str, Any]) -> dict[str, Any]:
        self.folders.append(params)
        return {"ajoute": True}

    def file(self, folder: Path) -> Path:
        told = folder / "mcp.json"
        told.write_text(json.dumps({"port": self.port, "token": self.token, "pid": 1}), encoding="utf-8")
        return told

    def stop(self) -> None:
        if self._peer is not None:
            self._peer.close()
        self._listener.close()


@pytest.fixture
def proof(tmp_path: Path) -> Any:
    fake = FakeProof()
    door = Door(fake.file(tmp_path))
    yield fake, door
    door.close()
    fake.stop()


def tool(door: Door, name: str, arguments: dict[str, Any] | None = None) -> tuple[Any, bool]:
    answered = handle(
        door,
        {
            "jsonrpc": "2.0",
            "id": 7,
            "method": "tools/call",
            "params": {"name": name, "arguments": arguments or {}},
        },
    )
    assert answered is not None
    result = answered["result"]
    text = result["content"][0]["text"]
    try:
        return json.loads(text), result["isError"]
    except json.JSONDecodeError:
        return text, result["isError"]


def test_the_table_of_commands_is_told_in_lines_a_client_can_read(proof: Any) -> None:
    """As schemas it was put in a file the AI of the terminal may not open."""
    new = "Identifiant du canal à créer." + mcp.REPEATED[1]
    known = "Identifiant de la piste." + mcp.REPEATED[0]
    schema = {
        "type": "object",
        "properties": {
            "volumeDb": {"type": "number", "minimum": -100.0, "maximum": 6.0, "description": "En décibels."},
            "trackId": {"type": "string", "pattern": "^\\$new:x$", "description": new},
            "role": {"type": "string", "enum": ["kick", None]},
            "notes": {
                "type": "array",
                "items": {"type": "array", "items": {"type": "number"}, "minItems": 4, "maxItems": 4},
            },
            "output": {"type": "string", "pattern": "^\\$new:x$", "description": known},
        },
        "required": ["trackId", "volumeDb"],
    }
    told = mcp.table_told([{"name": "track.add", "description": "Ajoute un canal.", "input_schema": schema}])
    assert told.splitlines()[-1] == (
        "track.add {trackId: $new, volumeDb: nombre -100..6 (En décibels.), role?: kick|null, "
        "notes?: [[nombre x4]], output?: id} : Ajoute un canal."
    )
    _, door = proof
    read, failed = tool(door, "commandes")
    assert not failed
    assert read.splitlines()[-1] == "track.add valeur : piste"


def test_the_words_the_table_leaves_out_are_those_of_the_schemas() -> None:
    source = (Path(__file__).parents[2] / "core/domain/src/copilot/Tools.cpp").read_text(encoding="utf-8")
    whole = re.sub(r'"\s*"', "", source)
    for sentence in mcp.REPEATED:
        assert sentence in whole


def test_what_the_size_of_the_project_decides_is_announced_as_long() -> None:
    listed = handle(Door(Path("nowhere.json")), {"jsonrpc": "2.0", "id": 1, "method": "tools/list"})
    assert listed is not None
    long = {one["name"] for one in listed["result"]["tools"] if "_meta" in one}
    assert long == set(mcp.READS)


def test_initialize_lists_the_tools_and_gives_the_rules() -> None:
    door = Door(Path("nowhere.json"))
    started = handle(
        door, {"jsonrpc": "2.0", "id": 1, "method": "initialize", "params": {"protocolVersion": "2025-03-26"}}
    )
    assert started is not None
    assert started["result"]["protocolVersion"] == "2025-03-26"
    assert "appliquer" in started["result"]["instructions"]
    listed = handle(door, {"jsonrpc": "2.0", "id": 2, "method": "tools/list"})
    assert listed is not None
    names = {listed_tool["name"] for listed_tool in listed["result"]["tools"]}
    assert {"lire_projet", "commandes", "essayer", "appliquer", "gestes"} <= names
    # The Claude apps refuse a tool name with a dot.
    assert all("." not in name for name in names)
    assert handle(door, {"jsonrpc": "2.0", "method": "notifications/initialized"}) is None


def test_the_group_carries_the_client_s_name(proof: Any) -> None:
    fake, door = proof
    handle(
        door,
        {
            "jsonrpc": "2.0",
            "id": 1,
            "method": "initialize",
            "params": {"clientInfo": {"name": "codex-mcp-client"}},
        },
    )
    tool(door, "appliquer", {"demande": "une basse", "commandes": [{"type": "track.add", "payload": {}}]})
    assert fake.executed[0]["label"] == "Codex : une basse"
    assert client_name({"name": "claude-code"}) == "Claude"
    assert client_name({"name": "Antigravity"}) == "Antigravity"
    assert client_name({"name": "<script>"}) == UNKNOWN_CLIENT
    assert client_name(None) == UNKNOWN_CLIENT


def test_the_rules_are_a_tool_for_clients_that_drop_instructions() -> None:
    said, failed = tool(Door(Path("nowhere.json")), "consignes")
    assert not failed and said == INSTRUCTIONS


def test_proof_closed_is_said_and_changes_nothing() -> None:
    said, failed = tool(Door(Path("nowhere.json")), "lire_projet")
    assert failed and said == NOT_OPEN


def test_the_door_is_greeted_with_the_token_and_the_state_has_no_plugin_list(proof: Any) -> None:
    fake, door = proof
    state, failed = tool(door, "lire_projet")
    assert not failed
    assert fake.hellos == ["abc123"]
    assert state["machinePlugins"] == {"total": 2}


def test_apply_is_one_group_with_minted_ids_and_claude_s_label(proof: Any) -> None:
    fake, door = proof
    said, failed = tool(
        door,
        "appliquer",
        {
            "demande": "ajoute une basse",
            "commandes": [
                {"type": "track.add", "payload": {"trackId": "$new:basse", "name": "Basse"}},
                {"type": "track.set_volume", "payload": {"trackId": "$new:basse", "volumeDb": -6}},
            ],
        },
    )
    assert not failed
    assert len(fake.executed) == 1
    executed = fake.executed[0]
    assert executed["label"] == UNKNOWN_CLIENT + " : ajoute une basse"
    minted = said["identifiants"]["basse"]
    assert [step["payload"]["trackId"] for step in executed["commands"]] == [minted, minted]
    assert "confirm" not in executed
    assert said["fait"] == "Fait : piste ajoutée."


def test_a_refused_list_applies_nothing(tmp_path: Path) -> None:
    fake = FakeProof(refuse="appel 1 (track.add) : nom vide")
    door = Door(fake.file(tmp_path))
    try:
        said, failed = tool(
            door, "appliquer", {"demande": "x", "commandes": [{"type": "track.add", "payload": {}}]}
        )
        assert failed and "nom vide" in said and "rien n'est appliqué" in said
        assert fake.executed == []
        tried, failed = tool(door, "essayer", {"commandes": [{"type": "track.add", "payload": {}}]})
        assert not failed and tried["ok"] is False
    finally:
        door.close()
        fake.stop()


def test_what_removes_much_is_asked_in_proof(proof: Any) -> None:
    fake, door = proof
    tool(
        door,
        "appliquer",
        {
            "demande": "supprime tout",
            "commandes": [
                {"type": "track.remove", "payload": {"trackId": track}} for track in ("T1", "T2", "T3")
            ],
        },
    )
    asked = fake.executed[0]["confirm"]
    assert asked.startswith("Ça retire 3 pistes sur 3") and "oui" not in asked


def test_the_sounds_are_searched_with_the_query_and_its_limit(proof: Any) -> None:
    fake, door = proof
    found, failed = tool(door, "chercher_sons", {"query": "kick sombre", "limit": 5})
    assert not failed and found["sons"][0]["role"] == "kick"
    assert fake.searched == [{"query": "kick sombre", "limit": 5}]


def test_a_folder_is_asked_in_proof_with_the_client_s_name(proof: Any) -> None:
    fake, door = proof
    door.client = "Claude"
    added, failed = tool(door, "ajouter_dossier_de_sons", {"dossier": "D:\\mes sons"})
    assert not failed and added["ajoute"]
    assert fake.folders == [{"folder": "D:\\mes sons", "who": "Claude"}]
    _said, failed = tool(door, "ajouter_dossier_de_sons", {"dossier": "  "})
    assert failed and len(fake.folders) == 1


def test_a_request_that_changes_nothing_offers_no_undo(proof: Any) -> None:
    fake, door = proof
    fake.nothing_applied = True
    said, failed = tool(
        door,
        "appliquer",
        {"demande": "accorde la 808", "commandes": [{"type": "sample.tune", "payload": {"trackId": "T1"}}]},
    )
    assert not failed and said["fait"].startswith("Rien n'a été changé")
    assert "annuler" not in said and "groupId" not in said


def test_the_rules_give_the_route_of_a_whole_prod() -> None:
    route = ("chercher_sons", "sampler.add", "sample.tune", "drums.style", "notes.write", "notes.humanize")
    for step in route:
        assert step in INSTRUCTIONS


def test_proof_knows_the_client_as_soon_as_it_starts(tmp_path: Path) -> None:
    """Before any tool, with the mark of the terminal that started it: Proof reads no terminal."""
    fake = FakeProof()
    door = Door(fake.file(tmp_path), terminal="t-42")
    try:
        started = {"clientInfo": {"name": "claude-code"}}
        handle(door, {"jsonrpc": "2.0", "id": 1, "method": "initialize", "params": started})
        deadline = time.monotonic() + 5
        while not fake.greetings and time.monotonic() < deadline:
            time.sleep(0.01)
        assert fake.greetings == [{"token": "abc123", "client": "Claude", "terminal": "t-42"}]
    finally:
        door.close()
        fake.stop()


@pytest.fixture
def quick(monkeypatch: pytest.MonkeyPatch) -> None:
    monkeypatch.setattr(mcp, "MIX_POLL", 0.0)


def test_the_mix_is_measured_then_its_numbers_and_rules_are_given(proof: Any, quick: None) -> None:
    fake, door = proof
    fake.script = {
        "mix.measure": [{"ready": False}, {"ready": True, "brief": {"tracks": []}}],
        "mix.progress": [{"busy": True}, {"busy": False, "failed": False}],
    }
    said, failed = tool(door, "mesurer_le_mix", {"punch": 0.5})
    assert not failed and said["mesures"] == {"tracks": []}
    assert "proposer_un_mix" in said["regles"] and "mix.propose" not in said["regles"]
    assert fake.asked[0] == ("mix.measure", {"punch": 0.5})


def test_a_measure_cancelled_by_the_person_is_not_started_again(proof: Any, quick: None) -> None:
    fake, door = proof
    fake.script = {
        "mix.measure": [{"ready": False}],
        "mix.progress": [{"busy": False, "failed": True, "status": "Mixage annulé : rien n'est écrit."}],
    }
    said, failed = tool(door, "mesurer_le_mix")
    assert failed and "annulé" in said


def test_a_measure_that_never_comes_is_not_waited_for_ever(proof: Any, monkeypatch: Any) -> None:
    """Not ready, and nothing under way: the tool ends within its wait, and says to ask again."""
    fake, door = proof
    monkeypatch.setattr(mcp, "MIX_POLL", 0.01)
    monkeypatch.setattr(mcp, "MIX_WAIT", 0.2)
    fake.script = {
        "mix.measure": [{"ready": False, "status": "Mesure"}] * 1000,
        "mix.progress": [{"busy": False, "failed": False}] * 1000,
    }
    said, failed = tool(door, "mesurer_le_mix")
    assert not failed and "rappelle mesurer_le_mix" in said["suite"]


def test_a_long_measure_answers_before_the_client_gives_up(proof: Any, monkeypatch: Any) -> None:
    fake, door = proof
    monkeypatch.setattr(mcp, "MIX_POLL", 0.01)
    monkeypatch.setattr(mcp, "MIX_WAIT", 0.1)
    fake.script = {"mix.measure": [{"ready": False}], "mix.progress": [{"busy": True}] * 1000}
    said, failed = tool(door, "mesurer_le_mix")
    assert not failed and "en_cours" in said


def test_a_client_started_elsewhere_waits_for_its_first_tool(proof: Any) -> None:
    fake, door = proof
    handle(door, {"jsonrpc": "2.0", "id": 1, "method": "initialize", "params": {}})
    time.sleep(0.05)
    assert fake.greetings == []


def test_past_eighteen_strips_the_rules_mix(proof: Any, quick: None) -> None:
    fake, door = proof
    fake.script = {
        "mix.measure": [{"ready": True, "byRules": True, "says": "24 tranches"}],
        "mix.progress": [{"busy": False, "failed": False}],
    }
    said, failed = tool(door, "mesurer_le_mix")
    assert not failed and said["fait_par_les_regles"] == "24 tranches" and "mesures" not in said


def test_a_refused_setting_comes_back_and_the_corrected_mix_is_tried(proof: Any, quick: None) -> None:
    fake, door = proof
    door.client = "Codex"
    refused = {"accepted": False, "refusals": [{"change": 0, "why": "hors bornes"}]}
    fake.script = {
        "mix.propose": [refused, {"accepted": True, "refusals": []}],
        "mix.progress": [{"busy": False, "failed": False, "ready": True, "status": "Proposition prête"}],
    }
    changes = [{"trackId": "T1", "kind": "volume", "value": 40, "sentence": "x", "evidence": []}]
    said, failed = tool(door, "proposer_un_mix", {"changes": changes})
    assert failed and "réglage 0 : hors bornes" in said
    said, failed = tool(door, "proposer_un_mix", {"changes": changes})
    assert not failed and said["propose"] == "Proposition prête"
    assert fake.asked[0] == ("mix.propose", {"who": "Codex", "changes": changes})


def test_a_beat_s_plan_is_bounded_before_proof_writes_it(proof: Any) -> None:
    fake, door = proof
    fake.script = {"beat.make": [{"made": True, "said": "Un trap."}, {"made": False, "said": "Pas vide."}]}
    said, failed = tool(door, "faire_un_beat", {"family": "trap", "bpm": 400, "tonic": "A", "mode": "minor"})
    assert not failed and "400" in said["pas_suivi"][0]
    assert fake.asked[0][1]["bpm"] == 180
    said, failed = tool(door, "faire_un_beat", {"family": "trap"})
    assert failed and said == "Pas vide."


def test_showing_hands_the_steps_over_as_they_are(proof: Any) -> None:
    fake, door = proof
    fake.script = {"guide.show": [{"shown": 1}]}
    steps = {"steps": [{"target": "play", "phrase": "Lance la lecture."}]}
    said, failed = tool(door, "montrer", steps)
    assert not failed and said == {"shown": 1} and fake.asked == [("guide.show", steps)]


def test_the_protocol_runs_on_lines(proof: Any) -> None:
    _fake, door = proof
    given = io.StringIO(
        json.dumps({"jsonrpc": "2.0", "id": 1, "method": "ping"})
        + "\n\nnot json\n"
        + json.dumps({"jsonrpc": "2.0", "id": 2, "method": "nope"})
        + "\n"
    )
    told = io.BytesIO()
    serve(door, given, told)
    lines = [json.loads(line) for line in told.getvalue().decode("utf-8").splitlines()]
    assert lines[0] == {"jsonrpc": "2.0", "id": 1, "result": {}}
    assert lines[1]["error"]["code"] == -32601
