# SPDX-License-Identifier: AGPL-3.0-only
# Copyright (C) 2026 Samy B and contributors

"""`daw-services sons`: one-shots made from a phrase.

Proof starts one process per « Remplacer ce son » card that opens with the generation on, and ends it when the
card closes: the model loads once, stays while the card is open, and its memory goes with the process. One
JSON object per line, both ways, on a local socket (`--port`), or stdin and stdout (the tests, the tools):

  in   {"id": 0, "method": "load"}
  out  {"id": 0, "event": "checking", "megabytes": 3540}       the weights' digests, read once (real model)
  out  {"id": 0, "event": "checked", "signature": "sa3-…"}      the weights are the ones this code accepts
  out  {"id": 0, "event": "loaded", "seconds": 21.3, "memory_gb": 4.9}

  in   {"id": 3, "method": "sound", "prompt": "kick drum one shot, short", "seconds": 1, "seed": 2,
        "output": "<path>.wav"}
  out  {"id": 3, "event": "step", "done": 5, "of": 8}             each step of the render
  out  {"id": 3, "event": "sound", "output": "<path>.wav", "seconds": 15.2, "memory_gb": 5.0}

  in   {"id": 3, "method": "cancel"}                            the render stops between two steps
  out  {"id": 3, "event": "cancelled"}

  out  {"id": n, "event": "error", "code": "absent" | "wrong" | "failed", "message": "<French>"}

The phrase, the seed and the seconds come from Proof (domain::kit::generation), which keeps the cache and
judges every sound by its measures; this process only renders. A sound is written as 32-bit float WAV beside
its name, then moved into place whole: Proof never reads half a file.

Two models: `fake`, deterministic synthesis for the CI and the verifications (fake.py), and the real one,
Stable Audio 3 Small-SFX post-trained at 8 steps with the drums LoRA merged at strength 0.5 (sa3.py), run with
the Python of its own environment, named by a folder of the machine, never by the repository.
"""

from __future__ import annotations

import ctypes
import json
import os
import struct
import sys
import threading
import time
from collections import deque
from collections.abc import Callable
from pathlib import Path
from typing import IO, Protocol

import numpy as np

from daw_services.langue import tr


class Cancelled(Exception):
    """A render stopped by a cancel, between two of its steps."""


class Refused(Exception):
    """The model cannot load: `code` is « absent » or « wrong », the message says which file, in French."""

    def __init__(self, code: str, message: str):
        super().__init__(message)
        self.code = code


class Model(Protocol):
    """What a model answers: one sound at a time."""

    signature: str
    sample_rate: int

    def render(self, prompt: str, seconds: int, seed: int, stopped: Callable[[], bool]) -> np.ndarray:
        """The sound, float32, shape (channels, frames); raises Cancelled when `stopped()` turns true. After
        each of its steps it calls `stopped.step(done, of)` when `stopped` has one (`told`)."""
        ...


def told(stopped: Callable[[], bool], done: int, of: int) -> None:
    """Says a step done, when the one who asked listens (the service: a « step » event; a tool: nothing)."""
    step = getattr(stopped, "step", None)
    if step is not None:
        step(done, of)


def write_float_wav(path: Path, samples: np.ndarray, rate: int) -> None:
    """A WAV in IEEE float, 32 bits: the sound as the model gave it, never rounded to 16 bits."""
    part = path.with_name(path.name + ".part")
    path.parent.mkdir(parents=True, exist_ok=True)
    part.write_bytes(float_wav(samples, rate))
    os.replace(part, path)


def float_wav(samples: np.ndarray, rate: int) -> bytes:
    """The bytes write_float_wav writes; what the endpoint sends back, base64."""
    channels = samples.shape[0]
    data = np.ascontiguousarray(samples.T, dtype="<f4").tobytes()
    header = b"RIFF" + struct.pack("<I", 4 + 26 + 12 + 8 + len(data)) + b"WAVE"
    header += b"fmt " + struct.pack(
        "<IHHIIHHH", 18, 3, channels, rate, rate * channels * 4, channels * 4, 32, 0
    )
    header += b"fact" + struct.pack("<II", 4, samples.shape[1])
    header += b"data" + struct.pack("<I", len(data))
    return header + data


