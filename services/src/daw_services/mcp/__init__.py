# SPDX-License-Identifier: AGPL-3.0-only
# Copyright (C) 2026 Samy B and contributors

"""The MCP server: Proof driven by Claude or another MCP client, without a key.

The client (Claude Code or Desktop; any other is experimental) starts this process and talks to
it on its standard input and output, one JSON object per line (MCP's stdio transport). The process finds the
Proof that is open by a file Proof writes, `%LOCALAPPDATA%\\DAW IA\\mcp.json` (its port and a token, new at
each launch), connects to Proof's second door (core/app/src/McpDoor.h) and says the token. Then each tool is
one of the bridge's methods, the copilot's own:

  consignes                                       how to drive Proof (many clients drop `instructions`)
  lire_projet, notes_du_clip, chercher_plugin,   reads, which change nothing
  parametres_plugin, niveaux, gestes,
  lire_morceau, contexte_des_notes, commandes,
  chercher_sons, dossiers_de_sons the browser's sounds and folders
  ajouter_dossier_de_sons                         a folder the person accepts in Proof's window
  mesurer_le_mix, proposer_un_mix the measures, numbers only, then the settings
                                                  through the copilot's guards, tried, kept by the person
  separer_un_clip, arranger_comme_la_reference,   the panel's doors, each with its card and its one Ctrl+Z
  faire_un_beat, choses_a_montrer, montrer
  essayer                                       commands.check: the list tried on a copy of the project
  appliquer                                       commands.execute: the list applied as one group, one Ctrl+Z

What it is not: it holds no key, never asks for one, and Proof never sends one on this door. It invents no
command: the DAW refuses a bad payload from it as from a button. A group that removes much (removals.py) is
confirmed by the person in Proof's own window, never by the client. Each group is labelled with the client's
name, read from its `initialize` (client_name), so the history never says « Claude » for Codex.

It tells Proof it is there as soon as the client starts it (`initialize`), with the name of the client and,
when Proof's own terminal started that client, the mark Proof gave the terminal (TERMINAL_VARIABLE): that is
how Proof knows the AI is plugged in, without reading the terminal.

The protocol is small enough to be written here (initialize, ping, tools/list, tools/call): no dependency
added to the Python Proof ships.
"""

from __future__ import annotations

import contextlib
import json
import os
import re
import sys
import threading
import time
from pathlib import Path
from typing import Any, TextIO

from daw_services import __version__
from daw_services.copilot import FRENCH_ANSWER, RULES, _label, _without_installed, removals, resolve_new_ids
from daw_services.copilot.beat import BEAT_METHOD, checked, plan_tool
from daw_services.copilot.mixing import IN_ENGLISH, MIXING_PROMPT, PROPOSE_TOOL, propose_tool
from daw_services.langue import english, tr
from daw_services.mcp import anglais
from daw_services.rpc import Peer, RpcError

# The versions of the protocol this server speaks, newest first: the client's is echoed when known.
PROTOCOL_VERSIONS = ("2025-06-18", "2025-03-26", "2024-11-05")
FILE_VARIABLE = "DAW_IA_MCP_FICHIER"
# The mark of the terminal of Proof that started the client (TerminalSession.h); empty anywhere else.
TERMINAL_VARIABLE = "DAW_IA_TERMINAL"
# The client's name in `initialize` (clientInfo.name) to the name Proof shows: a lowercase substring.
CLIENT_NAMES = (
    ("claude", "Claude"),
    ("codex", "Codex"),
    ("antigravity", "Antigravity"),
    ("gemini", "Gemini"),
    ("cursor", "Cursor"),
    ("windsurf", "Windsurf"),
    ("copilot", "Copilot"),
    ("visual studio code", "Copilot"),
)
UNKNOWN_CLIENT = tr("L'IA", "The AI")
# A group waits for the person when it removes much: Proof's window stays open as long as they take.
EXECUTE_TIMEOUT = 600.0
NOT_OPEN = tr(
    "Proof Studio n'est pas ouvert sur cette machine : ouvre-le, puis redemande.",
    "Proof Studio is not open on this machine: open it, then ask again.",
)
KEPT_IN_THE_MIXER = tr(
    "La proposition est dans le Mixer (F10) : la personne écoute Avant et Après, puis garde ou refuse. Rien "
    "n'est écrit avant.",
    "The suggestion is in the Mixer (F10): the person listens to Before and After, then keeps or discards. "
    "Nothing is written before that.",
)
STILL_TRYING = tr(
    "L'essai à blanc finit dans le Mixer (F10) : la personne y écoute, puis garde ou refuse.",
    "The draft is finishing in the Mixer (F10): the person listens there, then keeps or discards.",
)

