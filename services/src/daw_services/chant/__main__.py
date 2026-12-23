# SPDX-License-Identifier: AGPL-3.0-only
# Copyright (C) 2026 Samy B and contributors

"""`python -m daw_services.chant` (or `daw-services chant`): the service of singing, one process per card."""

from __future__ import annotations

import argparse
import json
import sys
import threading
from pathlib import Path

from daw_services import chant, sons


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(prog="daw-services chant", description=__doc__)
    parser.add_argument("--modele", choices=["fake", "soulx"], default="soulx")
    parser.add_argument("--dossier", type=Path, help="The machine's folder with chant.json (soulx).")
    parser.add_argument("--delai", type=float, default=0.0, help="How long the fake model takes a phrase.")
    parser.add_argument("--port", type=int, default=None, help="Proof's port; stdin and stdout without it.")
    parser.add_argument(
        "--demandes", type=Path, help="The requests, one a line, read from this file: one process a phrase."
    )
    arguments = parser.parse_args(argv)

    sons.below_normal()
    if arguments.modele == "fake":
        from daw_services.chant.fake import FakeModel

        def load(said):
            said({"event": "checked", "signature": FakeModel.signature})
            return FakeModel(arguments.delai)

    else:
        if arguments.dossier is None:
            parser.error("soulx: --dossier is required")
        from daw_services.chant import soulx

        def load(said):
            return soulx.load(arguments.dossier, said)

    if arguments.port is not None:
        return chant.serve(arguments.port, load)
    protocol = sys.stdout
    sys.stdout = sys.stderr
    if arguments.demandes is not None:  # Proof's « Chanter »: it starts a process, reads its lines, ends it
        return chant.run(load, _Asked(arguments.demandes, protocol), protocol)
    return chant.run(load, sys.stdin, protocol)


class _Asked:
    """The requests of a file, as a connection that stays open until each has its answer: the loop reads the
    end of its input as Proof gone, and would stop the phrase it is singing."""

    def __init__(self, path: Path, protocol):
        self._lines = [line for line in path.read_text(encoding="utf-8").splitlines() if line.strip()]
        self._answered = threading.Semaphore(0)
        write = protocol.write

        def counted(text: str) -> int:
            for line in text.split(chr(10)):
                if not line.strip():
                    continue
                if json.loads(line).get("event") in ("sing", "error", "cancelled", "syllables"):
                    self._answered.release()
            return write(text)

        protocol.write = counted

    def __iter__(self):
        yield from self._lines
        for _ in self._lines:
            self._answered.acquire()


if __name__ == "__main__":
    raise SystemExit(main())
