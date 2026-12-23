# SPDX-License-Identifier: AGPL-3.0-only
# Copyright (C) 2026 Samy B and contributors

"""A person's AI, played without one by --verify-ia: no model, no account, no network.

Started in Proof's terminal under the name of a real program (`claude.cmd`, `codex.cmd`, `agy.cmd`, written by
the verification), with the very arguments Proof's launcher gives that program. It does what the real one
does, as far as Proof can see it:

- it reads which MCP server to start from those arguments: `--mcp-config` (Claude Code), `-c mcp_servers.…`
  (Codex) or `.agents/mcp_config.json` of its folder (Antigravity);
- it asks first whether to trust the folder, its server not started yet;
- then it shows a field that takes pasted text (bracketed paste), and « sends » it on Entrée alone;
- a request that says « piste » adds a track by the server's tool; « attends » works three seconds, during
  which the field still takes text; `/exit` leaves.

Lines the verification reads from the grid: FAUX-ARGS=, FAUX-CONFIANCE, FAUX-PRET, « > » and the field,
FAUX-ENVOI=, FAUX-FAIT=.

  python ia_factice.py claude|codex|antigravity [the arguments of the program]
"""

from __future__ import annotations

import ctypes
import json
import os
import subprocess
import sys
import threading
import time
import tomllib
from ctypes import wintypes
from pathlib import Path
from typing import Any

PASTE_START, PASTE_END = "\x1b[200~", "\x1b[201~"
NAMES = {"claude": "claude-code", "codex": "codex-mcp-client", "antigravity": "antigravity-cli"}


def server_of(kind: str, arguments: list[str]) -> tuple[dict[str, Any], str]:
    """The server `proof` as this program is told of it, and what is missing from its arguments."""
    if kind == "claude":
        told = json.loads(Path(arguments[arguments.index("--mcp-config") + 1]).read_text(encoding="utf-8"))
        wanted = ["--strict-mcp-config", "--allowedTools", "mcp__proof", "--tools", ""]
        return told["mcpServers"]["proof"], " ".join(repr(one) for one in wanted if one not in arguments)
    if kind == "codex":
        options: dict[str, Any] = {}
        for index, argument in enumerate(arguments):
            if argument != "-c":
                continue
            path, value = arguments[index + 1].split("=", 1)
            at = options
            *folders, last = path.split(".")
            for folder in folders:
                at = at.setdefault(folder, {})
            at[last] = tomllib.loads(f"valeur = {value}")["valeur"]
        wanted = ["-s", "read-only", "-a", "never", "shell_tool"]
        return options["mcp_servers"]["proof"], " ".join(one for one in wanted if one not in arguments)
    told = json.loads(Path(".agents/mcp_config.json").read_text(encoding="utf-8"))
    settings = json.loads(Path(arguments[arguments.index("--settings") + 1]).read_text(encoding="utf-8"))
    return told["mcpServers"]["proof"], "" if settings["permissions"]["deny"] else "deny"


class Server:
    """The MCP server, over its pipes, as any client speaks to it."""

    def __init__(self, server: dict[str, Any], name: str) -> None:
        self._process = subprocess.Popen(
            [server["command"], *server.get("args", [])],
            stdin=subprocess.PIPE,
            stdout=subprocess.PIPE,
            env={**os.environ, **server.get("env", {})},
        )
        self._last = 0
        self.ask("initialize", {"protocolVersion": "2025-06-18", "clientInfo": {"name": name}})

    def ask(self, method: str, params: dict[str, Any]) -> dict[str, Any]:
        assert self._process.stdin is not None and self._process.stdout is not None
        self._last += 1
        message = {"jsonrpc": "2.0", "id": self._last, "method": method, "params": params}
        self._process.stdin.write((json.dumps(message) + "\n").encode("utf-8"))
        self._process.stdin.flush()
        while line := self._process.stdout.readline():
            answer = json.loads(line)
            if answer.get("id") == self._last:
                return answer
        raise RuntimeError("le serveur s'est arrêté")

    def tool(self, name: str, arguments: dict[str, Any]) -> tuple[bool, str]:
        result = self.ask("tools/call", {"name": name, "arguments": arguments})["result"]
        return not result.get("isError"), result["content"][0]["text"]

    def close(self) -> None:
        assert self._process.stdin is not None
        self._process.stdin.close()
        self._process.wait(timeout=30)


