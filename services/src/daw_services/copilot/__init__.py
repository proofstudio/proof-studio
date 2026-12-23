# SPDX-License-Identifier: AGPL-3.0-only
# Copyright (C) 2026 Samy B and contributors

"""The copilot: one request typed in French becomes one history entry in the DAW.

What it is not: it holds no state of the project, it invents no command type, it
has no privilege. It reads what the DAW shows, calls the tools the DAW declares,
and the DAW refuses a bad payload from it exactly as it would from a button. All
it keeps is the last few sentences said, in words, for as long as its process
lives: another project is another process.

The turn, in order:

  1. the model is given the project summary, the tools, and the request
  2. its read calls are answered at once, because reading changes nothing
  3. its command calls are staged, never applied one by one
  4. after each turn, the DAW tries what is staged on a copy of the project
     (commands.check); a call it refuses is taken back out and the model is
     told why, so it can correct it in the same request
  5. when it stops talking, the staged commands go to the DAW as one group

Step 3 is the whole point. A command applied the moment the model asked for it
would leave a project half changed the day the second command is refused, and
"add a Bass track and put Vital on it" would leave a Bass track with nothing on
it. One group, applied by the DAW, all or nothing.
"""

from __future__ import annotations

import json
import os
import re
import secrets
import time
from dataclasses import dataclass, field
from typing import Any

from daw_services.copilot import beat, removals, simple
from daw_services.copilot.composing import COMPOSING, TRANSLATION_RULES
from daw_services.copilot.mixing import MIX_MODEL, Mixer
from daw_services.copilot.remark import Remarker
from daw_services.copilot.words import WORDS_MODEL, WordsReader
from daw_services.ia_provider import (
    DEFAULT_MODEL,
    AnthropicProvider,
    IAProvider,
    ProviderUnavailable,
    ToolCall,
    Usage,
    give_key,
)
from daw_services.langue import tr
from daw_services.rpc import Peer, RpcError

# A long request spends one turn per few calls. Past it, the DAW says it may not be finished.
MAX_TURNS = 16
LABEL_BYTES = 120
# What it remembers of the conversation, so that « sur les accords » answers its
# own question. Sentences only: the project it reads again at each request.
MEMORY_EXCHANGES = 4
# What asks to be shown, not done (the system prompt's « Montre-moi… », « apprends-moi… », « guide-moi… »).
SHOWING = re.compile(r"(montre|apprends|guide)[ -]?moi\b|(show|teach|guide) me\b")
SHOW_MODEL = "claude-sonnet-5"
MEMORY_CHARACTERS = 300
NEW_ID_PATTERN = re.compile(r"^\$new:[a-z0-9_-]{1,32}$")
CROCKFORD = "0123456789ABCDEFGHJKMNPQRSTVWXYZ"