INSTRUCTIONS = (
    "Tu pilotes Proof Studio, un logiciel de musique ouvert sur la machine de la personne. Tu lui réponds "
    "en français, brièvement.\n\n"
    "Avant toute modification : lis le projet (lire_projet), puis la table des commandes (commandes). "
    "N'emploie que les types et les champs de cette table, n'en invente aucun ; essaie une liste douteuse "
    "avec essayer avant de l'appliquer.\n\n"
    "Les outils d'ici et ceux dont parlent les règles ci-dessous : project.get_state est lire_projet, "
    "clip.get_notes est notes_du_clip, plugins.search est chercher_plugin, plugin.parameters est "
    "parametres_plugin, mix.get_levels est niveaux, gestures.read est gestes, song.read est lire_morceau, "
    "notes.context est contexte_des_notes. Les outils de commande (track.add, note.add, pattern.place…) ne "
    "s'appellent pas un à un : lis leur table avec commandes, puis mets toutes les commandes d'une demande "
    "dans un seul appel à appliquer, qui en fait une seule action de l'historique, un seul Ctrl+Z. essayer "
    "les essaie sans rien changer. stems.separate est separer_un_clip, arrangement.reference est "
    "arranger_comme_la_reference.\n"
    "« Montre-moi », « apprends-moi », « guide-moi » (guide.show) : choses_a_montrer, puis montrer, et "
    "n'applique rien.\n"
    "« Mixe le morceau », ou un son trop faible, trop mou, brouillon dans l'ensemble (mix.start) : "
    "mesurer_le_mix, décide des réglages, puis proposer_un_mix ; Proof les vérifie, les essaie à blanc, et "
    "la personne écoute puis garde ou refuse dans le Mixer. Un seul fader ou un seul effet demandé : "
    "appliquer.\n"
    "« Fais-moi un beat », un morceau entier dans un projet vide : faire_un_beat ; Proof l'écrit par ses "
    "règles. Une prod que la personne veut construire avec toi suit les étapes ci-dessous.\n\n"
    "Proof écrit lui-même dans son panneau ce qui a été fait ; appliquer te le rend aussi. Ce qui retire "
    "beaucoup, Proof le demande à la personne dans sa fenêtre : n'insiste pas si elle refuse.\n\n"
    "Une prod entière, dans l'ordre (chaque étape est un appel à appliquer, essayé d'abord si tu doutes) :\n"
    "1. Les sons : chercher_sons (« kick sombre court », « 808 en la », « hat », « boucle 140 ») dans les "
    "dossiers du navigateur et les sons de Proof. Un dossier que la personne nomme et qui n'y est pas : "
    "ajouter_dossier_de_sons, qu'elle accepte dans Proof ; puis dossiers_de_sons jusqu'à ce que la mesure "
    "finisse. N'emploie que les chemins que chercher_sons rend.\n"
    "2. Le tempo (tempo.set_bpm) et la Direction (direction.set : tonalité, genre).\n"
    "3. Le kit : un pattern (pattern.create), puis pour chaque son un canal sampler (sampler.add, avec son "
    "role : kick, snare, clap, hats, openhat, perc, 808) mis dans le pattern (pattern.add_track). Accorde la "
    "808 sur la tonique (sample.tune target tonique) ; règle un son avec sample.set.\n"
    "4. La batterie : drums.style (trap, drill uk, drill fr, boom bap, afro, pop, lofi, reggaeton) écrit "
    "chaque partie sur le canal de son rôle ; drums.write écrit une ligne à la main (steps en x o - r t ., "
    "grille 1/16 ou 1/16T, ou hits).\n"
    "5. La 808 (notes.write role bass, sur la ligne de la 808 : ses notes suivent la tonalité), les accords "
    "et la mélodie (notes.write, ou pattern.generate), chacun sur un canal à lui ; contexte_des_notes dit "
    "ce qui joue déjà. Une note de 808 qui glisse (le slide de FL) : note.add avec glide vrai, ou "
    "note.set_glide sur des notes lues ; elle ne sonne pas seule, le son d'avant va jusqu'à sa hauteur.\n"
    "6. Le jeu : notes.humanize, comme Ctrl+H.\n"
    "7. Les sections et l'arrangement : un pattern par section (intro, couplet, refrain…), posés dans le "
    "morceau (pattern.place).\n"
    "8. L'analyse : lire_morceau, puis le mix (mesurer_le_mix, proposer_un_mix).\n"
    "Un identifiant donné à un $new:nom plus haut dans la même liste s'emploie partout où la table demande "
    "un identifiant.\n\n"
    "Les règles du copilote de Proof, à suivre de même :\n" + RULES
)

