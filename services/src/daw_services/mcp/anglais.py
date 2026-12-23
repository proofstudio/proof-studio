# SPDX-License-Identifier: AGPL-3.0-only
# Copyright (C) 2026 Samy B and contributors

"""The MCP tools as an English Proof shows them: their names, what they do, their arguments.

The French ones (mcp/__init__.py) are the source: a tool added there without its line here fails
services/tests/test_langue.py. The rules of the copilot stay in French, the words the bench judged.
"""

from __future__ import annotations

from typing import Any

# French name: (English name, English description).
TOOLS: dict[str, tuple[str, str]] = {
    "consignes": (
        "instructions",
        "Read once, before any request: how to drive Proof (the rules, the names of the tools, a single call "
        "to apply for each request).",
    ),
    "lire_projet": (
        "read_project",
        "The state of the project open in Proof: tracks, patterns, placements, buses, tempo, direction. Read "
        "instructions before your first request.",
    ),
    "notes_du_clip": ("clip_notes", "The notes of a row (clipId from the state), with their identifiers."),
    "chercher_plugin": (
        "search_plugins",
        "Finds a plugin installed on the machine by its name: the state only gives how many there are.",
    ),
    "parametres_plugin": (
        "plugin_parameters",
        "The parameters a plugin declares: pluginId of a plugin of the project, or format and identifier.",
    ),
    "niveaux": (
        "levels",
        "The levels measured on each strip and on the master (dBFS, peak and RMS), during playback.",
    ),
    "gestes": (
        "gestures",
        "What F1 shows in Proof, page by page: what the hand does. “How do I…?” is answered from them, with "
        "the exact gesture. Invent none.",
    ),
    "lire_morceau": ("read_song", "The song read as numbers: sections, roles, key, what is heard."),
    "contexte_des_notes": (
        "notes_context",
        "What plays where a row will sound: key, chords bar by bar, kick hits.",
    ),
    "commandes": ("commands", "The table of Proof's commands and their fields: what apply accepts."),
    "chercher_sons": (
        "search_sounds",
        "Finds sounds as Proof's browser does (“kick dark short”, “808 in A”, “loop 140”) in its folders and "
        "in Proof's own sounds: the path (for sampler.add), the role, the measured note, the length, the "
        "tempo of a loop.",
    ),
    "dossiers_de_sons": (
        "sound_folders",
        "The folders of Proof's browser, the sounds listed in each, and how far their measuring has gone.",
    ),
    "ajouter_dossier_de_sons": (
        "add_sound_folder",
        "Asks the person, in Proof's window, to add a folder of sounds to the browser. Only they answer; a "
        "refusal is not asked again.",
    ),
    "mesurer_le_mix": (
        "measure_mix",
        "Measures the song in order to mix it, track by track, and returns the numbers, the limits and the "
        "rules of the mix. Nothing is changed. It can take a minute. The axes go from -1 to 1: punch (soft ↔ "
        "punchy), focus (vocals in front ↔ instrumental in front), width (tight ↔ wide).",
    ),
    "proposer_un_mix": (
        "suggest_mix",
        "Suggests the mix decided from measure_mix: the settings, each with its sentence and its measures. "
        "Proof refuses what goes past the limits (correct once, send the whole suggestion again), tries it "
        "as a draft, and the person listens, then keeps or discards it in the Mixer. Write each sentence in "
        "English.",
    ),
    "separer_un_clip": (
        "separate_clip",
        "Splits an audio clip of the project into four stems (vocals, drums, bass, the rest), each on its "
        "own track in place of the clip. The work runs in the background, for minutes; a single Ctrl+Z.",
    ),
    "arranger_comme_la_reference": (
        "arrange_like_reference",
        "Arranges the song like the project's reference (Direction page), by rules; the person keeps or "
        "discards it on the Canvas.",
    ),
    "faire_un_beat": (
        "make_beat",
        "A whole song in an empty project, written by Proof's rules from this plan. A tempo, a key, a genre "
        "that are said are taken as they are; choose the rest. lyrics: the words of the chorus, 4 to 8 short "
        "lines in English, each word of several syllables cut with hyphens (“Count-ing pa-pers”), never an "
        "artist's. form: courte is the short form. said: one short sentence in English, what you understood.",
    ),
    "choses_a_montrer": (
        "things_to_show",
        "What Proof can show on the screen: each target, its gesture, what it names. Read before show.",
    ),
    "montrer": (
        "show",
        "“Show me”, “teach me”, “guide me”, never for a plain question (gestures answers it): Proof lights "
        "up the real control, says the gesture, waits for the person to do it. One to eight steps, in order: "
        "the gestures of what they ask, nothing after (no listening, no undoing, unless they asked). You "
        "show, they do: apply nothing. If no target does what they ask, say so without calling this tool.",
    ),
    "essayer": (
        "try_commands",
        "Tries a list of commands on a copy of the project, changing nothing: says which one is refused.",
    ),
    "appliquer": (
        "apply",
        "Applies all the commands of one request of the person as a single action of the history: a single "
        "Ctrl+Z undoes it. All or nothing: one command refused, nothing is applied. Returns what Proof did, "
        "and the identifiers given to the $new: names.",
    ),
}
FRENCH_NAMES = {english: french for french, (english, _) in TOOLS.items()}