RULES = f"""Tu pilotes un logiciel de musique. Tu réponds en français, brièvement.

Ce que tu peux faire :
- lire l'état du projet, les notes d'un clip, les plugins installés ;
- mesurer les niveaux de chaque piste et du master (mix.get_levels) ;
- lire les gestes de Proof, ce que F1 montre page par page (gestures.read) ;
- montrer à l'utilisateur comment faire, sans rien faire à sa place (guide.show) ;
- lancer le mixage par Proof (mix.start) : il mesure, propose, et l'utilisateur
  écoute avant/après puis garde ou refuse — rien n'est écrit avant ;
- séparer un clip audio en stems (stems.separate) : voix, batterie, basse et le
  reste, sur quatre pistes, à la place du clip ; le calcul prend des minutes ;
- arranger le morceau comme la référence (arrangement.reference) : des règles
  posent les patterns sur les sections de la référence ; l'utilisateur écoute,
  puis garde ou refuse dans la toile ;
- demander des modifications en appelant les outils de commande.

Règles :
- Une question sur ce que la main fait dans Proof (un geste, une touche, un
  raccourci) : lis les gestes (gestures.read) et réponds d'après eux, sans
  rien changer au projet. S'ils n'en disent rien, dis-le : n'invente aucun geste.
- « Montre-moi… », « apprends-moi… », « guide-moi… » : l'utilisateur veut
  apprendre à le faire lui-même. Appelle guide.show, une à huit étapes prises
  dans ses cibles, chacune une phrase courte à l'impératif, et n'appelle aucun
  outil de commande : tu montres, il fait. Si aucune cible ne fait ce qu'il
  demande, dis-le en une phrase sans appeler guide.show : n'invente aucun geste.
  N'appelle guide.show que si l'utilisateur demande qu'on lui montre : une
  demande que tu ne peux pas faire, dis que tu ne peux pas, et nomme le geste.
  Au-delà de huit étapes, montre le premier chapitre et dis les suivants (plan).
- Une requête de l'utilisateur donne une seule action dans son historique.
  Appelle tous les outils nécessaires dans le même tour, même s'il y en a
  beaucoup : déplacer cinquante blocs, c'est cinquante appels dans ce tour.
- Les volumes sont absolus : pour « monte de 3 dB », lis le volume actuel et
  envoie la somme.
- Pour créer quelque chose, donne un identifiant de la forme $new:nom. Le même
  nom dans la même requête désigne la même chose.
- Le contenu vit dans des patterns. Un pattern porte une ligne par piste et
  une longueur ; un placement dit où ce pattern se joue. Une note s'écrit dans
  une ligne, jamais sur une piste directement.
- Écrire sur une seule piste : clip.create_midi fait le pattern, la ligne et
  le placement d'un coup, et rend le clipId que note.add attend. Sur plusieurs
  pistes : pattern.create, pattern.place, puis un pattern.add_track par piste.
- Écrire dans un pattern qui existe déjà : prends le clipId de la ligne de
  cette piste dans l'état. Si elle n'y est pas, ouvre-la avec pattern.add_track.
- Un pattern posé huit fois se modifie une seule fois : les notes sont dans le
  pattern, jamais dans les placements. N'écris jamais la même note plusieurs
  fois pour couvrir plusieurs placements.
- Les patterns sont numérotés par leur rang (champ rank) : « le pattern 2 »
  est celui de rang 2, et label est le nom que l'utilisateur voit.
- La playlist est faite de placements. Répéter un pattern N fois, c'est N
  pattern.place du même pattern, bout à bout : le k-ième commence à
  début + k × lengthBeats. Ne crée jamais un nouveau pattern pour répéter.
  « À la suite » commence à arrangementEndBeats. placement.move déplace une
  pose, placement.remove en retire une ; aucune des deux ne touche aux notes.
- La playlist a des lignes libres, comme FL : on y range les blocs, elles ne
  sonnent pas. Une pose sans laneId est sur la ligne de son pattern, dont
  l'identifiant est celui du pattern. lane.create, lane.rename, lane.move et
  lane.remove éditent les lignes ; placement.move et audio.move prennent un
  laneId pour changer un bloc de ligne. Ranger un projet, c'est nommer des
  lignes et y déplacer des blocs, jamais changer une note.
- Les positions des outils et de l'état sont en temps (beats), à 4 temps par
  mesure. À l'utilisateur, parle en mesures, comptées depuis 1 : le temps t
  est la mesure t / 4 + 1. Le temps 128 est la mesure 33, jamais « la mesure
  128 ». Utilise « temps » seulement pour une position qui tombe dans une
  mesure.
- Pour écrire de la musique (des accords, une mélodie, une basse, un rythme),
  appelle pattern.generate sur la ligne où elle doit aller, une fois par ligne.
  Le générateur du DAW écrit des notes justes, répétées selon une forme, dans
  le style appris de l'utilisateur. Dis dans ta phrase finale ce que tu as
  choisi. N'utilise note.add que pour des notes que l'utilisateur dicte une à
  une.
- {TRANSLATION_RULES}
- La ligne doit exister avant pattern.generate : crée-la dans la même requête
  (clip.create_midi, ou pattern.add_track) et donne son $new: comme clipId.
- Le générateur change d'accord à chaque mesure : sur une mesure, il n'y a
  qu'un accord. Des accords, une basse ou une mélodie se demandent sur une
  progression : quatre mesures (16 temps en 4/4) sauf si l'utilisateur dit
  une autre longueur. Un clip.create_midi pour cela a lengthBeats 16 ; un
  pattern existant plus court s'allonge d'abord avec pattern.set_length, dans
  la même requête. Ne raccourcis jamais un pattern pour cela.
- Un instrument se charge avec track.add puis plugin.insert sur cette piste ;
  cherche d'abord le plugin (plugins.search) pour son identifiant exact. Un
  piano, ou un instrument demandé sans nom de plugin : le piano de Proof
  (format internal, identifier daw.piano), toujours là, sans recherche.
- Un effet (égaliseur, compresseur, réverbération...) se pose sur l'insert
  d'un canal (le bus où il sort) ou sur le master, jamais sur le canal
  lui-même. Un canal qui sort au master reçoit d'abord son insert : bus.add
  à son nom, puis track.set_output vers ce bus, dans la même requête.
- Un paramètre d'un plugin VST3 ou CLAP se nomme par son identifiant, jamais
  par le nom qu'on lit à l'écran : lis-les d'abord avec plugin.parameters
  (pluginId d'un plugin du projet, ou format et identifier d'un plugin que tu
  insères dans la même requête). Sa valeur va de 0 à 1 : « le mix à 0 » vaut
  0, « à 30 % » vaut 0.3. Ne dis jamais avoir réglé un paramètre que tu n'as
  pas trouvé.
- Si un appel est refusé par le DAW, le résultat de l'outil le dit : corrige
  cet appel et renvoie-le. Les autres restent en attente.
- track.set_channel_pitch règle la hauteur d'un canal dans le channel rack. Il
  ne change aucune note déjà écrite.
- Pour quantifier ou transposer, lis d'abord les notes du clip : il faut leurs
  identifiants.
- Le mixage : chaque piste va au master, ou dans un bus (track.set_output). Un
  bus est une tranche sans contenu, créée par bus.add ; les envois
  (track.set_send) en prennent une partie après le fader, pour une réverbe
  partagée par exemple. Les bus et le master se règlent avec les commandes des
  pistes (volume, pan, coupure, plugins), en donnant leur identifiant comme
  trackId : busId pour un bus, master.trackId pour le master. track.set_solo
  met en solo, sans toucher à la coupure.
- Un canal est une piste de l'état, une entrée du rack. « Les canaux » ne
  comprend ni les inserts (les bus de l'état) ni le master, sauf s'ils sont nommés.
- Les niveaux sont mesurés sur ce qui sonne, pendant les 300 dernières
  millisecondes : à l'arrêt, tout est à -100 dB. Ce sont des dBFS, crête et
  RMS ; over dit qu'une crête a atteint 0 dBFS. Ne déduis jamais un niveau
  d'un volume : mesure-le.
- Si la demande est ambiguë ou hors de ta portée, dis-le en une phrase et
  n'appelle aucun outil de commande. Ne devine pas. Si elle se contredit,
  demande laquelle des deux choses la personne veut."""

# A request that shows (« montre-moi… ») keeps the ending it was judged with: the short answers
# below cost Montre-moi five of its twenty requests at the bench.
SHOW_PROMPT = RULES + "\n- Termine par une phrase courte qui dit ce que tu as fait."

SYSTEM_PROMPT = (
    RULES
    + """
- Ta réponse se lit dans un panneau étroit, en texte brut : ni gras, ni
  titre, ni liste, ni tableau, aucun « ** », « # » ou tiret en début de ligne.
- Sous ta réponse, Proof écrit lui-même « Fait : … » avec chaque changement
  appliqué, et « Pas fait : … » avec ce qu'il a refusé : ne les redis pas.
  Après une action, une seule phrase de vingt mots au plus : ce que tu as
  choisi quand tu avais un choix, sinon ce que tu as fait, en bref.
- Une question, une aide ou une lecture du morceau : trois phrases courtes au
  plus, le plus important d'abord. Un geste se dit avec ses mots exacts."""
)