COMMAND_LIST = {
    "type": "array",
    "minItems": 1,
    "description": (
        "Les commandes, dans l'ordre : chacune {type, payload}, type pris dans la table de commandes. Pour "
        "créer quelque chose, donne un identifiant $new:nom ; le même nom dans la liste désigne la même "
        "chose."
    ),
    "items": {
        "type": "object",
        "properties": {"type": {"type": "string"}, "payload": {"type": "object"}},
        "required": ["type", "payload"],
    },
}


def _tool(
    name: str, description: str, properties: dict[str, Any] | None = None, required: list[str] | None = None
):
    schema: dict[str, Any] = {"type": "object", "properties": properties or {}}
    if required:
        schema["required"] = required
    return {"name": name, "description": description, "inputSchema": schema}


TOOLS: list[dict[str, Any]] = [
    _tool(
        "consignes",
        "À lire une fois, avant toute demande : comment piloter Proof (les règles, le nom des outils, un "
        "seul appel à appliquer par demande).",
    ),
    _tool(
        "lire_projet",
        "L'état du projet ouvert dans Proof : pistes, patterns, poses, bus, tempo, direction. Lis consignes "
        "avant ta première demande.",
    ),
    _tool(
        "notes_du_clip",
        "Les notes d'une ligne (clipId de l'état), avec leurs identifiants.",
        {"clipId": {"type": "string"}},
        ["clipId"],
    ),
    _tool(
        "chercher_plugin",
        "Cherche un plugin installé sur la machine par son nom : l'état n'en donne que le nombre.",
        {"query": {"type": "string"}},
        ["query"],
    ),
    _tool(
        "parametres_plugin",
        "Les paramètres qu'un plugin déclare : pluginId d'un plugin du projet, ou format et identifier.",
        {"pluginId": {"type": "string"}, "format": {"type": "string"}, "identifier": {"type": "string"}},
    ),
    _tool(
        "niveaux",
        "Les niveaux mesurés de chaque tranche et du master (dBFS, crête et RMS), pendant la lecture.",
    ),
    _tool(
        "gestes",
        "Ce que F1 montre dans Proof, page par page : les gestes de la main. « Comment je… ? » se répond "
        "d'après eux, avec le geste exact. N'en invente aucun.",
    ),
    _tool("lire_morceau", "Le morceau lu en nombres : sections, rôles, tonalité, ce qui s'entend."),
    _tool(
        "contexte_des_notes",
        "Ce qui joue là où une ligne sonnera : tonalité, accords par mesure, coups du kick.",
        {"clipId": {"type": "string"}, "patternId": {"type": "string"}},
    ),
    _tool("commandes", "La table des commandes de Proof et de leurs champs : ce que appliquer accepte."),
    _tool(
        "chercher_sons",
        "Cherche des sons comme le navigateur de Proof (« kick sombre court », « 808 en la », « boucle "
        "140 ») dans ses dossiers et les sons de Proof : le chemin (pour sampler.add), le rôle, la note "
        "mesurée, la durée, le tempo d'une boucle.",
        {
            "query": {"type": "string", "description": "Les mots de la recherche. Vide : tous les sons."},
            "limit": {"type": "integer", "minimum": 1, "maximum": 100, "description": "20 par défaut."},
        },
    ),
    _tool(
        "dossiers_de_sons",
        "Les dossiers du navigateur de Proof, les sons listés dans chacun, et où en est leur mesure.",
    ),
    _tool(
        "ajouter_dossier_de_sons",
        "Demande à la personne, dans la fenêtre de Proof, d'ajouter un dossier de sons au navigateur. Elle "
        "seule répond ; un refus ne se redemande pas.",
        {"dossier": {"type": "string", "description": "Le chemin complet du dossier."}},
        ["dossier"],
    ),
    _tool(
        "mesurer_le_mix",
        "Mesure le morceau pour le mixer, piste par piste, et rend les nombres, les bornes et les règles du "
        "mixage. Rien n'est changé. Peut prendre une minute. Les axes vont de -1 à 1 : punch (doux ↔ "
        "percutant), focus (voix devant ↔ instru devant), width (serré ↔ large).",
        {axis: {"type": "number", "minimum": -1, "maximum": 1} for axis in ("punch", "focus", "width")},
    ),
    {
        "name": "proposer_un_mix",
        "description": "Propose le mixage décidé d'après mesurer_le_mix : les réglages, chacun avec sa "
        "phrase et ses mesures. Proof refuse ce qui sort des bornes (corrige une fois, rends la proposition "
        "entière), l'essaie à blanc, et la personne l'écoute puis garde ou refuse dans le Mixer.",
        "inputSchema": propose_tool()["input_schema"],
    },
    _tool(
        "separer_un_clip",
        "Sépare un clip audio du projet en quatre stems (voix, batterie, basse, le reste), chacun sur sa "
        "piste à la place du clip. Le calcul tourne en fond, des minutes ; un seul Ctrl+Z.",
        {"clipId": {"type": "string", "description": "audioClips dans l'état du projet."}},
        ["clipId"],
    ),
    _tool(
        "arranger_comme_la_reference",
        "Arrange le morceau comme la référence du projet (panneau Direction), par des règles ; la personne "
        "garde ou refuse dans la toile.",
    ),
    {
        "name": "faire_un_beat",
        "description": "Un morceau entier dans un projet vide, écrit par les règles de Proof d'après ce "
        "plan. Un tempo, une tonalité, un genre dits sont pris tels quels ; le reste, choisis-le. lyrics : "
        "les paroles du refrain, 4 à 8 vers courts en anglais (la seule langue que la voix chante), chaque "
        "mot de plusieurs syllabes coupé par un trait d'union (« Count-ing pa-pers »), jamais celles d'un "
        "artiste. said : une phrase courte en français, ce que tu as compris.",
        "inputSchema": plan_tool()["input_schema"],
    },
    _tool(
        "choses_a_montrer",
        "Ce que Proof sait montrer à l'écran : chaque cible, son geste, ce qu'elle désigne. À lire avant "
        "montrer.",
    ),
    _tool(
        "montrer",
        "« Montre-moi », « apprends-moi », « guide-moi », jamais pour une simple question (gestes y "
        "répond) : Proof met en lumière le vrai contrôle, dit le geste, attend que la personne le "
        "fasse. Une à huit étapes, dans l'ordre : les gestes de ce qu'elle demande, rien après (ni écouter, "
        "ni annuler, si elle ne l'a pas demandé). Tu montres, elle fait : n'applique rien. Si aucune cible "
        "ne fait ce qu'elle demande, dis-le sans appeler cet outil.",
        {
            "steps": {
                "type": "array",
                "minItems": 1,
                "maxItems": 8,
                "items": {
                    "type": "object",
                    "properties": {
                        "target": {"type": "string", "description": "Un id de choses_a_montrer."},
                        "subject": {
                            "type": "string",
                            "description": "Ce que la cible désigne, par son seul nom, tel que l'écran le "
                            "dit (une ligne, un canal, un bloc, un clip, un insert comme « 6 Lead », une "
                            "page) : « Intro », jamais « le bloc Intro (mesure 5) ». Vide, Proof choisit.",
                        },
                        "phrase": {"type": "string", "description": "L'étape, courte, à l'impératif."},
                    },
                    "required": ["target", "phrase"],
                },
            },
            "plan": {"type": "string", "description": "Au-delà de huit étapes : les chapitres suivants."},
        },
        ["steps"],
    ),
    _tool(
        "essayer",
        "Essaie une liste de commandes sur une copie du projet, sans rien changer : dit la refusée.",
        {"commandes": COMMAND_LIST},
        ["commandes"],
    ),
    _tool(
        "appliquer",
        (
            "Applique toutes les commandes d'une demande de la personne en une seule action de "
            "l'historique : "
            "un seul Ctrl+Z la défait. Tout ou rien : une commande refusée, rien n'est appliqué. Rend ce que "
            "Proof a fait, et les identifiants donnés aux $new:."
        ),
        {
            "demande": {"type": "string", "description": "La demande de la personne, en une phrase courte."},
            "commandes": COMMAND_LIST,
        },
        ["demande", "commandes"],
    ),
]

