# SPDX-License-Identifier: AGPL-3.0-only
# Copyright (C) 2026 Samy B and contributors

"""A test MCP client, typed in the terminal of the Proof panel by --verify-terminal.

It does what Claude Code does in that folder, without Claude: it reads `.mcp.json` from the current folder,
starts the server `proof` exactly as it is written there (command, args, env added to its own environment),
says hello, lists the tools and reads the project open in Proof through `lire_projet`. Then it prints two
lines the verification reads from the grid:

  MCP-OUTILS=<number of tools>
  MCP-PROJET=lu | MCP-PROJET=refus: <why>

No setting, no key, no network: what the folder gives, and nothing else.
"""

from __future__ import annotations

import json
import os
import subprocess
import sys
from pathlib import Path
from typing import Any

TIMEOUT = 60.0


def main() -> int:
    told = json.loads(Path(".mcp.json").read_text(encoding="utf-8"))
    server = told["mcpServers"]["proof"]
    environment = {**os.environ, **server.get("env", {})}
    process = subprocess.Popen(
        [server["command"], *server.get("args", [])],
        stdin=subprocess.PIPE,
        stdout=subprocess.PIPE,
        env=environment,
    )
    assert process.stdin is not None and process.stdout is not None

    def ask(identifier: int | None, method: str, params: dict[str, Any]) -> dict[str, Any]:
        message: dict[str, Any] = {"jsonrpc": "2.0", "method": method, "params": params}
        if identifier is not None:
            message["id"] = identifier
        process.stdin.write((json.dumps(message) + "\n").encode("utf-8"))
        process.stdin.flush()
        if identifier is None:
            return {}
        while True:
            line = process.stdout.readline()
            if not line:
                raise RuntimeError("le serveur s'est arrêté")
            answer = json.loads(line)
            if answer.get("id") == identifier:
                return answer

    try:
        ask(1, "initialize", {"protocolVersion": "2025-06-18", "clientInfo": {"name": "proof-essai"}})
        ask(None, "notifications/initialized", {})
        tools = ask(2, "tools/list", {})["result"]["tools"]
        print(f"MCP-OUTILS={len(tools)}")
        read = ask(3, "tools/call", {"name": "lire_projet", "arguments": {}})["result"]
        text = read["content"][0]["text"]
        print("MCP-PROJET=" + (f"refus: {text[:60]}" if read.get("isError") else "lu"))
    finally:
        process.stdin.close()
        process.wait(timeout=TIMEOUT)
    return 0


if __name__ == "__main__":
    sys.exit(main())