# The arguments whose name is French, and the descriptions, by the name of the argument.
ARGUMENTS = {"commandes": "commands", "demande": "request", "dossier": "folder"}
DESCRIPTIONS = {
    "commandes": (
        "The commands, in order: each {type, payload}, type taken from the table of commands. To create "
        "something, give an identifier $new:name; the same name in the list is the same thing."
    ),
    "demande": "What the person asked, in one short sentence.",
    "dossier": "The full path of the folder.",
    "query": "The words to look for. Empty: every sound.",
    "limit": "20 by default.",
    "clipId": "audioClips in the state of the project.",
    "target": "An id from things_to_show.",
    "subject": (
        "What the target names, by its name alone, as the screen says it (a track, a channel, a clip, an "
        "insert like “6 Lead”, a page): “Intro”, never “the Intro clip (bar 5)”. Empty, Proof chooses."
    ),
    "phrase": "The step, short, in the imperative, in English.",
    "plan": "Past eight steps: the chapters that follow.",
    "bpm": "The tempo that was said, or the genre's own.",
    "words": "The words of the sound, two at most.",
}

# What the answers name in French, the DAW's (core/ui/src/model/DoorSamples.cpp) and this server's.
KEYS = {
    "fait": "done",
    "fait_par_les_regles": "done_by_the_rules",
    "suite": "next",
    "identifiants": "identifiers",
    "annuler": "undo",
    "refus": "refusal",
    "rien": "nothing",
    "dit": "told",
    "regles": "rules",
    "mesures": "measures",
    "en_cours": "under_way",
    "propose": "suggested",
    "laisse_de_cote": "left_out",
    "pas_suivi": "not_followed",
    "sons": "sounds",
    "nom": "name",
    "secondes": "seconds",
    "boucle": "loop",
    "brillance": "brightness",
    "longueur": "length",
    "mesure": "measuring",
    "trouves": "found",
    "dossier": "folder",
    "dossiers": "folders",
    "sonDeProof": "proof_sound",
    "sonsDeProof": "proof_sounds",
    "ajoute": "added",
}

