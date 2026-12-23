# SPDX-License-Identifier: AGPL-3.0-only
# Copyright (C) 2026 Samy B and contributors

"""A fake RunPod endpoint for « Générer » on a rented GPU, on 127.0.0.1 only: what Proof's
SoundService asks (/run, /status, /cancel, /health of RunPod's serverless API v2), answered by the fake model
(fake.py), for the CI and the verifications. It never reaches the Internet.

    python -m daw_services.sons.faux_point [--mode ok] [--reveil 2] [--delai 0.1] [--cle faux]

Its first line on stdout is the port it listens on. `--mode`: `ok` renders; `cle` refuses every key (401);
`sans-carte` keeps each job in the queue and no worker ever starts; `muet` takes each job and never finishes
it. `--reveil`: the seconds the first job waits in the queue, a worker initializing, as a cold start. GET
/faux/compte says what came: the jobs' inputs, as received, and the cancels. POST /faux/mode {"mode": ...}
changes the mode for the jobs that come next (one process for a whole verification).
"""

from __future__ import annotations

import argparse
import base64
import json
import sys
import threading
import time
import uuid
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

from daw_services.sons import float_wav
from daw_services.sons.fake import FakeModel

RECIPE = {"model": "fake", "code": "faux-point-1"}
MODES = ("ok", "cle", "sans-carte", "muet")


class Endpoint:
    def __init__(self, mode: str, wake: float, delay: float, key: str):
        self.mode, self.wake, self.key = mode, wake, key
        self.model = FakeModel(delay)
        self.lock = threading.Lock()
        self.jobs: dict[str, dict] = {}
        self.inputs: list[object] = []
        self.cancels: list[str] = []
        self.awake_at: float | None = None  # when the worker is up; None before the first job

    def run(self, body: dict) -> dict:
        ident = uuid.uuid4().hex
        with self.lock:
            self.inputs.append(body.get("input"))
            if self.awake_at is None:
                self.awake_at = time.monotonic() + self.wake
            self.jobs[ident] = {"id": ident, "status": "IN_PROGRESS" if self.mode == "muet" else "IN_QUEUE"}
        if self.mode == "ok":
            threading.Thread(target=self._work, args=(ident, body.get("input") or {}), daemon=True).start()
        return {"id": ident, "status": "IN_QUEUE"}

    def _work(self, ident: str, job: dict) -> None:
        while time.monotonic() < (self.awake_at or 0.0):
            time.sleep(0.05)
        with self.lock:
            if self.jobs[ident]["status"] == "CANCELLED":
                return
            self.jobs[ident]["status"] = "IN_PROGRESS"
        sounds = []
        for sound in job.get("sons", []):
            started = time.perf_counter()
            samples = self.model.render(
                str(sound["phrase"]), int(sound["secondes"]), int(sound["graine"]), lambda: False
            )
            sounds.append(
                {
                    "wav": base64.b64encode(float_wav(samples, self.model.sample_rate)).decode(),
                    "rendu": round(time.perf_counter() - started, 3),
                }
            )
        with self.lock:
            if self.jobs[ident]["status"] != "CANCELLED":
                self.jobs[ident] = {
                    "id": ident,
                    "status": "COMPLETED",
                    "output": {"sons": sounds, "recette": RECIPE, "gpu": "faux"},
                }

    def status(self, ident: str) -> dict | None:
        with self.lock:
            return dict(self.jobs[ident]) if ident in self.jobs else None

    def cancel(self, ident: str) -> dict:
        with self.lock:
            self.cancels.append(ident)
            if ident in self.jobs:
                self.jobs[ident]["status"] = "CANCELLED"
        return {"id": ident, "status": "CANCELLED"}

    def health(self) -> dict:
        with self.lock:
            busy = sum(job["status"] in ("IN_QUEUE", "IN_PROGRESS") for job in self.jobs.values())
            waking = self.awake_at is not None and time.monotonic() < self.awake_at
        workers = {"idle": 0, "initializing": 0, "ready": 0, "running": 0, "throttled": 0, "unhealthy": 0}
        if self.mode != "sans-carte" and self.awake_at is not None:
            workers["initializing" if waking else "running" if busy else "idle"] = 1
        return {"jobs": {"inQueue": busy}, "workers": workers}


def handler_for(endpoint: Endpoint) -> type[BaseHTTPRequestHandler]:
    class Handler(BaseHTTPRequestHandler):
        def log_message(self, *_args) -> None:  # stdout is the port, stderr stays quiet
            pass

        def _answer(self, status: int, body: dict) -> None:
            data = json.dumps(body).encode()
            self.send_response(status)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(data)))
            self.end_headers()
            self.wfile.write(data)

        def _route(self, method: str) -> None:
            parts = [p for p in self.path.split("/") if p]
            if parts == ["faux", "compte"]:
                with endpoint.lock:
                    return self._answer(200, {"inputs": endpoint.inputs, "cancels": endpoint.cancels})
            if method == "POST" and parts == ["faux", "mode"]:
                try:
                    mode = json.loads(self.sent or b"{}").get("mode")
                except ValueError:
                    mode = None
                if mode not in MODES:
                    return self._answer(400, {"error": "mode"})
                with endpoint.lock:
                    endpoint.mode = mode
                return self._answer(200, {"mode": mode})
            if endpoint.mode == "cle" or self.headers.get("Authorization") != f"Bearer {endpoint.key}":
                return self._answer(401, {"error": "Unauthorized"})
            if len(parts) < 3 or parts[0] != "v2":
                return self._answer(404, {"error": "not found"})
            action, rest = parts[2], parts[3:]
            if method == "POST" and action == "run":
                try:
                    body = json.loads(self.sent or b"{}")
                except ValueError:
                    return self._answer(400, {"error": "bad json"})
                return self._answer(200, endpoint.run(body))
            if method == "GET" and action == "status" and rest:
                found = endpoint.status(rest[0])
                return self._answer(200, found) if found else self._answer(404, {"error": "no job"})
            if method == "POST" and action == "cancel" and rest:
                return self._answer(200, endpoint.cancel(rest[0]))
            if method == "GET" and action == "health":
                return self._answer(200, endpoint.health())
            return self._answer(404, {"error": "not found"})

        def do_GET(self) -> None:  # noqa: N802
            self._route("GET")

        def do_POST(self) -> None:  # noqa: N802
            # Read whole, whatever the answer: closed with bytes unread, Windows resets the connection.
            self.sent = self.rfile.read(int(self.headers.get("Content-Length") or 0))
            self._route("POST")

    return Handler


def serve(mode: str = "ok", wake: float = 0.0, delay: float = 0.0, key: str = "faux") -> ThreadingHTTPServer:
    """Listening on 127.0.0.1, a free port (server.server_port); serve_forever() left to the caller."""
    return ThreadingHTTPServer(("127.0.0.1", 0), handler_for(Endpoint(mode, wake, delay, key)))


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(prog="daw-services faux-point", description=__doc__.split("\n\n")[0])
    parser.add_argument("--mode", choices=MODES, default="ok")
    parser.add_argument("--reveil", type=float, default=0.0)
    parser.add_argument("--delai", type=float, default=0.0)
    parser.add_argument("--cle", default="faux")
    arguments = parser.parse_args(argv)
    server = serve(arguments.mode, arguments.reveil, arguments.delai, arguments.cle)
    print(server.server_port, flush=True)
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        pass
    return 0


if __name__ == "__main__":
    sys.exit(main())
