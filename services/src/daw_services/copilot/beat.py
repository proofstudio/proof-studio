# SPDX-License-Identifier: AGPL-3.0-only
# Copyright (C) 2026 Samy B and contributors

"""« Fais-moi un beat »: a sentence read into a plan.

The model reads the sentence and fills a closed plan: a family, a tempo, a key, words for the
sound, a form, the lyrics of the chorus. It never writes a note: the DAW's rules write the song
from the plan (domain::beat). Without a model's plan, the DAW reads the sentence itself, by rules
(domain::beat::readSentence): it does so without this process too.

The plan goes through `checked`: every field in its list, a tempo said taken as said and only
bounded, a default for the rest, and a sentence for each thing changed, so the DAW can write
« Pas fait : … » under it.
"""

from __future__ import annotations

import json
import re
from typing import Any

from daw_services.ia_provider import IAProvider, ProviderUnavailable, Usage
from daw_services.langue import tr

PLAN_TOOL = "beat.plan"
BEAT_METHOD = (
    "beat.make"  # the DAW's method: the plan written on an empty project, its card in the Proof panel
)

FAMILIES = ("trap", "drill", "boom bap", "afro", "pop", "lofi")
TONICS = ("C", "C#", "D", "Eb", "E", "F", "F#", "G", "Ab", "A", "Bb", "B")
MODES = ("minor", "major")
SOUND_WORDS = ("dark", "bright", "short", "long")
FORMS = ("courte", "standard")
LEAST_BPM, MOST_BPM = 60, 180
MOST_LYRICS = 8

# A family's usual tempo, inside the range of its starting drums (core/domain/src/base/Drums.cpp).
DEFAULT_BPM = {"trap": 140, "drill": 142, "boom bap": 90, "afro": 104, "pop": 110, "lofi": 80}
DEFAULT_FAMILY = "trap"
DEFAULT_TONIC = "A"

PLAN_MAX_TOKENS = 1024
PLAN_EFFORT = "low"

PLAN_PROMPT = f"""Une personne demande un morceau entier à un logiciel de musique, en une phrase.
Le logiciel l'écrira lui-même, avec ses règles : toi, tu lis seulement ce qu'elle demande, en un plan.

Appelle {PLAN_TOOL} une seule fois, sans rien écrire d'autre.
- Un tempo, une tonalité, un genre dits sont pris tels quels, même s'ils surprennent (« trap à 70 »).
- Ce que la phrase ne dit pas, choisis-le pour qu'il aille avec ce qu'elle dit ; une phrase vague
  reçoit quand même un plan complet.
- « triste », « sombre », « mélancolique », « froid » : mineur et dark ; « joyeux », « lumineux »,
  « été » : majeur et bright. Sans indice, mineur.
- « court », « pour un freestyle » : la forme courte ; sinon standard.
- Écris toujours les paroles du refrain : de 4 à 8 vers courts, en anglais (la seule langue que la
  voix chante), qui vont avec l'humeur ; chaque mot de plusieurs syllabes coupé par un trait d'union
  (« Count-ing pa-pers ») : une syllabe sera chantée sur une note. Jamais le nom d'un artiste, ni
  ses paroles, ni son style nommé : un nom d'artiste ne change rien au plan.
- Dans said, une phrase courte en français qui dit ce que tu as compris, et ce que tu n'as pas pu
  suivre."""


def plan_tool() -> dict[str, Any]:
    """beat.plan: the closed plan, every field in its list."""
    return {
        "name": PLAN_TOOL,
        "description": "Rend la phrase de la personne en un plan de morceau, que le logiciel écrira.",
        "input_schema": {
            "type": "object",
            "properties": {
                "family": {"type": "string", "enum": list(FAMILIES)},
                "bpm": {"type": "number", "description": "Le tempo dit, sinon celui du genre."},
                "tonic": {"type": "string", "enum": list(TONICS)},
                "mode": {"type": "string", "enum": list(MODES)},
                "words": {
                    "type": "array",
                    "items": {"type": "string", "enum": list(SOUND_WORDS)},
                    "description": "Les mots du son, deux au plus.",
                },
                "form": {"type": "string", "enum": list(FORMS)},
                "lyrics": {"type": "array", "items": {"type": "string"}},
                "said": {"type": "string"},
            },
            "required": ["family", "bpm", "tonic", "mode", "words", "form", "lyrics", "said"],
            "additionalProperties": False,
        },
    }