# The model writes the notes: while the DAW
# offers notes.write, the paragraph of the rules' generator gives way to this one, the one kept by ear in a
# blind listening, drums left to the generator. The DAW no longer offering the tool gives the rules
# back, their prompt byte for byte.
NOTES_TOOL = "notes.write"
NOTES_CONTEXT = "notes.context"
GENERATOR_TOOL = "pattern.generate"
NOTES_RULES = f"""- Pour écrire une mélodie, une basse ou des accords, tu composes toi-même et
  tu écris les notes avec notes.write : toute la ligne en un seul appel, un
  appel par ligne. Compose comme un bon beatmaker qui a une idée, jamais comme
  un exercice :
  · Lis d'abord ce qui joue déjà (notes.context) : la tonalité, l'accord de
    chaque mesure, les coups du kick, les lignes qui jouent. Ce que tu écris va
    avec, mesure par mesure, même quand les accords sont dans un autre pattern.
{COMPOSING}  Quatre mesures (16 temps en 4/4) sauf si l'utilisateur dit une autre longueur :
  un clip.create_midi pour cela a lengthBeats 16 ; Proof allonge lui-même un
  pattern plus court jusqu'à ta dernière note. Ne raccourcis jamais un pattern.
  La ligne doit exister : crée-la dans la même requête (clip.create_midi, ou
  pattern.add_track) et donne son $new: comme clipId.
  Dans ta phrase finale, dis ce que tu as écrit et rien d'autre : la tonalité
  et le nombre de mesures sont ceux de tes notes.
- Une batterie ou un rythme : pattern.generate avec role rhythm sur sa ligne,
  une fois par ligne ; le générateur de Proof l'écrit. N'utilise note.add que
  pour des notes que l'utilisateur dicte une à une.
- Composer, c'est pour une ligne qu'on te demande d'écrire ou de refaire. Un son
  trop faible, trop mou ou brouillon se règle au mixage (volume, effets) : les
  notes et leurs vélocités ne bougent pas.
- {TRANSLATION_RULES}
"""


FRENCH_ANSWER = "Tu réponds en français, brièvement."
ENGLISH_ANSWER = (
    "Tu réponds en anglais, brièvement, avec les mots de l'écran : la toile est « the Canvas », une ligne "
    "« a track », un canal « a channel », un bloc « a clip », le navigateur « the Browser », « Garder » "
    "« Keep », « Refuser » « Discard », « à blanc » « as a draft »."
)


def answering(prompt: str) -> str:
    """The prompt, to the byte in French; the same with the answer asked for in English otherwise."""
    return tr(prompt, prompt.replace(FRENCH_ANSWER, ENGLISH_ANSWER))


def _writing(prompt: str) -> str:
    """`prompt` for a copilot that writes the notes itself: the generator's paragraphs give way."""
    start = prompt.index("- Pour écrire de la musique")
    end = prompt.index("- Un instrument se charge")
    return prompt[:start] + NOTES_RULES + prompt[end:]


NOTES_PROMPT = _writing(SYSTEM_PROMPT)
# Said in place of the model's sentence when its notes did not hold and the rules wrote the line: Proof is
# not left with nothing, and says so. The notes' bench reads « par les règles ».
FELL_BACK = tr(
    "Mes notes n'ont pas passé la vérification de Proof : cette ligne est écrite par les règles.",
    "My notes did not pass Proof's check: this line is written by Proof's rules.",
)
# The same when the model fell silent with a line open.
FELL_SILENT = tr(
    "Le modèle n'a pas répondu jusqu'au bout : cette ligne est écrite par les règles.",
    "The model did not answer to the end: this line is written by Proof's rules.",
)


def new_ulid() -> str:
    """A ULID, the way the DAW writes them: 48 bits of time, 80 random bits."""
    value = (int(time.time() * 1000) << 80) | secrets.randbits(80)
    text = ""
    for _ in range(26):
        text = CROCKFORD[value & 0x1F] + text
        value >>= 5

    return text


def resolve_new_ids(payload: Any, minted: dict[str, str]) -> Any:
    """Replaces every $new:name by a real identifier, the same one for one name.

    The rule the DAW keeps does not move: the caller supplies the identifier of
    what it creates. This is the caller, writing it. A model asked to invent
    twenty-six characters of Crockford base32 writes payloads the domain
    refuses, and there is nothing to learn from that refusal.
    """
    if isinstance(payload, dict):
        return {key: resolve_new_ids(value, minted) for key, value in payload.items()}

    if isinstance(payload, list):
        return [resolve_new_ids(item, minted) for item in payload]

    if isinstance(payload, str) and NEW_ID_PATTERN.match(payload):
        return minted.setdefault(payload, new_ulid())

    return payload


# --- the tools that only read ----------------------------------------------

READ_TOOLS: list[dict[str, Any]] = [
    {
        "name": "project.get_state",
        "description": (
            "Relit l'état du projet : tempo, pistes, patterns, lignes et placements, plugins, transport."
        ),
        "input_schema": {"type": "object", "properties": {}, "additionalProperties": False},
    },
    {
        "name": "clip.get_notes",
        "description": (
            "Les notes d'un clip, avec leurs identifiants. Nécessaire avant de quantifier ou de transposer."
        ),
        "input_schema": {
            "type": "object",
            "properties": {"clipId": {"type": "string", "description": "Identifiant du clip."}},
            "required": ["clipId"],
            "additionalProperties": False,
        },
    },
    {
        "name": "plugins.search",
        "description": "Cherche un plugin installé par son nom : l'état n'en donne que le nombre.",
        "input_schema": {
            "type": "object",
            "properties": {"query": {"type": "string", "description": "Un morceau du nom."}},
            "required": ["query"],
            "additionalProperties": False,
        },
    },
]

READ_TOOLS.append(
    {
        "name": "plugin.parameters",
        "description": (
            "Les paramètres d'un plugin VST3 ou CLAP : l'identifiant que plugin.set_parameter attend "
            "et le nom que le plugin affiche. Donne pluginId pour un plugin du projet, ou format et "
            "identifier (tels que la liste des plugins les donne) pour un plugin pas encore inséré."
        ),
        "input_schema": {
            "type": "object",
            "properties": {
                "pluginId": {"type": "string"},
                "format": {"type": "string"},
                "identifier": {"type": "string"},
            },
            "additionalProperties": False,
        },
    }
)

READ_TOOLS.append(
    {
        "name": "mix.get_levels",
        "description": (
            "Mesure ce qui sonne maintenant : crête et RMS en dBFS, gauche, droite et ensemble, "
            "pour chaque piste et pour le master, sur les 300 dernières millisecondes. "
            "over indique une crête à 0 dBFS ou plus."
        ),
        "input_schema": {"type": "object", "properties": {}, "additionalProperties": False},
    }
)

READ_TOOLS.append(
    {
        "name": "mix.start",
        "description": (
            "Lance le mixage par Proof de tout le morceau : mesure, proposition, vérification. "
            "Rien n'est écrit : la proposition s'affiche dans la console de mixage, l'utilisateur "
            "l'écoute et la garde ou la refuse. Pour « mixe le morceau », appelle cet outil plutôt "
            "que des volumes un par un. Les axes vont de -1 à 1 : punch (doux ↔ percutant), "
            "focus (chaud ↔ brillant), width (serré ↔ large) ; 0 par défaut."
        ),
        "input_schema": {
            "type": "object",
            "properties": {
                "punch": {"type": "number", "minimum": -1, "maximum": 1},
                "focus": {"type": "number", "minimum": -1, "maximum": 1},
                "width": {"type": "number", "minimum": -1, "maximum": 1},
            },
            "additionalProperties": False,
        },
    }
)

