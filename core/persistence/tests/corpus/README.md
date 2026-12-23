# Corpus des projets, un par schéma

Chaque `schema-N.dawproj/project.db` a été écrit par le scénario `write` des tests de persistance
(`daw_persistence_tests --child write`), compilés quand le schéma N était celui du dépôt. Le test « a project
written by each schema's own build still replays » rejoue chacun, sur une copie, à chaque commit.

| Schéma | Ce qu'il a apporté |
|---|---|
| 10 | la longueur du pattern et la répétition du bloc |
| 11 | 125 inserts, un canal sur son propre insert |
| 12 | la page du sample, `sample.edit` |
| 13 | le sidechain, `plugin.set_sidechain` |
| 14 | le limiteur, `daw.limiter` |
| 15 | la réverbération et l'écho, `daw.reverb`, `daw.delay` |
| 16 | les paroles sous les notes, `note.set_lyrics` |
| 17 | le piano de Proof, `daw.piano`, sur un canal |
| 18 | la lumière d'une ligne, `lane.set_muted` |
| 19 | une note qui glisse, `note.set_glide` |

Limite : le scénario `write` n'emploie que `track.add`, `clip.create_midi`, `note.add`, `track.set_volume` (et
`direction.set` depuis le schéma 7, `track.set_sample` et `sample.edit` depuis le 12, `plugin.insert` et
`plugin.set_sidechain` depuis le 13, `note.set_lyrics` depuis le 16, `lane.set_muted` depuis le 18, `note.set_glide`
depuis le 19) ; une validation resserrée d'un autre verbe n'y est pas vue.

Ces fichiers ne se régénèrent pas : un projet d'un schéma passé est ce qu'il est.