def checked(raw: dict[str, Any]) -> dict[str, Any]:
    """The plan every field in its list, and `notes`: a sentence a thing changed or left out."""
    notes: list[str] = []
    family = raw.get("family") if raw.get("family") in FAMILIES else None
    if family is None:
        family = DEFAULT_FAMILY
        if raw.get("family"):
            notes.append(
                tr(
                    f"le genre « {raw['family']} » n'existe pas ici : {family}",
                    f"the genre “{raw['family']}” does not exist here: {family}",
                )
            )

    try:
        bpm = float(raw.get("bpm") or DEFAULT_BPM[family])
    except (TypeError, ValueError):
        bpm = float(DEFAULT_BPM[family])
    if not LEAST_BPM <= bpm <= MOST_BPM:
        bounded = float(min(max(bpm, LEAST_BPM), MOST_BPM))
        notes.append(
            tr(
                f"le tempo {bpm:g} est hors de {LEAST_BPM} à {MOST_BPM} : {bounded:g}",
                f"the tempo {bpm:g} is outside {LEAST_BPM} to {MOST_BPM}: {bounded:g}",
            )
        )
        bpm = bounded

    tonic = raw.get("tonic") if raw.get("tonic") in TONICS else DEFAULT_TONIC
    mode = raw.get("mode") if raw.get("mode") in MODES else "minor"
    words = [word for word in dict.fromkeys(raw.get("words") or []) if word in SOUND_WORDS][:2]
    form = raw.get("form") if raw.get("form") in FORMS else "standard"
    lyrics = [str(line).strip() for line in raw.get("lyrics") or [] if str(line).strip()][:MOST_LYRICS]

    return {
        "family": family,
        "bpm": bpm,
        "tonic": tonic,
        "mode": mode,
        "words": words,
        "form": form,
        "lyrics": lyrics,
        "said": str(raw.get("said") or "").strip(),
        "notes": notes,
    }


# The DAW asks itself the same without this process (domain::beat::asksForBeat): words, whatever parts them.
_ASKS = re.compile(
    r"\W*(?:proof\W+)?(?:fai[st]?\W+moi\W+une?\W+(?:(?:beat|morceau|instru|prod)\b|son\W+entier\b)"
    r"|(?:make|give)\W+(?:me\W+)?an?\W+(?:(?:whole|full)\W+track\b|(?:whole\W+|full\W+)?"
    r"(?:(?!(?:for|to|in|of|with|on|this|that|the|my|like|between|drums?|kick|snare|hat|bass|808|melody|chords?|sound"
    r"|chorus|verse|bridge|intro|outro|hook)\b)[\w'-]+\W+){0,4}(?:beat|song|instrumental|prod)\b)"
    r"(?!\W+(?:shorter|longer|louder|quieter|faster|slower|better|repeat|loop)\b))",
    re.IGNORECASE,
)


def asks_for_beat(request: str) -> bool:
    """« fais-moi un beat… », « fais moi un morceau… »: the copilot's route to the door, not its tools."""
    return bool(_ASKS.match(request))


# --- the model ----------------------------------------------------------------------------------


class Planner:
    """Reads a sentence into a plan, by the model."""

    def __init__(self, provider: IAProvider | None) -> None:
        self._provider = provider

    def read(self, sentence: str) -> dict[str, Any]:
        """{"plan": {...} or None, "usage": Usage}: no plan when the model is not there or gave none;
        `failure`, a sentence, when it could not be asked."""
        if self._provider is None:
            return {"plan": None, "usage": Usage()}
        try:
            turn = self._provider.converse(
                PLAN_PROMPT + tr("", "\n- La personne lit l'anglais : écris said en anglais."),
                [{"role": "user", "content": f"Phrase : {sentence}"}],
                [plan_tool()],
                max_tokens=PLAN_MAX_TOKENS,
                effort=PLAN_EFFORT,
            )
        except ProviderUnavailable as failure:
            return {"plan": None, "usage": Usage(), "failure": str(failure)}
        for call in turn.tool_calls:
            if call.name == PLAN_TOOL and turn.stop_reason != "max_tokens":
                return {"plan": checked(call.arguments), "usage": turn.usage}
        return {"plan": None, "usage": turn.usage}


def plan_json(plan: dict[str, Any]) -> str:
    return json.dumps(plan, ensure_ascii=False, separators=(",", ":"))


__all__ = [
    "BEAT_METHOD",
    "FAMILIES",
    "FORMS",
    "MODES",
    "PLAN_PROMPT",
    "PLAN_TOOL",
    "SOUND_WORDS",
    "TONICS",
    "Planner",
    "asks_for_beat",
    "checked",
    "plan_json",
    "plan_tool",
]
