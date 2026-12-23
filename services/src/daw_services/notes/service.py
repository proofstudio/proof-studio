# SPDX-License-Identifier: AGPL-3.0-only
# Copyright (C) 2026 Samy B and contributors

"""`daw-services notes`: a model of notes, kept loaded while Proof lives.

Proof starts it when a model is chosen (`--notes-model`, or the machine's
`notes.model`) and ends it when it quits. One JSON object per line, both ways:

  in   {"id": 0, "method": "load"}
  out  {"id": 0, "event": "loaded", "model": "amt-small", "seconds": 1.9}

  in   {"id": 7, "method": "suite", "request": <SuiteRequest::toValue()>}
  out  {"id": 7, "event": "notes", "seconds": 0.8,
        "notes": [{"pitch", "velocity", "startBeats", "lengthBeats"}]}

  out  {"id": n, "event": "error", "code": "absent" | "failed", "message": "<French>"}

The request, never the project; the API key is never given to this process.
Proof listens on 127.0.0.1 and passes its port (`--port`); without it, stdin
and stdout (the tests).
"""

from __future__ import annotations

import json
import sys
import time
from pathlib import Path
from typing import IO

from daw_services import notes
from daw_services.langue import tr


def _say(out: IO[str], event: dict) -> None:
    out.write(json.dumps(event, ensure_ascii=False) + "\n")
    out.flush()


def run(
    name: str,
    models: Path | None,
    delay: float,
    stdin: IO[str] = sys.stdin,
    stdout: IO[str] = sys.stdout,
) -> int:
    model = None
    loaded = 0.0
    for line in stdin:
        if not line.strip():
            continue
        ident = None
        try:
            request = json.loads(line)
            ident = request.get("id")
            if model is None:
                started = time.perf_counter()
                model = notes.load(name, models, delay)
                if model is None:
                    absent = tr(
                        f"Les poids de {name} ne sont pas sur la machine.",
                        f"The weights of {name} are not on this machine.",
                    )
                    _say(stdout, {"id": ident, "event": "error", "code": "absent", "message": absent})
                    continue
                loaded = round(time.perf_counter() - started, 2)
            if request.get("method") == "load":
                _say(stdout, {"id": ident, "event": "loaded", "model": model.name, "seconds": loaded})
            elif request.get("method") == "suite":
                started = time.perf_counter()
                answer = model.suite(request["request"])
                seconds = round(time.perf_counter() - started, 3)
                _say(stdout, {"id": ident, "event": "notes", "notes": answer, "seconds": seconds})
            else:
                _say(
                    stdout,
                    {
                        "id": ident,
                        "event": "error",
                        "code": "failed",
                        "message": tr("requête inconnue", "unknown request"),
                    },
                )
        except Exception as failure:  # one sentence for Proof; the trace on stderr, for a run by hand
            _say(stdout, {"id": ident, "event": "error", "code": "failed",
                          "message": tr(f"La suite a échoué : {failure}",
                                        f"The next bars failed: {failure}")})  # fmt: skip
            print(repr(failure), file=sys.stderr, flush=True)
    return 0


def serve(port: int, name: str, models: Path | None, delay: float) -> int:
    """Connects to Proof and answers on the socket until Proof closes it."""
    import socket

    with socket.create_connection(("127.0.0.1", port), timeout=10) as link:
        link.settimeout(None)
        reader = link.makefile("r", encoding="utf-8", newline="\n")
        writer = link.makefile("w", encoding="utf-8", newline="\n")
        return run(name, models, delay, reader, writer)