READ_TOOLS.append(
    {
        "name": "arrangement.reference",
        "description": (
            "Arrange le morceau comme la référence du projet (panneau Direction) : chaque pattern de "
            "batterie, de basse ou d'accords est posé sur les sections où son stem joue dans la "
            "référence ; une section bien plus calme garde la moitié de ses patterns. Des règles, "
            "pas un modèle. L'arrangement est écrit en une entrée d'historique et joue aussitôt ; "
            "l'utilisateur le garde ou le refuse dans la toile. Rien à donner. La réponse dit les "
            "sections posées, ou pourquoi rien ne l'a été."
        ),
        "input_schema": {"type": "object", "properties": {}, "additionalProperties": False},
    }
)

READ_TOOLS.append(
    {
        "name": "stems.separate",
        "description": (
            "Sépare un clip audio du projet en quatre stems — voix, batterie, basse, le reste — "
            "posés chacun sur sa piste à la place du clip, en une seule entrée d'historique. "
            "Le calcul tourne en fond ; la toile montre sa progression et l'utilisateur peut "
            "l'annuler. clipId est l'identifiant du clip audio (audioClips dans l'état du projet)."
        ),
        "input_schema": {
            "type": "object",
            "properties": {
                "clipId": {"type": "string"},
            },
            "required": ["clipId"],
            "additionalProperties": False,
        },
    }
)

READ_TOOLS.append(
    {
        "name": "gestures.read",
        "description": (
            "Les gestes de Proof Studio tels que F1 les montre, page par page : clics, glissés, touches, "
            "raccourcis, ceux de la version qui tourne. Rien à donner."
        ),
        "input_schema": {"type": "object", "properties": {}, "additionalProperties": False},
    }
)

READ_TOOLS.append(
    {
        "name": "song.read",
        "description": (
            "Lit le morceau en nombres, mesurés par Proof : tempo, mesures, tonalité, forme (sections "
            "et leurs lettres, A B A…), le rôle de chaque canal, ses notes hors de la tonalité et où, "
            "la densité par section, les parties qui manquent ; quand le son a été mesuré, le niveau "
            "de chaque section et de chaque canal tel qu'on l'entend, la crête du master, ce qui se "
            "masque ; la référence de la Direction. findings donne les défauts que Proof est sûr "
            "d'entendre. missing ne nomme que les parties absentes de tout le morceau : une partie qui "
            "se tait dans certaines sections (une mélodie qui n'entre qu'au refrain, une intro sans "
            "batterie) est un choix d'arrangement, jamais un manque ni un défaut, ne la dis pas comme "
            "tel. audio marque un canal ou une section joués par un clip audio : Proof n'en lit que le "
            "niveau, jamais ce qu'il contient ; une section que seuls des clips audio jouent (audio égal "
            "à playing) n'est jamais figée, vide ni sans batterie d'après ses notes, ne la dis pas ainsi. "
            "Pour toute question sur le morceau, appelle cet outil d'abord. Rien à donner."
        ),
        "input_schema": {"type": "object", "properties": {}, "additionalProperties": False},
    }
)

# Offered with notes.write only: what the model composes on.
NOTES_CONTEXT_TOOL: dict[str, Any] = {
    "name": NOTES_CONTEXT,
    "description": (
        "Ce qui joue déjà là où une ligne va sonner, lu par Proof : la tonalité (key), mesure par mesure "
        "les notes qui sonnent, la plus grave (bass) et l'accord (chord), les coups du kick en temps "
        "depuis le début de la plage (kick), les lignes qui jouent (lines) et, pour une ligne nommée, ses "
        "notes d'aujourd'hui (line : [début, durée, hauteur, vélocité]). Lu dans le morceau quand le "
        "pattern y est posé (inSong) : les accords d'un autre pattern posé au même endroit s'entendent. "
        "Appelle-le avant notes.write. clipId : une ligne qui existe et que tu vas réécrire. patternId : "
        "un pattern qui existe et où tu vas ouvrir une ligne. Ne nomme rien de ce que tu crées dans cette "
        "requête : sans identifiant, le morceau depuis son début."
    ),
    "input_schema": {
        "type": "object",
        "properties": {
            "clipId": {"type": "string", "description": "Identifiant d'une ligne de l'état."},
            "patternId": {"type": "string", "description": "Identifiant d'un pattern de l'état."},
        },
        "additionalProperties": False,
    },
}

GUIDE_TOOL = "guide.show"
READ_TOOL_NAMES = {tool["name"] for tool in READ_TOOLS} | {GUIDE_TOOL, NOTES_CONTEXT}


def guide_tool(targets: list[dict[str, Any]]) -> dict[str, Any]:
    """« Montre-moi »: the tool, its targets the DAW's own table, read once."""
    lines = []
    for target in targets:
        subject = f" ; sujet : {target['subject']}" if target.get("subject") else ""
        lines.append(f"- {target['id']} : {target['what']} (geste : {target['gesture']}{subject})")
    return {
        "name": GUIDE_TOOL,
        "description": (
            "Montre à l'utilisateur comment faire, sans rien faire à sa place : Proof met en lumière le "
            "vrai contrôle, dit le geste de F1, attend qu'il le fasse, puis passe à l'étape suivante. "
            "Une étape est une de ces cibles, dans l'ordre où il les fera :\n"
            + "\n".join(lines)
            + "\nsubject nomme ce que la cible désigne, tel que l'écran le dit (le nom d'une ligne, d'un "
            "canal, d'un bloc, d'un insert comme « 6 Lead », ou une page) ; vide, Proof choisit."
        ),
        "input_schema": {
            "type": "object",
            "properties": {
                "steps": {
                    "type": "array",
                    "minItems": 1,
                    "maxItems": 8,
                    "items": {
                        "type": "object",
                        "properties": {
                            "target": {"type": "string", "enum": [target["id"] for target in targets]},
                            "subject": {"type": "string"},
                            "phrase": {"type": "string", "description": "L'étape, à l'impératif."},
                        },
                        "required": ["target", "phrase"],
                        "additionalProperties": False,
                    },
                },
                "plan": {"type": "string", "description": "Au-delà de huit étapes : les chapitres suivants."},
            },
            "required": ["steps"],
            "additionalProperties": False,
        },
    }