READS = {
    "lire_projet": "state.get",
    "notes_du_clip": "clip.notes",
    "chercher_plugin": "plugins.find",
    "parametres_plugin": "plugin.parameters",
    "niveaux": "mix.levels",
    "gestes": "gestures.list",
    "lire_morceau": "song.read",
    "contexte_des_notes": "notes.context",
    "commandes": "tools.list",
    "chercher_sons": "samples.search",
    "dossiers_de_sons": "samples.folders",
    "choses_a_montrer": "guide.targets",
}
# A folder waits for the person's answer in Proof's window, as a removal does.
ADD_FOLDER_TIMEOUT = 600.0
# A mix is measured, then tried: two renders of the song, asked after every half second. A tool answers within
# MIX_WAIT whatever happens, since a client gives up on a long one: past it, it says to ask again.
MIX_POLL = 0.5
MIX_WAIT = 40.0


# A client puts an answer that is too long in a file, or cuts it, and the AI of Proof's terminal may open no
# file: the table of the commands (58 KB as schemas) never reached it, and it guessed them (seen
# at the bench). The table is told in lines, a third of that; what the project's size decides is
# announced to Claude Code by this annotation, the most it takes.
LONG_ANSWER = {"anthropic/maxResultSizeChars": 500_000}
# What the schemas repeat on each identifier (core/domain/src/copilot/Tools.cpp), said once at the head.
REPEATED = (
    " Celui de l'état, ou le $new:nom d'une chose créée plus haut dans la même liste.",
    " Écrivez un nom court précédé de $new:, par exemple $new:basse. Le même nom dans la même requête "
    "désigne la même chose.",
)
TABLE_HEAD = (
    "Une commande par ligne : type {champs du payload} : ce qu'elle fait. « ? » : champ facultatif. "
    "« id » : l'identifiant lu dans l'état, ou le $new:nom d'une chose créée plus haut dans la même liste. "
    "« $new » : la chose que la commande crée, un $new:nom que tu choisis, en minuscules, sans accent ni "
    "espace (lettres, chiffres, - et _ ; 32 au plus)."
)
ENGLISH_TABLE_HEAD = (
    "One command per line: type {fields of the payload} : what it does, in French. “?”: optional field. "
    "“id”: the identifier read in the state, or the $new:name of a thing created higher in the same list. "
    "“$new”: the thing the command creates, a $new:name you choose, in lower case, without accents or "
    "spaces (letters, digits, - and _; 32 at most)."
)
TYPES = {"string": "texte", "number": "nombre", "integer": "entier", "boolean": "vrai/faux"}
ENGLISH_TYPES = {"string": "text", "number": "number", "integer": "integer", "boolean": "true/false"}


