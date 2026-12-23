# SPDX-License-Identifier: AGPL-3.0-only
# Copyright (C) 2026 Samy B and contributors

"""« Remplacer ce son »: a phrase said of a sound, read into the closed list of words.

The DAW measures and chooses; the model only says which of its words the phrase
asks for. It never sees a measure, a sample or a path, and it answers with one
call whose every field is an enum: a word outside the list cannot come back.
The DAW checks each word again before it asks its own rules (domain::kit::
replacements), exactly as when the buttons are clicked.
"""

from __future__ import annotations

from typing import Any

from daw_services.ia_provider import IAProvider, ProviderUnavailable
from daw_services.langue import tr

WORDS_TOOL = "sound.words"

# The DAW's words (domain/kit/Replace.h), and what each one measures.
WORDS = {
    "brighter": "plus clair : plus de brillance, de haut du spectre",
    "darker": "plus sombre : moins de brillance, plus feutré, plus étouffé",
    "shorter": "plus court : le son finit plus tôt",
    "longer": "plus long : le son dure plus",
    "lower": "plus grave : une hauteur plus basse",
    "higher": "plus aigu : une hauteur plus haute",
    "softer": "plus doux : une attaque moins sèche, moins agressive, moins de crête",
    "drier": "plus sec : moins de queue, moins de réverbération, moins de pièce",
    "alike": "comme celui-ci : proche du son actuel sur tout le reste",
}

# A handful of words, no thinking: the card waits for it. The small model
# reads them as well as the copilot's (20 phrases of 21 against 20, measured
# with the key) for a twentieth of the price.
WORDS_MODEL = "claude-haiku-5-5"
WORDS_MAX_TOKENS = 256
WORDS_EFFORT = "low"

WORDS_PROMPT = f"""Une personne décrit, dans un logiciel de musique, le son qu'elle voudrait à la
place d'un sample (un kick, une caisse claire, un clap…). Le logiciel cherche lui-même
dans ses samples, par des mesures ; toi, tu dis seulement quels mots de sa liste la
phrase demande.

Appelle {WORDS_TOOL} une seule fois, sans rien écrire d'autre.
- words : les mots de la liste que la phrase demande, clairement. Deux contraires
  ensemble ne se demandent pas. Rien de clair : une liste vide.
- refused : les mots de la phrase qui portent une intention sur le son qu'aucun mot
  de la liste ne mesure (« sale », « vintage », « chaud »). Pas les mots vides.

La liste :
""" + "\n".join(f"  {name} = {meaning}" for name, meaning in WORDS.items())


def words_tool() -> dict[str, Any]:
    """sound.words: the words of the list the phrase asks for, and what it asks that none says."""
    return {
        "name": WORDS_TOOL,
        "description": "Rend la phrase de la personne en mots de la liste du logiciel.",
        "input_schema": {
            "type": "object",
            "properties": {
                "words": {"type": "array", "items": {"type": "string", "enum": list(WORDS)}},
                "refused": {"type": "array", "items": {"type": "string"}},
            },
            "required": ["words", "refused"],
            "additionalProperties": False,
        },
    }


class WordsReader:
    """Reads phrases said of a sound. Holds nothing between them."""

    def __init__(self, provider: IAProvider) -> None:
        self._provider = provider

    def read(self, phrase: str) -> dict[str, Any]:
        """Returns {"words": [...], "refused": [...], "usage": {...}} or {"failed": True, "message": ...}."""
        try:
            turn = self._provider.converse(
                WORDS_PROMPT,
                [{"role": "user", "content": phrase}],
                [words_tool()],
                max_tokens=WORDS_MAX_TOKENS,
                effort=WORDS_EFFORT,
            )
        except ProviderUnavailable as failure:
            return {"failed": True, "message": str(failure)}

        for call in turn.tool_calls:
            if call.name == WORDS_TOOL and turn.stop_reason != "max_tokens":
                words: list[str] = []
                for word in call.arguments.get("words") or []:
                    if word in WORDS and word not in words:
                        words.append(word)
                refused = [str(word) for word in call.arguments.get("refused") or [] if str(word).strip()]
                return {"words": words, "refused": refused, "usage": turn.usage.as_dict()}

        return {
            "failed": True,
            "message": turn.text.strip()
            or tr("Le modèle n'a pas lu la phrase.", "The model did not read the sentence."),
            "usage": turn.usage.as_dict(),
        }


__all__ = [
    "WORDS",
    "WORDS_EFFORT",
    "WORDS_MAX_TOKENS",
    "WORDS_MODEL",
    "WORDS_TOOL",
    "WordsReader",
    "words_tool",
]
