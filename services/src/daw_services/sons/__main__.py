# SPDX-License-Identifier: AGPL-3.0-only
# Copyright (C) 2026 Samy B and contributors

"""`python -m daw_services.sons` (or `daw-services sons`): the service of sounds, one process per card.

The real model runs with the Python of its own environment (Stable Audio 3 wants torch 2.7.1, the services'
environment has another): Proof starts that interpreter with this package on its path, so nothing here may
need more than Python 3.10 and numpy before the model loads.
"""

from __future__ import annotations

import argparse
import sys
from pathlib import Path

from daw_services import sons


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(prog="daw-services sons", description=__doc__)
    parser.add_argument("--modele", choices=["fake", "sa3"], default="sa3")
    parser.add_argument("--dossier", type=Path, help="The machine's folder with sons.json (sa3).")
    parser.add_argument(
        "--cache", type=Path, help="Proof's cache of sounds: the digests read are kept there."
    )
    parser.add_argument("--delai", type=float, default=0.0, help="How long the fake model takes a sound.")
    parser.add_argument("--port", type=int, default=None, help="Proof's port; stdin and stdout without it.")
    arguments = parser.parse_args(argv)

    sons.below_normal()
    if arguments.modele == "fake":
        from daw_services.sons.fake import FakeModel

        def load(said):
            said({"event": "checked", "signature": FakeModel.signature, "recipe": {"model": "fake"}})
            return FakeModel(arguments.delai)

    else:
        if arguments.dossier is None:
            parser.error("sa3: --dossier is required")
        from daw_services.sons import sa3

        memo = arguments.cache / "empreintes.json" if arguments.cache else None

        def load(said):
            return sa3.load(arguments.dossier, memo, said)

    if arguments.port is not None:
        return sons.serve(arguments.port, load)
    # stdout is the protocol here: what the model's libraries print (transformers' bars) goes to stderr.
    protocol = sys.stdout
    sys.stdout = sys.stderr
    return sons.run(load, sys.stdin, protocol)


if __name__ == "__main__":
    raise SystemExit(main())