def _shape(schema: dict[str, Any]) -> str:
    """One field's type, in a few characters: `nombre -100..6`, `id`, `[{…}]`, `melody|bass|chords`."""
    if schema.get("enum"):
        return "|".join("null" if one is None else str(one) for one in schema["enum"])
    kind = schema.get("type")
    if kind == "object":
        needed = schema.get("required", [])
        fields = [
            _field(name, one, name in needed)
            for name, one in sorted(
                schema.get("properties", {}).items(),
                key=lambda pair: needed.index(pair[0]) if pair[0] in needed else len(needed),
            )
        ]
        return "{" + ", ".join(fields) + "}"
    if kind == "array":
        many = f" x{schema['minItems']}" if schema.get("minItems") == schema.get("maxItems", 0) else ""
        return "[" + _shape(schema.get("items", {})) + many + "]"
    if "$new:" in str(schema.get("pattern", "")):
        return "$new" if REPEATED[1] in str(schema.get("description", "")) else "id"
    shape = (ENGLISH_TYPES if english() else TYPES).get(str(kind), tr("valeur", "value"))
    if "minimum" in schema or "maximum" in schema:
        shape += " " + "..".join(
            f"{schema[end]:g}" if end in schema else "" for end in ("minimum", "maximum")
        )
    return shape


def _field(name: str, schema: dict[str, Any], needed: bool) -> str:
    said = str(schema.get("description", ""))
    for sentence in REPEATED:
        said = said.replace(sentence, "")
    shape = _shape(schema)
    if shape in ("id", "$new") and re.fullmatch(r"Identifiant [^.,:]*\.?", said):
        said = ""  # « trackId: id (Identifiant de la piste.) » says it twice
    return f"{name}{'' if needed else '?'}: {shape}{f' ({said.strip()})' if said.strip() else ''}"


def table_told(table: Any) -> Any:
    """Proof's table of commands, a line each; as it came when it is not one."""
    if not isinstance(table, list):
        return table
    lines = [f"{one['name']} {_shape(one.get('input_schema', {}))} : {one['description']}" for one in table]
    return "\n".join([tr(TABLE_HEAD, ENGLISH_TABLE_HEAD), "", *lines])


class ToolFailure(Exception):
    """Said to the client as the tool's result, with isError: nothing was changed."""


def door_file() -> Path:
    given = os.environ.get(FILE_VARIABLE, "").strip()
    if given:
        return Path(given)
    return Path(os.environ.get("LOCALAPPDATA", str(Path.home()))) / "DAW IA" / "mcp.json"


