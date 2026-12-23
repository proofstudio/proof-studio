# SPDX-License-Identifier: AGPL-3.0-only
# Copyright (C) 2026 Samy B and contributors

"""IAProvider interface. External API first, local ONNX model later, same contract.

Why an interface before there are two implementations: the copilot must not
learn the shape of one vendor's HTTP body. What it needs is a turn — some text,
some tool calls, and what the turn cost — and that is what a local model will
have to give back too.

The key is read from the environment and never from a file in the repository,
never from a command line argument: arguments are readable by every process on
the machine.
"""

from __future__ import annotations

import http.client
import json
import os
import re
import sys
import time
import urllib.error
import urllib.request
from collections.abc import Sequence
from dataclasses import dataclass, field
from pathlib import Path
from typing import Any, Protocol

from daw_services import tls
from daw_services.langue import tr

API_KEY_VARIABLE = "DAW_IA_ANTHROPIC_API_KEY"

# The key the DAW gave this process on its socket:
# the DAW keeps it out of the environment its other children inherit.
# The variable stays for a copilot started by hand.
_given_key = ""


def give_key(key: str) -> None:
    global _given_key
    _given_key = key.strip()


def api_key() -> str:
    return _given_key or os.environ.get(API_KEY_VARIABLE, "").strip()


# The copilot's model.
DEFAULT_MODEL = "claude-sonnet-5-5"

# Dollars per million tokens: read, written, read from the cache, written to the cache (5 minutes). The
# official page, read; what the person is shown it spent.
PRICES: dict[str, tuple[float, float, float, float]] = {
    "claude-sonnet-5": (2.0, 10.0, 0.20, 2.50),
    "claude-sonnet-5-5": (2.0, 10.0, 0.10, 2.50),
    "claude-haiku-5-5": (0.10, 0.50, 0.01, 0.125),
    "claude-opus-5-5": (4.0, 20.0, 0.20, 5.00),
}

# Room for one answer. A request that writes music used to run out of it at
# 2048: forty note.add calls, the last one cut in the middle of its arguments.
MAX_TOKENS = 8192
DEFAULT_ENDPOINT = "https://api.anthropic.com/v1/messages"
# How long the model may say nothing before the request is given up. Measured on the real model
# (a tool call of 12 000 tokens in one key): nothing comes but a ping every 30 s, then
# the whole call at once. 20 s, tried first for « the network gone is said in 20 s », would have cut every
# mix by the model and every long request; 45 s leaves a ping late by half its period.
SILENCE_SECONDS = 45.0
# Too many requests: asked again once, after the wait the server names, when it is no longer than this.
RETRY_SECONDS_MOST = 30.0
ANTHROPIC_VERSION = "2023-06-01"

# The API refuses a tool name that is not ^[a-zA-Z0-9_-]{1,128}$, and every
# command of the DAW is named with a dot: "track.add". The dot is the DAW's
# name and it stays the DAW's name — renaming the commands to please one
# vendor would put that vendor's rule in the domain. So the dot is swapped for
# a colon-free separator on the way out and swapped back on the way in, here,
# in the one place that knows which vendor is being talked to.
TOOL_NAME_SEPARATOR = "__"


def _safe_tool_name(name: str) -> str:
    return name.replace(".", TOOL_NAME_SEPARATOR)


def _original_tool_name(name: str, known: dict[str, str]) -> str:
    return known.get(name, name.replace(TOOL_NAME_SEPARATOR, "."))


class ProviderUnavailable(Exception):
    """No key, no network, or a model that refused. Said in French to the user."""


@dataclass(frozen=True)
class ToolCall:
    """One tool the model asked for."""

    call_id: str
    name: str
    arguments: dict[str, Any]


