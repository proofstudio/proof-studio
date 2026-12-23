# SPDX-License-Identifier: AGPL-3.0-only
# Copyright (C) 2026 Samy B and contributors

"""« Proof parle le premier »: one of the rules' findings, unasked, or none.

The DAW reads the song in numbers (song.read, never a sound) and its rules find what is wrong for sure
(domain::remarksOf), each with its sentence. The model picks the one worth saying to a beginner first, or
none; it writes nothing, the DAW says its own sentence word for word.
 Without a finding the DAW asks nothing here. One call,
one tool.
"""

from __future__ import annotations

import json
from typing import Any

from daw_services.ia_provider import IAProvider, ProviderUnavailable
from daw_services.langue import tr

REMARK_TOOL = "song.remark"
NONE = "aucun"
# claude-sonnet-5 writes before it calls the tool: at 512, 4 projects out of 12 of the bench ended on
# max_tokens without a decision.
REMARK_MAX_TOKENS = 2048

REMARK_PROMPT = f"""Tu es Proof, un logiciel de musique qui aide un débutant à finir un morceau.
Le logiciel a lu le morceau en nombres (lecture : tu ne l'entends pas), et ses règles y ont trouvé
des défauts (constats). Il peut en dire un, un seul, sans qu'on le lui demande, avec la phrase du
constat mot pour mot.

Appelle {REMARK_TOOL} une seule fois, sans rien écrire d'autre.
- choix : l'id du constat qui compte le plus pour l'écoute, celui que la personne corrigerait
  d'abord. « {NONE} » seulement si la lecture montre que chaque constat est faux ou voulu : un clip
  audio (audio dans la lecture), par exemple, n'est lu que par son niveau, et peut contenir la
  basse, la mélodie ou le changement qu'un constat croit absents."""


def remark_tool(ids: list[str]) -> dict[str, Any]:
    return {
        "name": REMARK_TOOL,
        "description": "Choisit le constat à dire, ou aucun.",
        "input_schema": {
            "type": "object",
            "properties": {"choix": {"type": "string", "enum": [*ids, NONE]}},
            "required": ["choix"],
            "additionalProperties": False,
        },
    }


class Remarker:
    """Picks one finding of a reading. Holds nothing between two."""

    def __init__(self, provider: IAProvider) -> None:
        self._provider = provider

    @property
    def model(self) -> str:
        return self._provider.model

    def choose(self, reading: dict[str, Any], findings: list[dict[str, Any]]) -> dict[str, Any]:
        """Returns {"choice": str, "usage": {...}} or {"failed": True, "message": ...}. The choice is what
        the model named, a finding or not: the DAW says only what is among the ones it sent."""
        content = json.dumps({"lecture": reading, "constats": findings}, ensure_ascii=False)
        try:
            turn = self._provider.converse(
                REMARK_PROMPT,
                [{"role": "user", "content": content}],
                [remark_tool([str(finding.get("id", "")) for finding in findings])],
                max_tokens=REMARK_MAX_TOKENS,
            )
        except ProviderUnavailable as failure:
            return {"failed": True, "message": str(failure)}

        for call in turn.tool_calls:
            if call.name == REMARK_TOOL and turn.stop_reason != "max_tokens":
                return {"choice": str(call.arguments.get("choix") or ""), "usage": turn.usage.as_dict()}

        return {
            "failed": True,
            "message": tr("Le modèle n'a rien décidé.", "The model decided nothing."),
            "usage": turn.usage.as_dict(),
        }


__all__ = ["NONE", "REMARK_PROMPT", "REMARK_TOOL", "Remarker", "remark_tool"]
