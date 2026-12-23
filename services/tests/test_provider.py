# SPDX-License-Identifier: AGPL-3.0-only
# Copyright (C) 2026 Samy B and contributors

"""The provider against a local server that speaks like the Messages API, slowly.

The copilot used to wait for the whole answer under a 60 s read timeout: a long
mixing request came back « The read operation timed out », in English. These
tests run the real `AnthropicProvider` against a server on this machine, with a
silence measured in tenths of a second instead of a minute.
"""

from __future__ import annotations

import json
import threading
import time
from collections.abc import Iterator
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

import pytest

from daw_services import ia_provider
from daw_services.ia_provider import AnthropicProvider, ProviderUnavailable

SILENCE = 0.5
# What a test that is not about silence allows: under the load of a build, a local server could take more
# than SILENCE to answer at all, and four tests fell.
LOADED = 10.0


def _text(text: str) -> dict:
    return {"type": "content_block_delta", "index": 0, "delta": {"type": "text_delta", "text": text}}


def _events(gap: float) -> list[tuple[float, dict]]:
    """An answer of one sentence and one call, its arguments cut in three."""
    arguments = json.dumps({"trackId": "t1", "gainDb": -3.5})
    pieces = [arguments[:7], arguments[7:20], arguments[20:]]
    usage = {
        "input_tokens": 120,
        "cache_read_input_tokens": 80,
        "cache_creation_input_tokens": 30,
        "cache_creation": {"ephemeral_5m_input_tokens": 10, "ephemeral_1h_input_tokens": 20},
    }
    return [
        (0.0, {"type": "message_start", "message": {"usage": usage}}),
        (gap, {"type": "content_block_start", "index": 0, "content_block": {"type": "text", "text": ""}}),
        (gap, _text("Je baisse ")),
        (gap, _text("la batterie.")),
        (0.0, {"type": "content_block_stop", "index": 0}),
        (gap, {"type": "ping"}),
        (
            gap,
            {
                "type": "content_block_start",
                "index": 1,
                "content_block": {"type": "tool_use", "id": "c1", "name": "track__set_volume", "input": {}},
            },
        ),
        *[
            (
                gap,
                {
                    "type": "content_block_delta",
                    "index": 1,
                    "delta": {"type": "input_json_delta", "partial_json": p},
                },
            )
            for p in pieces
        ],
        (0.0, {"type": "content_block_stop", "index": 1}),
        (
            0.0,
            {"type": "message_delta", "delta": {"stop_reason": "tool_use"}, "usage": {"output_tokens": 42}},
        ),
        (0.0, {"type": "message_stop"}),
    ]


class _Server:
    """One answer per test: `status`, then `events` written with their delays."""

    def __init__(self) -> None:
        self.status = 200
        self.events: list[tuple[float, dict]] = []
        self.silence_before = 0.0
        self.bodies: list[dict] = []
        # What a refusal carries: its body, its headers; and the statuses of the requests
        # to come, one each, before `status` answers the rest.
        self.error_body = b'{"type":"error","error":{"type":"overloaded_error","message":"Overloaded"}}'
        self.error_headers: dict[str, str] = {}
        self.statuses: list[int] = []
        outer = self

        class Handler(BaseHTTPRequestHandler):
            def do_POST(self) -> None:  # noqa: N802 - the name http.server calls
                outer.bodies.append(json.loads(self.rfile.read(int(self.headers.get("content-length", 0)))))
                status = outer.statuses.pop(0) if outer.statuses else outer.status
                if status != 200:
                    body = outer.error_body
                    self.send_response(status)
                    for name, value in outer.error_headers.items():
                        self.send_header(name, value)
                    self.send_header("content-length", str(len(body)))
                    self.end_headers()
                    self.wfile.write(body)
                    return
                self.send_response(200)
                self.send_header("content-type", "text/event-stream")
                self.end_headers()
                self.wfile.flush()
                time.sleep(outer.silence_before)
                try:
                    for delay, event in outer.events:
                        time.sleep(delay)
                        self.wfile.write(f"event: {event['type']}\ndata: {json.dumps(event)}\n\n".encode())
                        self.wfile.flush()
                except OSError:
                    pass  # the client gave up: what the silence test wants

            def log_message(self, *args: object) -> None:
                del args

        self._http = ThreadingHTTPServer(("127.0.0.1", 0), Handler)
        self._http.daemon_threads = True
        threading.Thread(target=self._http.serve_forever, daemon=True).start()
        self.endpoint = f"http://127.0.0.1:{self._http.server_address[1]}/v1/messages"

    def close(self) -> None:
        self._http.shutdown()
        self._http.server_close()