@dataclass(frozen=True)
class Usage:
    """What a request cost, in tokens. Summed per request, logged, and shown.

    Counted here, where the answer arrives, and nowhere else.
    """

    input_tokens: int = 0
    output_tokens: int = 0
    cache_read_tokens: int = 0

    # Writing to the cache is billed above the plain input rate, so it is
    # counted apart. A cost that only showed the reads would flatter itself.
    cache_write_tokens: int = 0

    # Of those, the ones kept an hour: billed twice the plain input, not 1.25 times.
    cache_write_hour_tokens: int = 0

    def plus(self, other: Usage) -> Usage:
        return Usage(
            self.input_tokens + other.input_tokens,
            self.output_tokens + other.output_tokens,
            self.cache_read_tokens + other.cache_read_tokens,
            self.cache_write_tokens + other.cache_write_tokens,
            self.cache_write_hour_tokens + other.cache_write_hour_tokens,
        )

    def as_dict(self) -> dict[str, int]:
        return {
            "inputTokens": self.input_tokens,
            "outputTokens": self.output_tokens,
            "cacheReadTokens": self.cache_read_tokens,
            "cacheWriteTokens": self.cache_write_tokens,
            "cacheWriteHourTokens": self.cache_write_hour_tokens,
        }

    def dollars(self, model: str) -> float:
        """What these tokens cost on `model`; 0 for a model without a price (a table, a local one)."""
        read, written, cached, caching = PRICES.get(model, (0.0, 0.0, 0.0, 0.0))
        return (
            self.input_tokens * read
            + self.output_tokens * written
            + self.cache_read_tokens * cached
            + (self.cache_write_tokens - self.cache_write_hour_tokens) * caching
            + self.cache_write_hour_tokens * read * 2
        ) / 1e6


@dataclass
class Turn:
    """What the model answered: text, tools it wants, and the cost."""

    text: str = ""
    tool_calls: list[ToolCall] = field(default_factory=list)
    usage: Usage = field(default_factory=Usage)
    stop_reason: str = "end_turn"

    # The assistant message as the provider wants it back on the next turn.
    raw_content: list[dict[str, Any]] = field(default_factory=list)


class IAProvider(Protocol):
    """What the copilot needs of a model, and nothing else."""

    @property
    def model(self) -> str: ...

    def converse(
        self,
        system: str,
        messages: Sequence[dict[str, Any]],
        tools: Sequence[dict[str, Any]],
        *,
        max_tokens: int = ...,
        effort: str | None = ...,
        cache_turns: bool = ...,
    ) -> Turn: ...