def read_float_wav(path: Path) -> tuple[np.ndarray, int]:
    """What write_float_wav wrote: the samples (channels, frames) and their rate."""
    data = path.read_bytes()
    if data[:4] != b"RIFF" or data[8:12] != b"WAVE" or data[12:16] != b"fmt ":
        raise ValueError(f"{path.name} : pas un WAV")
    tag, channels, rate, _, _, bits = struct.unpack("<HHIIHH", data[20:36])
    if (tag, bits) != (3, 32):
        raise ValueError(f"{path.name} : pas un WAV en flottant 32 bits")
    at = data.index(b"data", 36)
    size = struct.unpack("<I", data[at + 4 : at + 8])[0]
    return np.frombuffer(data[at + 8 : at + 8 + size], dtype="<f4").reshape(-1, channels).T, rate


def peak_memory_gb() -> float:
    """The most memory this process has held, on Windows; 0 elsewhere."""
    if sys.platform != "win32":
        return 0.0
    from ctypes import wintypes

    class Counters(ctypes.Structure):
        _fields_ = [("cb", wintypes.DWORD), ("PageFaultCount", wintypes.DWORD)] + [
            (name, ctypes.c_size_t)
            for name in (
                "PeakWorkingSetSize",
                "WorkingSetSize",
                "QuotaPeakPagedPoolUsage",
                "QuotaPagedPoolUsage",
                "QuotaPeakNonPagedPoolUsage",
                "QuotaNonPagedPoolUsage",
                "PagefileUsage",
                "PeakPagefileUsage",
            )
        ]

    counters = Counters()
    counters.cb = ctypes.sizeof(Counters)
    kernel, psapi = ctypes.WinDLL("kernel32"), ctypes.WinDLL("psapi")
    kernel.GetCurrentProcess.restype = wintypes.HANDLE  # a pseudo-handle of -1, cut to 32 bits otherwise
    psapi.GetProcessMemoryInfo.argtypes = (wintypes.HANDLE, ctypes.POINTER(Counters), wintypes.DWORD)
    if not psapi.GetProcessMemoryInfo(kernel.GetCurrentProcess(), ctypes.byref(counters), counters.cb):
        return 0.0
    return round(counters.PeakWorkingSetSize / 2**30, 3)


def below_normal() -> None:
    """The service never takes the processor from Proof: « sous la normale », on Windows."""
    if sys.platform == "win32":
        kernel = ctypes.windll.kernel32
        kernel.SetPriorityClass(kernel.GetCurrentProcess(), 0x4000)  # BELOW_NORMAL_PRIORITY_CLASS


class _Link:
    """The two directions of one connection: requests read on a thread of their own, so a cancel reaches a
    render in flight; answers written under a lock, from either thread."""

    def __init__(self, stdin: IO[str], stdout: IO[str]):
        self._out = stdout
        self._lock = threading.Lock()
        self._ready = threading.Condition()
        self._queue: deque[dict] = deque()
        self._cancelled: set[int] = set()
        self._closed = False
        self._reader = threading.Thread(target=self._read, args=(stdin,), daemon=True)
        self._reader.start()

    def say(self, event: dict) -> None:
        with self._lock:
            self._out.write(json.dumps(event, ensure_ascii=False) + "\n")
            self._out.flush()

    def _read(self, stdin: IO[str]) -> None:
        for line in stdin:
            if not line.strip():
                continue
            try:
                request = json.loads(line)
            except json.JSONDecodeError:
                self.say(
                    {
                        "id": None,
                        "event": "error",
                        "code": "failed",
                        "message": tr("requête illisible", "unreadable request"),
                    }
                )
                continue
            with self._ready:
                if request.get("method") == "cancel":
                    ident = request.get("id")
                    queued = next((r for r in self._queue if r.get("id") == ident), None)
                    if queued is not None:
                        self._queue.remove(queued)
                        self.say({"id": ident, "event": "cancelled"})
                    else:
                        self._cancelled.add(ident)
                else:
                    self._queue.append(request)
                self._ready.notify()
        with self._ready:
            self._closed = True
            self._ready.notify()

    def next(self) -> dict | None:
        """The next request, None once the other end has closed."""
        with self._ready:
            while not self._queue and not self._closed:
                self._ready.wait()
            return self._queue.popleft() if self._queue else None

    def stopped(self, ident: int) -> Callable[[], bool]:
        def asked() -> bool:
            with self._ready:
                return ident in self._cancelled or self._closed

        return asked

    def forget(self, ident: int) -> None:
        with self._ready:
            self._cancelled.discard(ident)


