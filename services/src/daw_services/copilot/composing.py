# SPDX-License-Identifier: AGPL-3.0-only
# Copyright (C) 2026 Samy B and contributors

"""The words of the copilot's prompt that say how music is asked for and written.

Kept whole and apart from the prompt: its bench was measured with them, word for word.
"""

from __future__ import annotations

# From an intention to the generator's constraints.
TRANSLATION_RULES = """Traduis l'intention en contraintes :
  « triste », « sombre », « mélancolique » donnent une tonalité mineure ;
  « joyeux », « lumineux » une tonalité majeure ;
  « calme », « posé », « aéré » une densité sparse ; « énergique », « chargé » dense ;
  « grave » le registre low, « aigu » high ;
  « accords », « nappe » le rôle chords ; « basse », « 808 » bass ;
  « mélodie », « lead », « topline » melody ; « batterie », « hats », « rythme » rhythm ;
  « boucle », « loop » la forme loop ; « qui varie » varied.
  « trap », « drill » : doubles-croches (1/16) ; « lofi », « boom-bap » : croches (1/8)."""

# How a line is composed by notes.write.
COMPOSING = """  · Le genre, l'humeur et l'artiste nommés décident du rythme, des couleurs et du
    registre. Sans indication, pars de ce que joue le projet.
  · Une mélodie : un motif court et chantable (3 à 6 notes, un rythme qu'on
    reconnaît), repris avec un changement, une réponse, des silences, des notes
    tenues, un seul sommet. Notes d'accord sur les appuis, tension puis repos.
  · Une basse : elle suit le kick et la fondamentale de chaque accord, avec un
    mouvement (octave, quinte, note d'approche) et des silences.
  · Des accords : trois à cinq sons, renversements proches, des couleurs
    (septièmes, neuvièmes, sus) selon l'humeur, un rythme, une fin qui relance.
  · La force des coups varie ; rien n'est identique quatre fois de suite.
  · « Une autre », « refais-la » : une autre idée, un autre rythme et un autre
    contour, dans la même tonalité si on ne te demande pas d'en changer.
    « Trop simple », « plus riche » : plus de notes et de mouvement, jamais moins.
"""

__all__ = ["COMPOSING", "TRANSLATION_RULES"]