@pytest.fixture
def server(monkeypatch: pytest.MonkeyPatch) -> Iterator[_Server]:
    monkeypatch.setattr(ia_provider, "_given_key", "sk-essai")
    running = _Server()
    yield running
    running.close()


def _ask(server: _Server, timeout: float = LOADED) -> ia_provider.Turn:
    provider = AnthropicProvider(endpoint=server.endpoint, timeout=timeout)
    tools = [{"name": "track.set_volume", "input_schema": {"type": "object"}}]
    return provider.converse("système", [{"role": "user", "content": "mixe"}], tools)


def test_an_answer_longer_than_the_silence_allowed_arrives_whole(server: _Server) -> None:
    server.events = _events(gap=SILENCE * 0.4)

    started = time.monotonic()
    turn = _ask(server, timeout=SILENCE)

    assert time.monotonic() - started > SILENCE * 2, "the answer must take longer than one silence"
    assert turn.text == "Je baisse la batterie."
    assert turn.stop_reason == "tool_use"
    assert [(c.call_id, c.name, c.arguments) for c in turn.tool_calls] == [
        ("c1", "track.set_volume", {"trackId": "t1", "gainDb": -3.5})
    ]
    assert turn.raw_content[1]["input"] == {"trackId": "t1", "gainDb": -3.5}
    assert (turn.usage.input_tokens, turn.usage.output_tokens, turn.usage.cache_read_tokens) == (120, 42, 80)
    assert (turn.usage.cache_write_tokens, turn.usage.cache_write_hour_tokens) == (30, 20)


def test_the_prompt_is_cached_with_the_tools_and_the_turns_only_when_asked(server: _Server) -> None:
    server.events = _events(gap=0.0)
    provider = AnthropicProvider(endpoint=server.endpoint, timeout=LOADED)
    messages = [{"role": "user", "content": "mixe"}]
    tools = [{"name": "track.set_volume", "input_schema": {"type": "object"}}]

    provider.converse("système", messages, tools)
    provider.converse("système", messages, tools, cache_turns=True)

    once, turns = server.bodies
    assert once["system"] == [{"type": "text", "text": "système", "cache_control": {"type": "ephemeral"}}]
    # A conversation keeps the tools and the prompt an hour, the turns five minutes (longer first).
    assert turns["system"] == [
        {"type": "text", "text": "système", "cache_control": {"type": "ephemeral", "ttl": "1h"}}
    ]
    assert "cache_control" not in once
    assert turns["cache_control"] == {"type": "ephemeral"}
    assert messages == [{"role": "user", "content": "mixe"}]


def test_a_silent_model_is_said_in_french_with_what_to_do(server: _Server) -> None:
    server.events = _events(gap=0.0)
    server.silence_before = SILENCE * 3

    with pytest.raises(ProviderUnavailable) as raised:
        _ask(server, timeout=SILENCE)

    said = str(raised.value)
    assert "n'a plus rien envoyé" in said and "Réessaie" in said
    assert "timed out" not in said and "read operation" not in said


@pytest.mark.parametrize(
    ("status", "wanted"),
    [(529, "surchargé"), (500, "surchargé"), (429, "dans une minute"), (401, "Clé d'API")],
)
def test_a_refusal_is_said_in_french_without_the_vendor_words(
    server: _Server, status: int, wanted: str
) -> None:
    server.status = status

    with pytest.raises(ProviderUnavailable) as raised:
        _ask(server)

    said = str(raised.value)
    assert wanted in said
    assert "Overloaded" not in said and "overloaded_error" not in said


def _error(kind: str, message: str, code: str | None = None) -> bytes:
    error: dict = {"type": kind, "message": message}
    if code is not None:
        error["details"] = {"error_code": code}
    return json.dumps({"type": "error", "error": error}).encode()