class AnthropicProvider:
    """Claude through the Messages API.

    Native tool use with several calls in one turn, which is the shape of a
    request that becomes one history entry; French without conditioning; and a
    `usage` block on every answer, so the cost is measured instead of guessed.
    """

    # The answer comes as a stream: the timeout is how
    # long the model may stay silent, not how long it may write. A mixing
    # request writing forty calls takes more than a minute, and the answer used
    # to come whole under a 60 s read timeout: « The read operation timed out ».
    def __init__(
        self, model: str = DEFAULT_MODEL, endpoint: str = DEFAULT_ENDPOINT, timeout: float = SILENCE_SECONDS
    ) -> None:
        self._model = model
        self._endpoint = endpoint
        self._timeout = timeout

    @property
    def model(self) -> str:
        return self._model

    def converse(
        self,
        system: str,
        messages: Sequence[dict[str, Any]],
        tools: Sequence[dict[str, Any]],
        *,
        max_tokens: int = MAX_TOKENS,
        effort: str | None = None,
        cache_turns: bool = False,
    ) -> Turn:
        """One turn. `effort` sets output_config.effort; None leaves the model's default.

        `cache_turns` is for what goes on for several turns: each one re-sends all the others said. A
        question asked once leaves it off, a cache written and never read costing 25 % more.
        """
        key = api_key()
        if not key:
            raise ProviderUnavailable(
                tr(
                    "Aucune clé d'API : Fichier > Clé d'API... dans Proof Studio. Tout le reste marche sans.",
                    "No API key: File > API key... in Proof Studio. Everything else works without it.",
                )
            )

        sent_tools = []
        known: dict[str, str] = {}
        for tool in tools:
            renamed = dict(tool)
            original = str(renamed.get("name", ""))
            renamed["name"] = _safe_tool_name(original)
            known[renamed["name"]] = original
            sent_tools.append(renamed)

        # The tools come before the system prompt: a marker at its end caches
        # both, from one request to the next. A conversation keeps them an hour:
        # a person asks again after ten minutes, past the five of the
        # default, and the 25 000 tokens were written again at every return.
        prefix: dict[str, str] = {"type": "ephemeral"}
        if cache_turns:
            prefix["ttl"] = "1h"
        request_body: dict[str, Any] = {
            "model": self._model,
            "max_tokens": max_tokens,
            "system": [{"type": "text", "text": system, "cache_control": prefix}],
            "messages": list(messages),
            "tools": sent_tools,
            "stream": True,
        }
        # The API moves its own marker to the last block, turn after turn: the
        # project state, sent once per request, was 72 % of the bill re-sent
        # at every turn of it.
        if cache_turns:
            request_body["cache_control"] = {"type": "ephemeral"}
        if effort is not None:
            request_body["output_config"] = {"effort": effort}

        body = json.dumps(request_body, ensure_ascii=False).encode("utf-8")

        request = urllib.request.Request(  # noqa: S310 - the endpoint is ours, and it is https
            self._endpoint,
            data=body,
            headers={
                "content-type": "application/json",
                "x-api-key": key,
                "anthropic-version": ANTHROPIC_VERSION,
            },
            method="POST",
        )

        # What reaches the screen is French and says what to do; the vendor's
        # own words, in English, go to the log.
        try:
            try:
                with urllib.request.urlopen(request, timeout=self._timeout, context=tls.context()) as answer:  # noqa: S310
                    return _turn_from(_read_stream(answer), known)
            except urllib.error.HTTPError as busy:
                # A busy minute, not the month's cap: one more try, after the wait the server names.
                detail = busy.read().decode("utf-8", errors="replace")
                wait = _retry_after(busy.headers.get("retry-after"))
                if busy.code != 429 or wait is None or _capped(busy.code, detail):
                    print(f"copilot: HTTP {busy.code}: {detail[:400]}", file=sys.stderr, flush=True)
                    raise ProviderUnavailable(_refused(busy.code, detail)) from busy
                print(f"copilot: HTTP 429, asked again in {wait} s", file=sys.stderr, flush=True)
                time.sleep(wait)
            with urllib.request.urlopen(request, timeout=self._timeout, context=tls.context()) as answer:  # noqa: S310
                return _turn_from(_read_stream(answer), known)
        except urllib.error.HTTPError as failure:
            detail = failure.read().decode("utf-8", errors="replace")
            print(f"copilot: HTTP {failure.code}: {detail[:400]}", file=sys.stderr, flush=True)
            raise ProviderUnavailable(_refused(failure.code, detail)) from failure
        except TimeoutError as failure:
            raise ProviderUnavailable(_silent(self._timeout)) from failure
        except urllib.error.URLError as failure:
            print(f"copilot: {failure}", file=sys.stderr, flush=True)
            if isinstance(failure.reason, TimeoutError):
                raise ProviderUnavailable(_silent(self._timeout)) from failure
            raise ProviderUnavailable(
                tr(
                    "Le modèle est injoignable : vérifie la connexion à internet, puis réessaie.",
                    "The model cannot be reached: check the internet connection, then try again.",
                )
            ) from failure
        except (OSError, http.client.HTTPException) as failure:
            print(f"copilot: {failure!r}", file=sys.stderr, flush=True)
            raise ProviderUnavailable(
                tr(
                    "La réponse du modèle a été coupée en route : réessaie.",
                    "The model's answer was cut on the way: try again.",
                )
            ) from failure
        except json.JSONDecodeError as failure:
            unreadable = tr(
                "Le modèle a répondu quelque chose d'illisible : réessaie.",
                "The model answered something unreadable: try again.",
            )
            raise ProviderUnavailable(unreadable) from failure