class Door:
    """The link to the open Proof, made when the client starts (in Proof's terminal) or at the first
    tool, and again when Proof was closed and
    reopened."""

    def __init__(self, file: Path | None = None, terminal: str | None = None) -> None:
        self._file = file
        self._terminal = os.environ.get(TERMINAL_VARIABLE, "") if terminal is None else terminal
        self.client = UNKNOWN_CLIENT  # set by initialize
        self._peer: Peer | None = None
        self._lock = threading.Lock()

    def request(self, method: str, params: dict[str, Any] | None = None, timeout: float = 30.0) -> Any:
        with self._lock:
            peer = self._peer if self._peer is not None and not self._peer.closed else self._connect()
        try:
            return peer.request(method, params or {}, timeout=timeout)
        except RpcError as failure:
            if failure.code == "disconnected":
                with self._lock:
                    self._peer = None
                raise ToolFailure(NOT_OPEN) from failure
            raise ToolFailure(str(failure)) from failure

    def arrive(self) -> None:
        """Tells Proof its terminal's client is there, before any tool; a Proof that is closed is said at the
        first one. A client started elsewhere takes a place at the door (McpDoor.cpp) only when it asks."""
        if not self._terminal:
            return
        with contextlib.suppress(ToolFailure), self._lock:
            if self._peer is None or self._peer.closed:
                self._connect()

    def _connect(self) -> Peer:
        try:
            told = json.loads((self._file or door_file()).read_text(encoding="utf-8"))
            peer = Peer.connect(int(told["port"]))
        except (OSError, ValueError, KeyError, TypeError) as failure:
            raise ToolFailure(NOT_OPEN) from failure
        threading.Thread(target=peer.serve_forever, name="proof", daemon=True).start()
        peer.notify(
            "mcp.hello",
            {"token": str(told.get("token", "")), "client": self.client, "terminal": self._terminal},
        )
        self._peer = peer
        return peer

    def close(self) -> None:
        with self._lock:
            if self._peer is not None:
                self._peer.close()
                self._peer = None


def _commands(arguments: dict[str, Any], minted: dict[str, str]) -> list[dict[str, Any]]:
    given = arguments.get("commandes")
    if not isinstance(given, list) or not given:
        raise ToolFailure(
            tr(
                "commandes : une liste non vide de {type, payload}.",
                "commands: a non-empty list of {type, payload}.",
            )
        )
    commands = []
    for rank, command in enumerate(given, 1):
        if not isinstance(command, dict) or not isinstance(command.get("type"), str):
            raise ToolFailure(
                tr(
                    f"commande {rank} : il faut un type et un payload.",
                    f"command {rank}: it needs a type and a payload.",
                )
            )
        payload = command.get("payload")
        commands.append({"type": command["type"], "payload": resolve_new_ids(payload or {}, minted)})
    return commands


def _checked(door: Door, commands: list[dict[str, Any]]) -> dict[str, Any]:
    verdict = door.request("commands.check", {"commands": commands})
    return verdict if isinstance(verdict, dict) else {"ok": True}


def client_name(info: Any) -> str:
    """The name Proof shows for the client that `initialize` describes; never its raw text."""
    given = str(info.get("name", "")).lower() if isinstance(info, dict) else ""
    return next((shown for part, shown in CLIENT_NAMES if part in given), UNKNOWN_CLIENT)


def _answered(answer: Any) -> dict[str, Any]:
    return answer if isinstance(answer, dict) else {}


def _mix_done(door: Door, until: float) -> dict[str, Any] | None:
    """The end of the measure or of the trial under way, None when it still runs at `until`; ToolFailure when
    it failed or was cancelled."""
    while True:
        told = _answered(door.request("mix.progress"))
        if not told.get("busy"):
            if told.get("failed"):
                raise ToolFailure(
                    tr("Proof : ", "Proof: ")
                    + str(told.get("status") or tr("le mixage a échoué.", "the mix failed."))
                    + tr(" Rien n'est changé.", " Nothing is changed.")
                )
            return told
        if time.monotonic() >= until:
            return None
        time.sleep(MIX_POLL)


def _measured(door: Door, arguments: dict[str, Any]) -> dict[str, Any]:
    """mix.measure until its numbers are there: a song changed meanwhile is measured again."""
    axes = {
        axis: float(arguments[axis])
        for axis in ("punch", "focus", "width")
        if isinstance(arguments.get(axis), int | float)
    }
    until = time.monotonic() + MIX_WAIT
    while True:
        told = _answered(door.request("mix.measure", axes))
        if told.get("byRules"):
            done = _mix_done(door, until)
            suite = KEPT_IN_THE_MIXER if done is not None else STILL_TRYING
            return {"fait_par_les_regles": told.get("says", ""), "suite": suite}
        if told.get("ready"):
            return {
                "regles": (MIXING_PROMPT + tr("", IN_ENGLISH)).replace(
                    PROPOSE_TOOL, tr("proposer_un_mix", "suggest_mix")
                ),
                "mesures": told.get("brief", {}),
            }
        if _mix_done(door, until) is None or time.monotonic() >= until:
            return {
                "en_cours": told.get("status", ""),
                "suite": tr(
                    "Proof mesure encore : rappelle mesurer_le_mix, il reprend où il en est.",
                    "Proof is still measuring: call measure_mix again, it goes on from where it is.",
                ),
            }
        time.sleep(MIX_POLL)