@pytest.mark.parametrize(
    ("status", "body"),
    [
        # A limit set on the key's workspace in the Console: a 400 (the errors page of the API).
        (
            400,
            _error(
                "invalid_request_error",
                "You have reached your specified workspace API usage limits. "
                "You will regain access on 2026-12-01 at 00:00 UTC.",
            ),
        ),
        # The limit set on the whole organization in the Console, as the real API answered it.
        (
            400,
            _error(
                "invalid_request_error",
                "You have reached your specified API usage limits. "
                "You will regain access on 2026-12-01 at 00:00 UTC.",
            ),
        ),
        # The organization's own monthly cap: a 429 that no retry gets past.
        (
            429,
            _error(
                "rate_limit_error",
                "You have reached your API usage limits: your organization has crossed its monthly API "
                "usage threshold. You will regain access on 2026-12-01 at 00:00 UTC.",
                "enforced_spend_limit_reached",
            ),
        ),
    ],
)
def test_the_month_cap_reached_is_said_with_its_date_and_what_still_works(
    server: _Server, status: int, body: bytes
) -> None:
    server.status = status
    server.error_body = body
    # A cap is not a busy minute: even told to wait, it is not asked twice.
    server.error_headers = {"retry-after": "1"}

    with pytest.raises(ProviderUnavailable) as raised:
        _ask(server)

    said = str(raised.value)
    assert "plafond du mois" in said and "1er décembre" in said and "marche sans" in said
    assert "usage limits" not in said
    assert len(server.bodies) == 1


def test_a_billing_refusal_is_not_taken_for_a_bad_key(server: _Server) -> None:
    server.status = 402
    server.error_body = _error("billing_error", "There's an issue with your billing.")

    with pytest.raises(ProviderUnavailable) as raised:
        _ask(server)

    assert "crédit" in str(raised.value) and "marche sans" in str(raised.value)


def test_credits_run_out_are_said_as_credits_not_as_a_400(server: _Server) -> None:
    # What the real API answered, the organization's credits spent.
    server.status = 400
    server.error_body = _error(
        "invalid_request_error",
        "Your credit balance is too low to access the Anthropic API. "
        "Please go to Plans & Billing to upgrade or purchase credits.",
    )

    with pytest.raises(ProviderUnavailable) as raised:
        _ask(server)

    said = str(raised.value)
    assert "plus de crédit" in said and "marche sans" in said
    assert "erreur 400" not in said and "credit balance" not in said
    assert len(server.bodies) == 1


def test_too_many_requests_is_asked_again_once_after_the_wait_the_server_names(server: _Server) -> None:
    server.events = _events(gap=0.0)
    server.statuses = [429]
    server.error_headers = {"retry-after": "1"}

    started = time.monotonic()
    turn = _ask(server)

    assert turn.text
    assert len(server.bodies) == 2
    assert time.monotonic() - started >= 1.0


def test_too_many_requests_twice_is_said(server: _Server) -> None:
    server.status = 429
    server.error_headers = {"retry-after": "1"}

    with pytest.raises(ProviderUnavailable) as raised:
        _ask(server)

    assert "dans une minute" in str(raised.value)
    assert len(server.bodies) == 2


def test_a_long_wait_named_by_the_server_is_not_waited(server: _Server) -> None:
    server.status = 429
    server.error_headers = {"retry-after": "120"}

    with pytest.raises(ProviderUnavailable):
        _ask(server)

    assert len(server.bodies) == 1


def test_the_silence_allowed_is_longer_than_the_pings_of_a_long_tool_call_and_under_a_minute() -> None:
    # The API sends a ping every 30 s while it writes a long tool call, and nothing else (measured).
    assert 30.0 < ia_provider.SILENCE_SECONDS <= 45.0


def test_a_call_cut_in_its_arguments_keeps_empty_arguments(server: _Server) -> None:
    events = _events(gap=0.0)
    pieces = [
        i for i, (_, e) in enumerate(events) if (e.get("delta") or {}).get("type") == "input_json_delta"
    ]
    server.events = [event for i, event in enumerate(events) if i != pieces[-1]]

    turn = _ask(server)

    assert [c.arguments for c in turn.tool_calls] == [{}]


def test_a_stream_closed_before_its_end_is_a_cut_answer_never_a_whole_one(server: _Server) -> None:
    server.events = [event for event in _events(gap=0.0) if event[1]["type"] != "message_stop"][:-2]

    with pytest.raises(ProviderUnavailable) as raised:
        _ask(server)

    assert "coupée en route" in str(raised.value)


def test_a_null_count_counts_nothing(server: _Server) -> None:
    server.events = [
        (
            0.0,
            {
                "type": "message_start",
                "message": {"usage": {"input_tokens": 9, "cache_creation_input_tokens": None}},
            },
        ),
        *_events(gap=0.0)[1:],
    ]

    turn = _ask(server)

    assert turn.tool_calls