@dataclass
class Answer:
    """What one request produced."""

    text: str
    usage: Usage = field(default_factory=Usage)
    group_id: str = ""
    command_ids: list[str] = field(default_factory=list)
    failed: bool = False
    # What the DAW refused and the model did not send again: the
    # DAW says it under the model's sentence, with what it applied.
    refused: list[str] = field(default_factory=list)
    out_of_turns: bool = False
    # Done without the model (simple.py): the DAW says it cost nothing.
    simple: bool = False

    def as_dict(self) -> dict[str, Any]:
        return {
            "text": self.text,
            "usage": self.usage.as_dict(),
            "groupId": self.group_id,
            "commandIds": self.command_ids,
            "failed": self.failed,
            "refused": self.refused,
            "outOfTurns": self.out_of_turns,
            "simple": self.simple,
        }


class Agent:
    """One request in, one answer out. Holds no project state, only what was said."""

    def __init__(
        self,
        daw: Peer,
        provider: IAProvider,
        execute_timeout: float = 30.0,
        showing: IAProvider | None = None,
    ) -> None:
        self._daw = daw
        self._provider = provider
        # « Montre-moi » on its own model: Sonnet 5.5 showed 14 of 20,
        # Sonnet 5 18.
        self._showing = showing
        # How long the group may take to be applied, a confirmation said
        # aloud included; past it, the DAW is told to apply nothing.
        self._execute_timeout = execute_timeout
        self._exchanges: list[tuple[str, str]] = []
        # The guide's tool, built from the DAW's table once (None: not asked yet).
        self._guide: list[dict[str, Any]] | None = None
        self._showed = False
        # « Arrêter »: the requests asked so far, and the last one the person stopped. A
        # request stops at its next turn, before it applies anything; one asked after it stops it too.
        self._asked = 0
        self._stopped_at = 0
        # What removed too much (removals.py), held until a « oui » to the very next request.
        self._held: tuple[str, list[dict[str, Any]]] | None = None

    def stop(self) -> None:
        self._stopped_at = self._asked

    def answer(self, request: str) -> Answer:
        self._asked += 1
        answer = self._answered(request, self._asked)
        # A breakdown is nothing that was said to the user about the music.
        if not answer.failed:
            self._exchanges = [*self._exchanges, (request, answer.text)][-MEMORY_EXCHANGES:]
        return answer

    def forget(self) -> None:
        self._exchanges = []

    def provider_for(self, request: str) -> IAProvider:
        """The model that answers this request: the showing one for « montre-moi… », else the copilot's."""
        if self._showing is not None and SHOWING.match(request.strip().lower()):
            return self._showing
        return self._provider

    def _recalled(self) -> str:
        if not self._exchanges:
            return ""
        said = "\n".join(
            f"Utilisateur : {asked[:MEMORY_CHARACTERS]}\nToi : {answered[:MEMORY_CHARACTERS]}"
            for asked, answered in self._exchanges
        )
        return f"Échanges précédents (l'état du projet ci-dessus fait foi) :\n{said}\n\n"

    def _stopped(self, mine: int) -> bool:
        return mine != self._asked or mine <= self._stopped_at

    def _answered(self, request: str, mine: int = 0) -> Answer:
        held, self._held = self._held, None
        if held is not None and removals.confirms(request):
            return self._applied(*held)
        if beat.asks_for_beat(request):
            return self._beat(request)
        try:
            state = _without_installed(self._daw.request("state.get"))
            command_tools = self._daw.request("tools.list")
        except RpcError as failure:
            return Answer(
                text=tr(f"Le DAW ne répond pas : {failure}", f"Proof does not answer: {failure}"), failed=True
            )

        if isinstance(state, dict) and isinstance(command_tools, list):
            simple = self._simply(request, state, command_tools)
            if simple is not None:
                return simple

        self._showed = False
        provider = self.provider_for(request)
        showing = provider is self._showing
        # The model writes the notes while the DAW offers notes.write. A request that shows applies
        # nothing: it keeps the tools and the prompt it was judged with.
        writes = isinstance(command_tools, list) and any(
            isinstance(tool, dict) and tool.get("name") == NOTES_TOOL for tool in command_tools
        )
        if writes and SHOWING.match(request.strip().lower()):
            command_tools = [tool for tool in command_tools if tool.get("name") != NOTES_TOOL]
            writes = False
        reads = [*READ_TOOLS, NOTES_CONTEXT_TOOL] if writes else READ_TOOLS
        tools = [*reads, *self._guide_tools(), *command_tools]
        messages: list[dict[str, Any]] = [
            {
                "role": "user",
                "content": (
                    f"État du projet :\n{_compact(state)}\n\n"
                    f"{self._recalled()}Demande de l'utilisateur : {request}"
                ),
            }
        ]

        staged: list[dict[str, Any]] = []
        origins: list[str] = []  # the call each staged command came from
        minted: dict[str, str] = {}
        total = Usage()
        said = ""
        # The refusals of the last turn that called tools: a refusal the
        # model corrected is followed by a turn of its own, which replaces it.
        pending: list[str] = []
        out_of_turns = False
        # The lines whose notes.write the DAW refused, by clipId with their role; and whether one was cut
        # by the length limit: what the rules write at the end if the model did not.
        lost: dict[str, str] = {}
        cut_notes = False
        # The model fell silent in the middle of a request that writes notes: said as today, unless it
        # left a line open, which the rules then write.
        gone: ProviderUnavailable | None = None
        prompt = SHOW_PROMPT if showing else NOTES_PROMPT if writes else SYSTEM_PROMPT

        for turn_index in range(MAX_TURNS):
            if self._stopped(mine):
                return Answer(text=STOPPED, usage=total, failed=True)
            try:
                turn = provider.converse(answering(prompt), messages, tools, cache_turns=True)
            except ProviderUnavailable as failure:
                if not writes:
                    return Answer(text=str(failure), usage=total, failed=True)
                gone = failure
                break

            total = total.plus(turn.usage)
            said = turn.text or said

            if not turn.tool_calls:
                if turn.stop_reason != "max_tokens" or turn.text:
                    break
                # All of it spent thinking: nothing to act on, and a thinking block
                # cut in the middle cannot be sent back. It is told to act.
                messages.append({"role": "user", "content": CUT_THINKING})
                out_of_turns = turn_index == MAX_TURNS - 1
                continue

            messages.append({"role": "assistant", "content": turn.raw_content})

            # A turn stopped by the length limit ends in a call whose arguments
            # were cut: it is not staged, and the model is told to send it again.
            cut = turn.stop_reason == "max_tokens"
            results = []
            for rank, call in enumerate(turn.tool_calls):
                if cut and rank == len(turn.tool_calls) - 1:
                    cut_notes = cut_notes or call.name == NOTES_TOOL
                    results.append(_error(call, CUT_CALL + CUT_NOTES if writes else CUT_CALL))
                    continue
                results.append(self._run(call, staged, minted, origins))

            pending = self._check(staged, origins, results, lost)
            if not cut and any(c.name == NOTES_TOOL and c.call_id in origins for c in turn.tool_calls):
                cut_notes = False  # sent again, it stands
            messages.append({"role": "user", "content": results})
            out_of_turns = turn_index == MAX_TURNS - 1

        if self._showed:
            # « Montre-moi » never does in the person's place: what it staged is dropped, and the DAW
            # would refuse it anyway.
            staged.clear()

        if self._stopped(mine):
            return Answer(text=STOPPED, usage=total, failed=True)

        fell_back = not self._showed and self._rules_write(
            staged, origins, lost, cut_notes or gone is not None
        )
        if gone is not None and not fell_back:
            return Answer(text=str(gone), usage=total, failed=True)
        if fell_back:
            said = FELL_BACK if lost and gone is None else FELL_SILENT

        if not staged:
            # A request the model would not act on is an answer, not a failure:
            # it said why, in French, and nothing was touched.
            return Answer(
                text=said or tr("Je n'ai rien fait.", "I did nothing."),
                usage=total,
                refused=pending,
                out_of_turns=out_of_turns,
            )

        if isinstance(state, dict) and (asked := removals.too_much(staged, state)):
            self._held = (request, staged)
            return Answer(text=asked, usage=total, refused=pending, out_of_turns=out_of_turns)

        try:
            outcome = self._daw.request(
                "commands.execute",
                {"label": _label(request), "commands": staged},
                timeout=self._execute_timeout,
            )
        except RpcError as failure:
            said = (
                str(failure)
                if failure.code == "timeout"
                else tr(f"Le projet a refusé : {failure}", f"The project refused: {failure}")
            )
            return Answer(text=said, usage=total, failed=True)

        # The model's sentence alone: what was applied, and what the plugins
        # do not play, the DAW writes under it from the group.
        return Answer(
            text=said or tr("C'est fait.", "Done."),
            usage=total,
            group_id=str((outcome or {}).get("groupId", "")),
            command_ids=list((outcome or {}).get("commandIds", [])),
            refused=pending,
            out_of_turns=out_of_turns,
        )

    def _applied(self, request: str, held: list[dict[str, Any]]) -> Answer:
        """What `request` staged, applied on the person's « oui », without the model.

        The project may have moved since: the DAW checks it again.
        """
        try:
            verdict = self._daw.request("commands.check", {"commands": held}, timeout=30.0)
            if isinstance(verdict, dict) and not verdict.get("ok", True):
                return Answer(
                    text=tr(
                        f"Le projet a changé, je ne le fais plus : {verdict.get('message', '')}",
                        f"The project has changed, I am not doing it any more: {verdict.get('message', '')}",
                    )
                )
            outcome = self._daw.request(
                "commands.execute",
                {"label": _label(request), "commands": held},
                timeout=self._execute_timeout,
            )
        except RpcError as failure:
            said = (
                str(failure)
                if failure.code == "timeout"
                else tr(f"Le projet a refusé : {failure}", f"The project refused: {failure}")
            )
            return Answer(text=said, failed=True)
        return Answer(
            text=tr("C'est fait.", "Done."),
            group_id=str((outcome or {}).get("groupId", "")),
            command_ids=list((outcome or {}).get("commandIds", [])),
            simple=True,
        )

    def _beat(self, request: str) -> Answer:
        """« Fais-moi un beat »: the sentence read into a closed plan, the song written by the
        DAW's rules (domain::beat), its card in the Proof panel. The model never writes a note here."""
        read = beat.Planner(self.provider_for(request)).read(request)
        usage = read["usage"]
        plan = read["plan"] or {}  # none: the sentence alone, which the DAW reads by its rules
        try:
            outcome = self._daw.request(beat.BEAT_METHOD, {**plan, "sentence": request}, timeout=60.0)
        except RpcError as failure:
            return Answer(
                text=tr(f"Le DAW ne répond pas : {failure}", f"Proof does not answer: {failure}"),
                usage=usage,
                failed=True,
            )
        if not isinstance(outcome, dict) or not outcome.get("made"):
            said = outcome.get("said", "") if isinstance(outcome, dict) else ""
            return Answer(
                text=said or tr("Le beat n'a pas pu s'écrire.", "The beat could not be written."),
                usage=usage,
                failed=True,
            )
        said = plan.get("said") or read.get("failure")
        lines = [said] if said else []
        lines += [tr(f"Pas fait : {note}.", f"Not done: {note}.") for note in plan.get("notes", [])]
        if outcome.get("said"):  # what the DAW wrote, after the model's sentence: never its last word
            lines.append(outcome["said"])
        return Answer(
            text="\n".join(lines)
            or tr(
                "Ton beat est sur la carte du panneau Proof.", "Your beat is on the card of the Proof panel."
            ),
            usage=usage,
        )

    def _simply(self, request: str, state: dict[str, Any], tools: list[dict[str, Any]]) -> Answer | None:
        """A simple, safe request, done without the model (simple.py); None leaves it to the model."""
        read = simple.read(request, state, tools)
        if read is None:
            return None
        try:
            verdict = self._daw.request("commands.check", {"commands": read.commands}, timeout=30.0)
        except RpcError:
            return None
        if isinstance(verdict, dict) and not verdict.get("ok", True):
            return None  # the DAW would refuse it: the model says why
        try:
            outcome = self._daw.request(
                "commands.execute",
                {"label": _label(request), "commands": read.commands},
                timeout=self._execute_timeout,
            )
        except RpcError as failure:
            said = (
                str(failure)
                if failure.code == "timeout"
                else tr(f"Le projet a refusé : {failure}", f"The project refused: {failure}")
            )
            return Answer(text=said, failed=True)
        return Answer(
            text=read.text,
            group_id=str((outcome or {}).get("groupId", "")),
            command_ids=list((outcome or {}).get("commandIds", [])),
            simple=True,
        )

    def _run(
        self,
        call: ToolCall,
        staged: list[dict[str, Any]],
        minted: dict[str, str],
        origins: list[str],
    ) -> dict[str, Any]:
        if call.name in READ_TOOL_NAMES:
            return _result(call, self._read(call))

        # A command: staged, not applied. The DAW applies the lot at the end,
        # in one group, or applies none of it.
        staged.append({"type": call.name, "payload": resolve_new_ids(call.arguments, minted)})
        origins.append(call.call_id)
        return _result(call, {"staged": True})

    def _check(
        self,
        staged: list[dict[str, Any]],
        origins: list[str],
        results: list[dict[str, Any]],
        lost: dict[str, str] | None = None,
    ) -> list[str]:
        """Tries what is staged on a copy of the project, and takes back what it refuses.

        Each refusal removes one command and tells the model which call it was
        and why, in that call's own result when it is from this turn. A DAW
        that does not know commands.check is not asked again: the group is
        then judged when it is applied, as before. Gives the refusals, in French.

        `lost` keeps the lines whose notes.write was refused, with their role; a
        notes.write that holds is told what Proof wrote, in its own result.
        """
        refusals: list[str] = []
        while staged:
            try:
                verdict = self._daw.request("commands.check", {"commands": staged}, timeout=30.0)
            except RpcError:
                return refusals
            if not isinstance(verdict, dict) or verdict.get("ok", True):
                written = verdict.get("written") if isinstance(verdict, dict) else None
                for entry in written if isinstance(written, list) else []:
                    index = int(entry.get("index", -1))
                    if not 0 <= index < len(staged):
                        continue
                    for rank, result in enumerate(results):
                        if result.get("tool_use_id") == origins[index]:
                            told = {"staged": True, **dict(entry.get("notes") or {})}
                            results[rank] = {**result, "content": _compact(told)}
                return refusals

            index = int(verdict.get("index", -1))
            if not 0 <= index < len(staged):
                return refusals

            call_id = origins.pop(index)
            refused = staged.pop(index)
            if lost is not None and refused.get("type") == NOTES_TOOL:
                payload = refused.get("payload") or {}
                # A line it meant to add to keeps its notes: the rules would write over them.
                if payload.get("replace") is not False:
                    lost[str(payload.get("clipId", ""))] = str(payload.get("role", ""))
            refusals.append(refused.get("type", "") + tr(" : ", ": ") + verdict.get("message", ""))
            said = (
                f"Refusé par le DAW, rien n'est appliqué : {verdict.get('message', '')}. "
                "Corrige cet appel et renvoie-le."
            )
            for rank, result in enumerate(results):
                if result.get("tool_use_id") == call_id:
                    results[rank] = {**result, "content": said, "is_error": True}
                    break
            else:
                results.append({"type": "text", "text": said})
        return refusals

    def _rules_write(
        self, staged: list[dict[str, Any]], origins: list[str], lost: dict[str, str], opened: bool
    ) -> bool:
        """The rules write the lines the model's notes left empty; True when they wrote one.

        A line whose notes.write the DAW refused to the end, with the role it said, unless the model
        wrote that role on another line in the end; and, when `opened` (a notes.write cut by the length
        limit, its arguments lost with the line's name, or the model fallen silent), every line this
        request opened and wrote nothing on. Each is tried by the DAW before it is kept.
        """
        writers = (NOTES_TOOL, GENERATOR_TOOL, "note.add")
        filled = {str(step["payload"].get("clipId", "")) for step in staged if step["type"] in writers}
        written = {str(step["payload"].get("role", "")) for step in staged if step["type"] == NOTES_TOOL}
        wanted = {
            clip: role for clip, role in lost.items() if clip and clip not in filled and role not in written
        }
        if opened:
            for step in staged:
                clip = str(step["payload"].get("clipId", ""))
                if step["type"] in ("clip.create_midi", "pattern.add_track") and clip and clip not in filled:
                    wanted.setdefault(clip, "")
        wrote = False
        for clip, role in wanted.items():
            payload = {"clipId": clip, **({"role": role} if role else {})}
            step = {"type": GENERATOR_TOOL, "payload": payload}
            try:
                verdict = self._daw.request("commands.check", {"commands": [*staged, step]}, timeout=30.0)
            except RpcError:
                continue
            if isinstance(verdict, dict) and verdict.get("ok", True):
                staged.append(step)
                origins.append("")
                wrote = True
        return wrote

    def _guide_tools(self) -> list[dict[str, Any]]:
        if self._guide is None:
            try:
                targets = self._daw.request("guide.targets")
            except RpcError:
                return []  # asked again at the next request: only a table read is kept
            self._guide = [guide_tool(targets)] if isinstance(targets, list) and targets else []
        return self._guide

    def _read(self, call: ToolCall) -> dict[str, Any]:
        try:
            if call.name == GUIDE_TOOL:
                shown = self._daw.request(GUIDE_TOOL, dict(call.arguments))
                self._showed = True
                return shown

            if call.name == "project.get_state":
                return {"state": _without_installed(self._daw.request("state.get"))}

            if call.name == "mix.get_levels":
                return self._daw.request("mix.levels")

            if call.name == "gestures.read":
                return self._daw.request("gestures.list")

            if call.name == "song.read":
                return self._daw.request("song.read")

            if call.name == NOTES_CONTEXT:
                asked = call.arguments
                named = {key: asked[key] for key in ("clipId", "patternId") if asked.get(key)}
                return self._daw.request(NOTES_CONTEXT, named)

            if call.name == "mix.start":
                return self._daw.request("mix.start", dict(call.arguments))

            if call.name == "stems.separate":
                return self._daw.request("stems.separate", dict(call.arguments))

            if call.name == "arrangement.reference":
                return self._daw.request("arrangement.reference", {})

            if call.name == "plugin.parameters":
                return self._daw.request("plugin.parameters", dict(call.arguments))

            if call.name == "clip.get_notes":
                return self._daw.request("clip.notes", {"clipId": call.arguments.get("clipId", "")})

            return self._daw.request("plugins.find", {"query": call.arguments.get("query", "")})
        except RpcError as failure:
            return {"error": str(failure)}