INSTRUCTIONS = (
    "You drive Proof Studio, a music program open on the person's machine. Answer them in English, "
    "briefly.\n\n"
    "Before any change: read the project (read_project), then the table of commands (commands). Use only "
    "the types and the fields of that table, invent none; try a doubtful list with try_commands before "
    "applying it.\n\n"
    "The tools here and the ones the rules below speak of: project.get_state is read_project, "
    "clip.get_notes is clip_notes, plugins.search is search_plugins, plugin.parameters is "
    "plugin_parameters, mix.get_levels is levels, gestures.read is gestures, song.read is read_song, "
    "notes.context is notes_context. The command tools (track.add, note.add, pattern.place…) are not "
    "called one by one: read their table with commands, then put every command of a request in a single "
    "call to apply, which makes it one action of the history, one Ctrl+Z. try_commands tries them and "
    "changes nothing. stems.separate is separate_clip, arrangement.reference is arrange_like_reference.\n"
    "“Show me”, “teach me”, “guide me” (guide.show): things_to_show, then show, and apply nothing.\n"
    "“Mix the song”, or a sound too quiet, too soft, muddy overall (mix.start): measure_mix, decide the "
    "settings, then suggest_mix; Proof checks them, tries them as a draft, and the person listens, then "
    "keeps or discards in the Mixer. A single fader or a single effect asked for: apply.\n"
    "“Make me a beat”, a whole song in an empty project: make_beat; Proof writes it by its rules. A "
    "production the person wants to build with you follows the steps below.\n\n"
    "Proof itself writes what was done in its panel; apply gives it back to you too. What removes a lot, "
    "Proof asks the person in its own window: do not insist if they refuse.\n\n"
    "A whole production, in order (each step is one call to apply, tried first if you doubt):\n"
    "1. The sounds: search_sounds (“kick dark short”, “808 in A”, “hat”, “loop 140”) in the browser's "
    "folders and Proof's own sounds. A folder the person names that is not there: add_sound_folder, which "
    "they accept in Proof; then sound_folders until the measuring ends. Use only the paths search_sounds "
    "returns.\n"
    "2. The tempo (tempo.set_bpm) and the Direction (direction.set: key, genre).\n"
    "3. The kit: a pattern (pattern.create), then for each sound a sampler channel (sampler.add, with its "
    "role: kick, snare, clap, hats, openhat, perc, 808) put in the pattern (pattern.add_track). Tune the "
    "808 to the tonic (sample.tune target tonic); set a sound with sample.set.\n"
    "4. The drums: drums.style (trap, drill uk, drill fr, boom bap, afro, pop, lofi, reggaeton) writes "
    "each part on the channel of its role; drums.write writes a row by hand (steps in x o - r t ., grid "
    "1/16 or 1/16T, or hits).\n"
    "5. The 808 (notes.write role bass, on the 808's row: its notes follow the key), the chords and the "
    "melody (notes.write, or pattern.generate), each on a channel of its own; notes_context says what "
    "already plays. An 808 note that slides (FL's slide): note.add with glide true, or note.set_glide on "
    "notes you read; it does not sound on its own, the sound before it goes to its pitch.\n"
    "6. The feel: notes.humanize, like Ctrl+H.\n"
    "7. The sections and the arrangement: one pattern per section (intro, verse, chorus…), placed in the "
    "song (pattern.place).\n"
    "8. The analysis: read_song, then the mix (measure_mix, suggest_mix).\n"
    "An identifier given to a $new:name higher in the same list is used wherever the table asks for an "
    "identifier.\n\n"
    "The rules of Proof's copilot, to follow as well. They are written in French; the person reads "
    "English: what the French calls « la toile » is the Canvas, « canal » a channel, « ligne » a track, « "
    "bloc » a clip, « Fait : … » “Done: …”.\n"
)


def _schema(schema: Any) -> Any:
    """The same schema, its arguments named and described in English."""
    if isinstance(schema, list):
        return [_schema(one) for one in schema]
    if not isinstance(schema, dict):
        return schema
    out = {key: _schema(value) for key, value in schema.items() if key not in ("properties", "required")}
    if isinstance(schema.get("properties"), dict):
        fields = {}
        for name, field in schema["properties"].items():
            told = _schema(field)
            if "description" in told:
                told["description"] = DESCRIPTIONS[name]
            fields[ARGUMENTS.get(name, name)] = told
        out["properties"] = fields
    if "required" in schema:
        out["required"] = [ARGUMENTS.get(name, name) for name in schema["required"]]
    return out


def tool(french: dict[str, Any]) -> dict[str, Any]:
    name, description = TOOLS[french["name"]]
    return {**french, "name": name, "description": description, "inputSchema": _schema(french["inputSchema"])}


def arguments(given: dict[str, Any]) -> dict[str, Any]:
    """The arguments under the names the server reads."""
    french = {english: name for name, english in ARGUMENTS.items()}
    return {french.get(name, name): value for name, value in given.items()}


def answer(content: Any) -> Any:
    """An answer whose French names are said in English."""
    if isinstance(content, list):
        return [answer(one) for one in content]
    if isinstance(content, dict):
        # Under « identifiants », the keys are the $new: names the client chose.
        return {
            KEYS.get(key, key): value if key == "identifiants" else answer(value)
            for key, value in content.items()
        }
    return content