def _silent(seconds: float) -> str:
    return tr(
        f"Le modèle n'a plus rien envoyé pendant {round(seconds)} s : la demande est arrêtée. "
        "Réessaie ; si cela se répète, vérifie la connexion à internet.",
        f"The model has sent nothing for {round(seconds)} s: the request is stopped. "
        "Try again; if it happens again, check the internet connection.",
    )


_MONTHS = (
    "janvier",
    "février",
    "mars",
    "avril",
    "mai",
    "juin",
    "juillet",
    "août",
    "septembre",
    "octobre",
    "novembre",
    "décembre",
)
_ENGLISH_MONTHS = (
    "January",
    "February",
    "March",
    "April",
    "May",
    "June",
    "July",
    "August",
    "September",
    "October",
    "November",
    "December",
)


def _local_works() -> str:
    return tr(
        "Tout le reste de Proof Studio marche sans elle.", "Everything else in Proof Studio works without it."
    )


def _retry_after(header: str | None) -> float | None:
    """The wait a 429 names, in seconds; None when it names none or one too long to sit through."""
    try:
        seconds = float(header or "")
    except ValueError:
        return None
    return seconds if 0.0 <= seconds <= RETRY_SECONDS_MOST else None


def _capped(code: int, detail: str) -> bool:
    """The key's spend limit of the month, which no retry gets past.

    A limit set in the Console answers 400, « You have reached your specified [workspace] API usage
    limits » ; the organization's own cap answers 429 with enforced_spend_limit_reached.
    """
    return code in (400, 429) and (
        "enforced_spend_limit_reached" in detail or "You have reached your" in detail
    )


def _back_on(detail: str) -> str:
    """« », from « regain access on 2026-12-01 » ; the first of next month otherwise."""
    found = re.search(r"regain access on (\d{4})-(\d{2})-(\d{2})", detail)
    if found is None or not 1 <= int(found.group(2)) <= 12:
        return tr("le 1er du mois prochain", "on the 1st of next month")
    day, month = int(found.group(3)), int(found.group(2)) - 1
    return tr(f"le {'1er' if day == 1 else day} {_MONTHS[month]}", f"on {_ENGLISH_MONTHS[month]} {day}")


def _refused(code: int, detail: str = "") -> str:
    if _capped(code, detail):
        back = _back_on(detail)
        capped = tr(
            f"Ta clé a atteint son plafond du mois : le copilote revient {back}. ",
            f"Your key has reached its limit for the month: the copilot is back {back}. ",
        )
        return capped + _local_works()
    # Credits run out: a 400, « Your credit balance is too low to access the Anthropic API »
    # (seen); 402 is the billing error of the errors page.
    if code == 402 or (code == 400 and "credit balance is too low" in detail):
        return (
            tr(
                "Le compte de cette clé n'a plus de crédit : le copilote attend. ",
                "The account of this key has no credit left: the copilot is waiting. ",
            )
            + _local_works()
        )
    if code in (401, 403):
        return tr(
            "La clé d'API est refusée : Fichier > Clé d'API... pour en donner une autre.",
            "The API key is refused: File > API key... to give another one.",
        )
    if code == 429:
        return tr(
            "Trop de demandes au modèle avec cette clé : réessaie dans une minute.",
            "Too many requests to the model with this key: try again in a minute.",
        )
    if code >= 500:
        return tr(
            "Le modèle est surchargé ou indisponible pour l'instant : réessaie dans un moment.",
            "The model is overloaded or unavailable right now: try again in a moment.",
        )
    return tr(
        f"Le modèle a refusé la demande (erreur {code}) : réessaie ; le détail est dans le journal.",
        f"The model refused the request (error {code}): try again; the details are in the log.",
    )


def _count(usage: dict[str, Any], given: Any) -> None:
    """The counts an event gives; a null one (the API may send it) counts nothing."""
    usage.update({key: value for key, value in (given or {}).items() if value is not None})