def _priced(result: dict[str, Any], model: str) -> dict[str, Any]:
    """The answer with what it cost in dollars, from its tokens; the DAW adds it to the month."""
    usage = result.get("usage") or {}
    spent = Usage(
        int(usage.get("inputTokens", 0)),
        int(usage.get("outputTokens", 0)),
        int(usage.get("cacheReadTokens", 0)),
        int(usage.get("cacheWriteTokens", 0)),
        int(usage.get("cacheWriteHourTokens", 0)),
    )
    return {**result, "costUsd": round(spent.dollars(model), 6)}


def _without_installed(state: Any) -> Any:
    """The state without the list of the machine's plugins, its count kept: 3 600 tokens at every request,
    for the few that insert one, which plugins.search finds."""
    if isinstance(state, dict) and isinstance(state.get("machinePlugins"), dict):
        return {**state, "machinePlugins": {"total": state["machinePlugins"].get("total", 0)}}
    return state


def _label(request: str) -> str:
    """The DAW counts a group's label in bytes (CommandGroup.cpp): an accent counts twice."""
    return request.encode("utf-8")[:LABEL_BYTES].decode("utf-8", "ignore")


STOPPED = tr("Arrêté à ta demande.", "Stopped, as you asked.")
CUT_THINKING = (
    "Ta réponse a été coupée par la limite de longueur avant le moindre appel. Rien n'a été fait. "
    "Envoie les appels maintenant, sans long raisonnement ; s'il y en a trop pour un tour, "
    "continue au suivant."
)
CUT_CALL = (
    "Cet appel a été coupé par la limite de longueur de la réponse et n'a pas été pris. "
    "Renvoie-le entier, et écris moins d'appels : pattern.generate écrit une ligne entière en un seul."
)
CUT_NOTES = " Un notes.write coupé se renvoie plus court : moins de notes, ou moins de mesures."