def _sound(model: Model, request: dict, stopped: Callable[[], bool]) -> np.ndarray:
    return model.render(str(request["prompt"]), int(request["seconds"]), int(request["seed"]), stopped)


def run(
    load: Callable[[Callable[[dict], None]], Model],
    stdin: IO[str] = sys.stdin,
    stdout: IO[str] = sys.stdout,
    method: str = "sound",
    render: Callable[[Model, dict, Callable[[], bool]], np.ndarray] = _sound,
    others: dict[str, Callable[[dict], dict]] | None = None,
    failed: str = "",
) -> int:
    """Answers until the other end closes. `load(say)` checks and loads the model; it may say « checking »
    and « checked » with `say`, and raises Refused when a weight is missing or wrong. The service of singing
     is this same loop with its own `method` and `render`, and `others`: methods answered at
    once, without the model, loaded or refused."""
    failed = failed or tr("Le son a échoué", "The sound failed")
    link = _Link(stdin, stdout)
    model: Model | None = None
    refused: dict | None = None
    while (request := link.next()) is not None:
        ident = request.get("id")
        try:
            asked = request.get("method")
            if others and asked in others:
                link.say({"id": ident, "event": asked, **others[asked](request)})
                continue
            if (
                refused is not None
            ):  # said once, the same answer each time after: nothing is loaded in its place
                link.say({**refused, "id": ident})
                continue
            if model is None and asked in ("load", method):
                started = time.perf_counter()
                try:
                    model = load(lambda event, ident=ident: link.say({"id": ident, **event}))
                except Exception as failure:  # never retried in this process: the card says why, once
                    code = failure.code if isinstance(failure, Refused) else "failed"
                    message = (
                        str(failure)
                        if code != "failed"
                        else tr(
                            f"Le modèle ne s'est pas chargé : {failure}", f"The model did not load: {failure}"
                        )
                    )
                    refused = {"event": "error", "code": code, "message": message}
                    link.say({**refused, "id": ident})
                    if code == "failed":
                        print(repr(failure), file=sys.stderr, flush=True)
                    continue
                link.say(
                    {
                        "id": ident,
                        "event": "loaded",
                        "seconds": round(time.perf_counter() - started, 2),
                        "memory_gb": peak_memory_gb(),
                    }
                )
            if asked == "load":
                continue
            if asked != method:
                link.say(
                    {
                        "id": ident,
                        "event": "error",
                        "code": "failed",
                        "message": tr("requête inconnue", "unknown request"),
                    }
                )
                continue
            stopped = link.stopped(ident)
            stopped.step = lambda done, of, ident=ident: link.say(  # type: ignore[attr-defined]
                {"id": ident, "event": "step", "done": done, "of": of}
            )
            if stopped():
                link.say({"id": ident, "event": "cancelled"})
                continue
            started = time.perf_counter()
            output = Path(request["output"])
            try:
                samples = render(model, request, stopped)
            except Cancelled:
                link.say({"id": ident, "event": "cancelled"})
                continue
            write_float_wav(output, samples, model.sample_rate)
            link.say(
                {
                    "id": ident,
                    "event": method,
                    "output": str(output),
                    "seconds": round(time.perf_counter() - started, 2),
                    "memory_gb": peak_memory_gb(),
                }
            )
        except Exception as failure:  # one sentence for Proof; the trace on stderr, for daw.log
            link.say({"id": ident, "event": "error", "code": "failed", "message": f"{failed} : {failure}"})
            print(repr(failure), file=sys.stderr, flush=True)
        finally:
            if ident is not None:
                link.forget(ident)
    return 0


def serve(port: int, load: Callable[[Callable[[dict], None]], Model], **loop) -> int:
    """Connects to Proof on 127.0.0.1 and answers until Proof closes the socket, or ends the process."""
    import socket

    with socket.create_connection(("127.0.0.1", port), timeout=10) as connection:
        connection.settimeout(None)
        reader = connection.makefile("r", encoding="utf-8", newline="\n")
        writer = connection.makefile("w", encoding="utf-8", newline="\n")
        return run(load, reader, writer, **loop)