def _read_stream(answer: Any) -> dict[str, Any]:
    """The Messages API's events, one `data:` line each, put back into one message.

    Text and tool arguments arrive in pieces; the usage in message_start, the
    output tokens in message_delta. Arguments cut by the length limit are kept
    as far as they parse, else empty: the agent drops a cut call anyway.
    """
    blocks: dict[int, dict[str, Any]] = {}
    arguments: dict[int, str] = {}
    usage: dict[str, Any] = {}
    stop_reason = "end_turn"
    whole = False

    def close(index: int) -> None:
        try:
            blocks[index]["input"] = json.loads(arguments.pop(index) or "{}")
        except json.JSONDecodeError:
            blocks[index]["input"] = {}

    for raw in answer:
        line = raw.decode("utf-8").strip()
        if not line.startswith("data:"):
            continue
        event = json.loads(line[len("data:") :])
        kind = event.get("type")
        index = int(event.get("index", 0))

        if kind == "message_start":
            _count(usage, (event.get("message") or {}).get("usage"))
        elif kind == "content_block_start":
            blocks[index] = dict(event.get("content_block") or {})
            if blocks[index].get("type") == "tool_use":
                arguments[index] = ""
        elif kind == "content_block_delta":
            block = blocks.setdefault(index, {})
            delta = event.get("delta") or {}
            if delta.get("type") == "text_delta":
                block["text"] = block.get("text", "") + delta.get("text", "")
            elif delta.get("type") == "input_json_delta":
                arguments[index] = arguments.get(index, "") + delta.get("partial_json", "")
            elif delta.get("type") == "thinking_delta":
                block["thinking"] = block.get("thinking", "") + delta.get("thinking", "")
            elif delta.get("type") == "signature_delta":
                block["signature"] = block.get("signature", "") + delta.get("signature", "")
        elif kind == "content_block_stop" and index in arguments:
            close(index)
        elif kind == "message_delta":
            stop_reason = (event.get("delta") or {}).get("stop_reason") or stop_reason
            _count(usage, event.get("usage"))
        elif kind == "message_stop":
            whole = True
        elif kind == "error":
            error = event.get("error") or {}
            print(f"copilot: stream error: {error}", file=sys.stderr, flush=True)
            codes = {"overloaded_error": 529, "rate_limit_error": 429, "api_error": 500}
            if error.get("type") in codes:
                raise ProviderUnavailable(_refused(codes[error["type"]]))
            raise ProviderUnavailable(
                tr(
                    "Le modèle s'est arrêté au milieu de sa réponse : réessaie.",
                    "The model stopped in the middle of its answer: try again.",
                )
            )

    # A connection closed cleanly before message_stop (a proxy, an antivirus)
    # is a cut answer, never a whole one.
    if not whole:
        raise ProviderUnavailable(
            tr(
                "La réponse du modèle a été coupée en route : réessaie.",
                "The model's answer was cut on the way: try again.",
            )
        )
    for index in list(arguments):
        close(index)

    return {"content": [blocks[i] for i in sorted(blocks)], "stop_reason": stop_reason, "usage": usage}


def _turn_from(payload: dict[str, Any], known: dict[str, str] | None = None) -> Turn:
    turn = Turn(stop_reason=payload.get("stop_reason", "end_turn"))

    for block in payload.get("content", []):
        if not isinstance(block, dict):
            continue

        turn.raw_content.append(block)

        if block.get("type") == "text":
            turn.text += block.get("text", "")
        elif block.get("type") == "tool_use":
            turn.tool_calls.append(
                ToolCall(
                    call_id=str(block.get("id", "")),
                    name=_original_tool_name(str(block.get("name", "")), known or {}),
                    arguments=dict(block.get("input") or {}),
                )
            )

    usage = payload.get("usage") or {}
    turn.usage = Usage(
        input_tokens=int(usage.get("input_tokens", 0)),
        output_tokens=int(usage.get("output_tokens", 0)),
        cache_read_tokens=int(usage.get("cache_read_input_tokens", 0)),
        cache_write_tokens=int(usage.get("cache_creation_input_tokens", 0)),
        cache_write_hour_tokens=int((usage.get("cache_creation") or {}).get("ephemeral_1h_input_tokens", 0)),
    )

    return turn