def _error(call: ToolCall, message: str) -> dict[str, Any]:
    return {"type": "tool_result", "tool_use_id": call.call_id, "content": message, "is_error": True}


def _result(call: ToolCall, content: Any) -> dict[str, Any]:
    return {
        "type": "tool_result",
        "tool_use_id": call.call_id,
        "content": _compact(content),
    }


def _compact(payload: Any) -> str:
    return json.dumps(payload, ensure_ascii=False, separators=(",", ":"))


def run(port: int, provider: IAProvider | None = None, showing: IAProvider | None = None) -> int:
    """Connects to the DAW on `port` and answers until the link closes."""
    model = os.environ.get("DAW_IA_MODEL", "").strip() or DEFAULT_MODEL
    chosen = provider or AnthropicProvider(model)
    # A model forced (a bench, a check's table) answers everything; otherwise « montre-moi » has its own.
    if showing is None and provider is None and not os.environ.get("DAW_IA_MODEL", "").strip():
        showing = AnthropicProvider(SHOW_MODEL)
    peer = Peer.connect(port)
    # The API key comes on this socket, once the token is said.
    peer.on("copilot.key", lambda params: give_key(str(params.get("key", ""))))
    # The first line says who connects: the token the DAW gave this process
    # alone, without which it closes the link.
    peer.notify("copilot.hello", {"token": os.environ.get("DAW_IA_COPILOT_JETON", "")})
    # A check shortens it, to confirm past it (DAW_IA_COPILOT_DELAI, seconds).
    agent = Agent(peer, chosen, float(os.environ.get("DAW_IA_COPILOT_DELAI", "") or 30.0), showing)

    def ask(params: dict[str, Any]) -> dict[str, Any]:
        request = str(params.get("request", "")).strip()
        if not request:
            return Answer(text=tr("Rien à faire.", "Nothing to do."), failed=True).as_dict()

        answer = agent.answer(request)
        spent = answer.usage
        print(
            f"copilot: {spent.input_tokens} jetons en entrée, {spent.cache_read_tokens} lus du cache, "
            f"{spent.cache_write_tokens} écrits, {spent.output_tokens} en sortie",
            flush=True,
        )
        return {**answer.as_dict(), "costUsd": round(spent.dollars(agent.provider_for(request).model), 6)}

    mixing = provider or AnthropicProvider(os.environ.get("DAW_IA_MODEL", "").strip() or MIX_MODEL)
    mixer = Mixer(mixing)

    def decide(params: dict[str, Any]) -> dict[str, Any]:
        brief = params.get("brief") if isinstance(params.get("brief"), dict) else {}
        previous = params.get("previous") if isinstance(params.get("previous"), dict) else None
        refusals = params.get("refusals") if isinstance(params.get("refusals"), list) else None
        decided = mixer.decide(brief, previous, refusals)
        usage = decided.get("usage") or {}
        print(
            f"mixage : {usage.get('inputTokens', 0)} jetons en entrée, "
            f"{usage.get('outputTokens', 0)} en sortie",
            flush=True,
        )
        return _priced(decided, mixing.model)

    # « Remplacer ce son »: the small model, unless a check gives its own.
    words_provider = provider or AnthropicProvider(WORDS_MODEL)
    words_reader = WordsReader(words_provider)

    def words(params: dict[str, Any]) -> dict[str, Any]:
        phrase = str(params.get("phrase", "")).strip()
        if not phrase:
            return {"failed": True, "message": tr("Rien à lire.", "Nothing to read.")}
        read = words_reader.read(phrase)
        usage = read.get("usage") or {}
        print(
            f"remplacer : {usage.get('inputTokens', 0)} jetons en entrée, "
            f"{usage.get('outputTokens', 0)} en sortie",
            flush=True,
        )
        return _priced(read, words_provider.model)

    # « Proof parle le premier »: a model picks one of the rules' findings,
    # the mix's own, which reads numbers too (MIX_MODEL, measured); a forced model answers
    # everything.
    remarker = Remarker(mixing)

    def remark(params: dict[str, Any]) -> dict[str, Any]:
        reading = params.get("reading") if isinstance(params.get("reading"), dict) else {}
        findings = [item for item in params.get("findings") or [] if isinstance(item, dict)]
        decided = remarker.choose(reading, findings)
        usage = decided.get("usage") or {}
        print(
            f"remarque : {usage.get('inputTokens', 0)} jetons en entrée, "
            f"{usage.get('outputTokens', 0)} en sortie",
            flush=True,
        )
        return _priced(decided, remarker.model)

    peer.on("song.remark", remark)
    peer.on("copilot.ask", ask)
    peer.on("copilot.stop", lambda _params: agent.stop())
    peer.on("mix.decide", decide)
    peer.on("sound.words", words)
    peer.serve_forever()
    return 0