def _proposed(door: Door, arguments: dict[str, Any]) -> dict[str, Any]:
    changes = arguments.get("changes")
    if not isinstance(changes, list) or not changes:
        raise ToolFailure(
            tr("changes : une liste non vide de réglages.", "changes: a non-empty list of settings.")
        )
    told = _answered(door.request("mix.propose", {"who": door.client, "changes": changes}))
    refused = [
        tr(
            f"réglage {item.get('change')} : {item.get('why')}",
            f"setting {item.get('change')}: {item.get('why')}",
        )
        for item in told.get("refusals", [])
        if isinstance(item, dict)
    ]
    if not told.get("accepted"):
        raise ToolFailure(
            tr("Refusé par Proof, rien n'est essayé :\n", "Refused by Proof, nothing is tried:\n")
            + "\n".join(refused)
            + tr(
                "\nCorrige, et rends la proposition entière.",
                "\nCorrect it, and send the whole suggestion again.",
            )
        )
    done = _mix_done(door, time.monotonic() + MIX_WAIT)
    if done is None:
        return {
            "propose": tr("Proof essaie les réglages à blanc.", "Proof is trying the settings as a draft."),
            "suite": STILL_TRYING,
        }
    answer = {"propose": done.get("status", ""), "suite": KEPT_IN_THE_MIXER}
    if done.get("master"):
        answer["master"] = done["master"]
    if refused:
        answer["laisse_de_cote"] = refused
    return answer


def told_instructions() -> str:
    if not english():
        return INSTRUCTIONS
    return anglais.INSTRUCTIONS + RULES.replace(FRENCH_ANSWER, "Tu réponds en anglais, brièvement.")


def call(door: Door, name: str, arguments: dict[str, Any]) -> Any:
    """One tool, answered: what the client reads. ToolFailure: said as an error, nothing changed."""
    if name == "consignes":
        return told_instructions()
    if name in READS:
        params = {
            key: arguments[key]
            for key in ("clipId", "patternId", "query", "pluginId", "format", "identifier")
            if isinstance(arguments.get(key), str) and arguments[key]
        }
        if isinstance(arguments.get("limit"), int):
            params["limit"] = arguments["limit"]
        read = door.request(READS[name], params)
        if name == "commandes":
            return table_told(read)
        return _without_installed(read) if name == "lire_projet" else read

    if name == "ajouter_dossier_de_sons":
        folder = str(arguments.get("dossier", "")).strip()
        if not folder:
            raise ToolFailure(
                tr("dossier : le chemin complet d'un dossier.", "folder: the full path of a folder.")
            )
        return door.request(
            "samples.add_folder", {"folder": folder, "who": door.client}, timeout=ADD_FOLDER_TIMEOUT
        )

    if name == "mesurer_le_mix":
        return _measured(door, arguments)
    if name == "proposer_un_mix":
        return _proposed(door, arguments)
    if name == "separer_un_clip":
        return door.request("stems.separate", {"clipId": str(arguments.get("clipId", ""))})
    if name == "arranger_comme_la_reference":
        return door.request("arrangement.reference")
    if name == "montrer":
        return door.request("guide.show", arguments)
    if name == "faire_un_beat":
        plan = checked(arguments)
        outcome = _answered(door.request(BEAT_METHOD, plan, timeout=60.0))
        if not outcome.get("made"):
            raise ToolFailure(
                str(
                    outcome.get("said")
                    or tr("Le beat n'a pas pu s'écrire.", "The beat could not be written.")
                )
            )
        told = {
            "fait": outcome.get("said", ""),
            "suite": tr("Sa carte est dans le panneau Proof.", "Its card is in the Proof panel."),
        }
        return {**told, "pas_suivi": plan["notes"]} if plan["notes"] else told

    if name == "essayer":
        commands = _commands(arguments, {})
        verdict = _checked(door, commands)
        if verdict.get("ok", True):
            told = [line for line in verdict.get("told", []) if isinstance(line, str)]
            if told:
                return {
                    "ok": True,
                    "message": tr(
                        "Proof accepterait ces commandes. Rien n'a été changé.",
                        "Proof would accept these commands. Nothing was changed.",
                    ),
                    "dit": told,
                }
            return {
                "ok": True,
                "message": tr(
                    "Proof accepterait ces commandes. Rien n'a été changé.",
                    "Proof would accept these commands. Nothing was changed.",
                ),
            }
        return {
            "ok": False,
            "refus": verdict.get("message", ""),
            "rien": tr("Rien n'a été changé.", "Nothing was changed."),
        }

    if name == "appliquer":
        request = str(arguments.get("demande", "")).strip()
        if not request:
            raise ToolFailure(
                tr(
                    "demande : la demande de la personne, en une phrase.",
                    "request: what the person asked, in one sentence.",
                )
            )
        minted: dict[str, str] = {}
        commands = _commands(arguments, minted)
        verdict = _checked(door, commands)
        if not verdict.get("ok", True):
            raise ToolFailure(
                tr(
                    f"Refusé par Proof, rien n'est appliqué : {verdict.get('message', '')}",
                    f"Refused by Proof, nothing is applied: {verdict.get('message', '')}",
                )
            )
        params: dict[str, Any] = {
            "label": _label(f"{door.client}{tr(' : ', ': ')}{request}"),
            "commands": commands,
        }
        state = door.request("state.get")
        if isinstance(state, dict) and (asked := removals.too_much(commands, state)):
            params["confirm"] = asked.split(tr(" Je le fais ?", " Shall I do it?"))[0]
        outcome = door.request("commands.execute", params, timeout=EXECUTE_TIMEOUT)
        outcome = outcome if isinstance(outcome, dict) else {}
        answer: dict[str, Any] = {
            "fait": outcome.get("said", tr("C'est fait.", "Done.")),
            "identifiants": {name.removeprefix("$new:"): minted[name] for name in minted},
        }
        # Nothing applied (a sound already on its note): no group, nothing to undo.
        if outcome.get("groupId"):
            answer["groupId"] = outcome["groupId"]
            answer["annuler"] = tr(
                "Ctrl+Z dans Proof défait toute cette demande.", "Ctrl+Z in Proof undoes this whole request."
            )
        return answer

    raise ToolFailure(tr(f"outil inconnu : {name}", f"unknown tool: {name}"))