class TableProvider:
    """Answers a request from a table written by a check, no model.

    The table, a JSON file read again at each request (the check writes it
    once the project's identifiers are known):
        {"<request>": [{"name": "<command type>", "arguments": {...}}, ...]}
    or, to give the sentence that follows the commands (a model
    announcing what it did not ask for),
        {"<request>": {"text": "<sentence>", "commands": [...]}}
    An entry may also say `"delay": <seconds>` (the answer takes that long) or
    `"error": "silence" | "surcharge"` (the provider's own French failure), for
    the checks of a slow or silent model.
    A request found: its commands, then « C'est fait. » or its sentence. Not found: nothing
    done, said. What --verify-voix runs against, to prove that a phrase said
    and the same phrase typed make the same project; never a model's answer.
    """

    def __init__(self, table: Path, model: str = "table") -> None:
        self._table = table
        self._model = model

    @property
    def model(self) -> str:
        return self._model

    def converse(
        self,
        system: str,
        messages: Sequence[dict[str, Any]],
        tools: Sequence[dict[str, Any]],
        *,
        max_tokens: int = MAX_TOKENS,
        effort: str | None = None,
        cache_turns: bool = False,
    ) -> Turn:
        del system, tools, max_tokens, effort, cache_turns
        first = messages[0].get("content", "") if messages else ""
        request = str(first).rsplit("Demande de l'utilisateur : ", 1)[-1].strip()
        try:
            table = json.loads(self._table.read_text(encoding="utf-8"))
        except (OSError, ValueError):
            table = {}
        entry = table.get(request)
        commands = entry.get("commands") if isinstance(entry, dict) else entry
        if isinstance(entry, dict) and len(messages) == 1:
            time.sleep(float(entry.get("delay", 0.0)))
            failures = {"silence": _silent(SILENCE_SECONDS), "surcharge": _refused(529)}
            if entry.get("error") in failures:
                raise ProviderUnavailable(failures[entry["error"]])
        if len(messages) > 1:
            return Turn(
                text=str(entry.get("text", "C'est fait.")) if isinstance(entry, dict) else "C'est fait."
            )
        if not commands:
            if isinstance(entry, dict) and "text" in entry:
                return Turn(text=str(entry["text"]))
            return Turn(text=f"Pas de réponse écrite pour « {request} » : rien n'est fait.")
        calls = [
            ToolCall(f"t{rank}", c["name"], dict(c.get("arguments", {}))) for rank, c in enumerate(commands)
        ]
        return Turn(
            tool_calls=calls,
            raw_content=[
                {"type": "tool_use", "id": c.call_id, "name": c.name, "input": c.arguments} for c in calls
            ],
            stop_reason="tool_use",
        )


class ScriptedProvider:
    """A provider that answers from a list. What the tests run against.

    The pipe is tested with this one; the proof of the week is done against the
    real model, on the real binary, and looked at. A test that questions the
    state proves nothing about what moved on screen.
    """

    def __init__(self, turns: Sequence[Turn], model: str = "scripted") -> None:
        self._turns = list(turns)
        self._model = model
        self.calls: list[list[dict[str, Any]]] = []
        # What each turn was shown: a test checks what a read handed back.
        self.messages: list[list[dict[str, Any]]] = []
        self.options: list[dict[str, Any]] = []
        self.cached_turns: list[bool] = []
        self.systems: list[str] = []

    @property
    def model(self) -> str:
        return self._model

    def converse(
        self,
        system: str,
        messages: Sequence[dict[str, Any]],
        tools: Sequence[dict[str, Any]],
        *,
        max_tokens: int = MAX_TOKENS,
        effort: str | None = None,
        cache_turns: bool = False,
    ) -> Turn:
        self.systems.append(system)
        self.options.append({"max_tokens": max_tokens, "effort": effort})
        self.cached_turns.append(cache_turns)
        self.calls.append([dict(tool) for tool in tools])
        self.messages.append(list(messages))

        if not self._turns:
            return Turn(text="Je n'ai rien de plus à dire.")

        return self._turns.pop(0)