class Console:
    """Every key and every pasted character as they come, as a full-screen program reads them."""

    def __init__(self) -> None:
        self._kernel = ctypes.WinDLL("kernel32", use_last_error=True)
        self._kernel.GetStdHandle.restype = wintypes.HANDLE
        self._kernel.SetConsoleMode.argtypes = [wintypes.HANDLE, wintypes.DWORD]
        self._kernel.ReadConsoleW.argtypes = [
            wintypes.HANDLE,
            wintypes.LPVOID,
            wintypes.DWORD,
            ctypes.POINTER(wintypes.DWORD),
            wintypes.LPVOID,
        ]
        self._keys = self._kernel.GetStdHandle(wintypes.DWORD(-10 & 0xFFFFFFFF))
        self._kernel.SetConsoleMode(self._keys, 0x0200)  # VT input only
        self._kernel.SetConsoleMode(self._kernel.GetStdHandle(wintypes.DWORD(-11 & 0xFFFFFFFF)), 0x0007)

    def read(self) -> str:
        """What was typed or pasted since, at least one character."""
        buffer = ctypes.create_unicode_buffer(1024)
        count = wintypes.DWORD(0)
        if not self._kernel.ReadConsoleW(self._keys, buffer, 1024, ctypes.byref(count), None):
            raise OSError("la console ne se lit plus")
        return buffer[: count.value]


def say(line: str) -> None:
    sys.stdout.write("\r\x1b[K" + line + "\r\n")
    sys.stdout.flush()


def main() -> int:
    kind, arguments = sys.argv[1], sys.argv[2:]
    sys.stdout.reconfigure(encoding="utf-8")  # type: ignore[union-attr]
    console = Console()
    described, missing = server_of(kind, arguments)
    say("FAUX-ARGS=" + (missing or "ok"))
    say("FAUX-CONFIANCE ? Entrée")
    while "\r" not in console.read():
        pass
    server = Server(described, NAMES[kind])
    sys.stdout.write("\x1b[?2004h")
    say("FAUX-PRET")

    field = ""
    working = threading.Event()

    def show() -> None:
        sys.stdout.write("\r\x1b[K> " + field)
        sys.stdout.flush()

    def work(request: str) -> None:
        say("FAUX-ENVOI=" + request)
        if "attends" in request:
            time.sleep(3.0)
        if "piste" in request:
            payload = {"trackId": "$new:piste", "name": "Piste IA", "volumeDb": 0.0}
            commands = [{"type": "track.add", "payload": payload}]
            done, text = server.tool("appliquer", {"demande": request, "commandes": commands})
            say("FAUX-FAIT=" + ("oui" if done else "non : " + text.replace("\n", " ")[:200]))
        else:
            say("FAUX-FAIT=rien")
        working.clear()
        show()

    show()
    pending = ""
    pasting = False
    while True:
        pending += console.read()
        while pending:
            if pending.startswith((PASTE_START, PASTE_END)):
                pasting, pending = pending.startswith(PASTE_START), pending[len(PASTE_START) :]
                continue
            if PASTE_START.startswith(pending) or PASTE_END.startswith(pending):
                break  # the rest of a mark is on its way
            key, pending = pending[0], pending[1:]
            if key == "\r" and not pasting:
                request, field = field.strip(), ""
                if request == "/exit":
                    server.close()
                    sys.stdout.write("\x1b[?2004l")
                    say("FAUX-PARTI")
                    return 0
                if request and not working.is_set():
                    working.set()
                    threading.Thread(target=work, args=(request,), daemon=True).start()
            elif key >= " ":
                field += key
        show()


if __name__ == "__main__":
    sys.exit(main())