def _answer(identifier: Any, result: Any = None, error: dict[str, Any] | None = None) -> dict[str, Any]:
    message: dict[str, Any] = {"jsonrpc": "2.0", "id": identifier}
    if error is not None:
        message["error"] = error
    else:
        message["result"] = result
    return message


def handle(door: Door, message: dict[str, Any]) -> dict[str, Any] | None:
    """One message of the client, answered; None for a notification."""
    method = message.get("method")
    identifier = message.get("id")
    params = message.get("params") if isinstance(message.get("params"), dict) else {}
    if identifier is None:
        return None  # notifications/initialized, notifications/cancelled: nothing to answer

    if method == "initialize":
        door.client = client_name(params.get("clientInfo"))
        door.arrive()
        asked = params.get("protocolVersion")
        return _answer(
            identifier,
            {
                "protocolVersion": asked if asked in PROTOCOL_VERSIONS else PROTOCOL_VERSIONS[0],
                "capabilities": {"tools": {}},
                "serverInfo": {"name": "proof-studio", "version": __version__},
                "instructions": told_instructions(),
            },
        )
    if method == "ping":
        return _answer(identifier, {})
    if method == "tools/list":
        told = [one | {"_meta": LONG_ANSWER} if one["name"] in READS else one for one in TOOLS]
        if english():
            told = [anglais.tool(one) for one in told]
        return _answer(identifier, {"tools": told})
    if method == "tools/call":
        name = str(params.get("name", ""))
        arguments = params.get("arguments") if isinstance(params.get("arguments"), dict) else {}
        try:
            if english():
                arguments = anglais.arguments(arguments)
                content = anglais.answer(call(door, anglais.FRENCH_NAMES.get(name, name), arguments))
            else:
                content = call(door, name, arguments)
            failed = False
        except ToolFailure as failure:
            content, failed = str(failure), True
        text = (
            content
            if isinstance(content, str)
            else json.dumps(content, ensure_ascii=False, separators=(",", ":"))
        )
        return _answer(identifier, {"content": [{"type": "text", "text": text}], "isError": failed})
    return _answer(
        identifier,
        error={"code": -32601, "message": tr(f"méthode inconnue : {method}", f"unknown method: {method}")},
    )


def serve(door: Door, given: TextIO, told: Any) -> None:
    """Reads the client's lines until its end, answers each in turn on `told` (bytes)."""
    for line in given:
        line = line.strip()
        if not line:
            continue
        try:
            message = json.loads(line)
        except json.JSONDecodeError:
            continue
        if not isinstance(message, dict):
            continue
        answered = handle(door, message)
        if answered is not None:
            told.write((json.dumps(answered, ensure_ascii=False) + "\n").encode("utf-8"))
            told.flush()


def run() -> int:
    door = Door()
    try:
        serve(door, open(sys.stdin.fileno(), encoding="utf-8", closefd=False), sys.stdout.buffer)
    finally:
        door.close()
    return 0
