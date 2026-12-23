# Les gestes de Proof Studio

La référence des gestes, page par page. F1 montre, sur la page sous le pointeur, exactement ces lignes : la table
de `core/ui/src/model/Gestures.cpp` suit ce document, et la règle 5 de `scripts/check_hygiene.py` (lancée par
`scripts/check-all.sh` et la CI) refuse un écart entre les deux. Un geste ajouté s'écrit ici d'abord.

Référence : FL Studio, même geste et même résultat sauf raison dite.

## La toile (F5) (`canvas`)

| Geste | Ce qu'il fait |
|---|---|
| P, B, C, E | les outils, comme dans FL : crayon, pinceau, couper, sélection (aussi en haut de la toile ; au-dessus d'un piano-roll déplié, leurs icônes et leurs lettres ; chacun dit en infobulle ce qu'il fait) |
| crayon : clic sur une ligne | pose le pattern du sélecteur, à la mesure (Maj : au temps) ; tenu, le bloc suit la main |
| pinceau : glisser sur une ligne | pose le pattern bout à bout jusqu'au pointeur |
| couper : clic sur un bloc | le coupe en deux, au temps (Maj : au pas) |
| sélection : glisser dans le vide | choisit les blocs |
| clic dans le vide, des blocs ou des notes choisis | les lâche, sans rien poser ni écrire ; le clic suivant pose, comme FL ; ce qu'un clic vient de poser, d'écrire ou de prendre n'est pas un choix |
| tirer le bord d'un bloc | le raccourcit ou l'allonge ; au-delà de son pattern, du silence, sauf « Répéter le pattern dans le bloc » ; choisi avec d'autres, son bord droit les raccourcit ou les allonge tous d'autant, jusqu'à une mesure |
| glisser un bloc | le déplace, avec la sélection |
| Maj + glisser un bloc | le duplique : il reste, la copie suit la main jusqu'au lâcher (au temps tant que Maj est tenue), choisie ; avec la sélection ; une entrée d'historique |
| double-clic sur un bloc | ouvre son pattern : à plusieurs canaux, toutes ses rangées à l'échelle des notes, sans piano-roll (un clic pose un coup dans la rangée d'un sampler, un double-clic dans une rangée déplie le roll de son canal) ; à un seul canal, ou dans la bande d'un canal, son piano-roll déplié dans la ligne, cadré sur ses notes ; au crayon, un double-clic dans le vide d'une ligne pose le bloc, puis l'ouvre |
| double-clic sur un clip audio | ouvre la page de son sample |
| clic droit sur un bloc | le retire |
| Alt + clic droit sur un bloc | « Rendre unique », « Répéter le pattern dans le bloc », « Humaniser les notes choisies » ; sur un clip audio, les stems et « En faire des notes » (sur un canal neuf) |
| Ctrl + glisser | choisit les blocs, ou les notes à l'échelle des notes |
| Ctrl+A, Ctrl+C, Ctrl+X, Ctrl+V, Ctrl+B, Suppr | tout choisir, copier, couper, coller, dupliquer, retirer : les notes du piano-roll déplié, sinon les blocs |
| molette, Maj + molette | défile les lignes, le temps |
| Ctrl + molette | zoome jusqu'aux notes |
| F, Maj+F | cadre la sélection, sinon le bloc sous le pointeur à l'échelle des notes ; montre le morceau |
| règle : clic, glisser | la tête de lecture suit la main |
| règle : clic droit glissé | la boucle, sur les mesures ; un clic droit seul l'enlève |
| pointeur sur la règle | les sections de la référence, en bandeau |
| « Arranger comme la référence », en haut à droite | pose les patterns sur les sections de la référence, joué aussitôt ; « Garder » ou « Refuser » |
| « … », après les outils de la toile quand la rangée est étroite | ce qui n'y tient plus : l'aimant et « Arranger comme la référence » |
| bande d'un sampler : clic ou glisser | écrit des pas ; clic droit : les efface ; double-clic : son piano-roll, à toutes les hauteurs (le sample joué hors de sa racine), sans pas peint |
| double-clic dans une bande | déplie son piano-roll, sur presque toute la hauteur de la toile, deux octaves au moins, cadré sur les notes du bloc s'il est dans un bloc : les autres lignes deviennent des liserés de 18 px, et les autres canaux de la ligne une pile de rangées au-dessus du roll, cinq en vue, le reste compté (« +19 ») |
| clic sur « + Nouvelle ligne » | une ligne vide, en bas ; un bloc glissé dessus en fait une aussi |
| clic sur le nom d'une ligne | ouvre son bloc à l'écran (sinon son premier bloc qui a des notes) : le piano-roll de son canal, ou du premier qui a des notes, cadré sur elles ; un double-clic renomme la ligne |
| glisser le nom d'une ligne vers le haut ou le bas | la range à cette place, ses blocs avec elle, en une entrée d'historique |
| la lumière au bout du nom d'une ligne : clic, clic droit | le clic coupe la ligne ou la rend : ses blocs et ses clips ne jouent plus, ses canaux jouent toujours sur les autres lignes ; le clic droit la laisse jouer seule, les autres coupées, en une entrée d'historique ; un clic droit sur la ligne qui joue seule les rend toutes ; cachée tant qu'un piano-roll est déplié |
| piano-roll : la barre de droite | les 128 hauteurs, un trait par hauteur qui a des notes ; les autres lignes restent à la molette, sur leurs liserés |
| piano-roll : molette, clic sur une touche, glisser | fait défiler les 128 hauteurs ; fait sonner la touche, puis chaque touche que la souris atteint |
| piano-roll : Ctrl + molette sur le clavier | la hauteur des rangées, la note sous la souris gardée sous elle, un pavé tactile en douceur ; gardée pour cette machine, jamais dans le projet |
| piano-roll : la poignée au bout de la règle, tenue, glisser vers le haut ou le bas, ou la molette | la hauteur des rangées, de 8 à 48 unités, la note au centre de la vue gardée au centre ; gardée pour cette machine, jamais dans le projet |
| piano-roll : tirer le bord haut de la vélocité | la grandit ou la réduit, de 32 unités à la moitié de la place du roll, qui donne ou reprend ses rangées ; gardée pour cette machine, jamais dans le projet |
| « Gamme », à droite de la rangée d'outils, piano-roll déplié | choisit les rangées éclairées : la tonalité de la Direction, aucune, ou l'une des vingt-quatre gammes ; les touches hors de la gamme sont voilées comme leurs rangées, la tonique filetée ; gardée pour cette machine, jamais dans le projet |
| le nom du canal du roll suivi d'un chevron « ▾ », dans la rangée d'outils, piano-roll déplié | le menu « Canal » de FL : tous les canaux du rack, cochés quand ils ont des notes dans le pattern, celui du roll à l'accent ; le choisi devient le canal du roll (sa rangée s'ouvre à sa première note) ; la molette sur le nom passe au canal suivant qui a des notes (Ctrl : à tous) ; la rangée étroite : le nom du canal se rogne d'abord, la barre ne se retire qu'en dernier recours ; « Garder » et « Refuser » (une proposition en attente) et « Annuler » (une séparation en cours) gardent leur place ; le texte de la zone (« Arranger comme la référence », la question, la progression, l'échec) cède, compacté, caché sous 140 px |
| clic dans une rangée de la pile, piano-roll déplié | pose un coup pour ce canal, à sa hauteur à lui, sans ouvrir son roll ; glisser en pose d'autres ; clic droit : retire ce qui commence là ; double-clic : lui passe le roll, sans coup écrit |
| molette sur la pile, ou clic sur son compteur (« +19 »), piano-roll déplié | fait défiler les rangées des autres canaux ; le clic montre les suivantes, puis revient aux premières |
| Alt+V, piano-roll déplié | montre ou cache les notes des autres canaux du pattern sous celles du roll (les fantômes de FL), pour la séance |
| « Ajouter un canal », sous les bandes du bloc, piano-roll replié (déplié, son menu « Canal » liste tout le rack) | la liste des canaux que le pattern n'a pas encore, pour les y ajouter |
| « Détacher », l'icône au bout de la rangée d'outils, piano-roll déplié (son nom en infobulle) | le roll passe dans une grande fenêtre à part, qu'un second écran peut prendre : le même canal, la gamme, le zoom, les notes choisies ; la toile garde le morceau, sa bande repliée ; « Rattacher », dans la barre de la fenêtre, ou la fermer, le remet déplié dans sa bande ; pour la séance |
| une pause d'une seconde et demie après une note écrite à la main, piano-roll déplié ou grande fenêtre | « la suite », en gris : ce qui vient après la rangée, de la barre de mesure après sa dernière note, une à quatre mesures, l'unité écrite reprise en A, A' ou B, dans la tonalité, sur les accords des autres rangées ; pendant la lecture aussi, entendue au prochain passage de la tête, la boucle et la tête laissées ; jamais pendant un appui ou un glisser, une prise, un essai d'Humaniser ou une génération ouverte ; rien n'est écrit ; quand elle ne vient pas, le roll dit pourquoi là où elle viendrait, jusqu'au geste suivant |
| la suite en gris : Tab ; Alt + molette sur elle ; Espace ; Échap, un clic | la garde, en une entrée d'historique, la longueur du pattern refaite comme à la main ; en montre une autre, dans l'autre sens la précédente ; la fait entendre avec la rangée, de l'unité reprise à sa fin, Espace l'arrête (pendant la lecture, Espace arrête la lecture, la suite reste) ; l'efface sans rien écrire (le clic fait aussi ce qu'il fait) |
| Alt+S, ou clic sur « Suite · Alt+S », après « Gamme » | coupe ou rallume la suite, pour cette machine ; la ligne dit son état (« Suite coupée ») |
| sur un projet vide : « Partir d'un morceau que j'aime », « Partir d'un kit », « Page blanche », « Ton premier beat », « Fais-moi un beat » et sa case, « Ouvrir un projet… » ; déposer un fichier sur la toile | le morceau lu sur ta machine (20 à 60 s), sa carte dans le panneau Proof ; la page Kit, tes samples mesurés ou un kit choisi, « Poser kit et batterie » le pose avec une batterie de départ au tempo du projet ; la toile vide ; les sons de Proof dans le rack, un canal par son, et un pattern prêt en PAT (un Ctrl+Z les retire), puis Montre-moi pas à pas, sans clé : leurs pas, quatre mesures, SONG puis Espace ; un morceau entier écrit par Proof, d'après la phrase tapée dans la case (Entrée, « trap sombre à 140 ») ou à son choix, une entrée d'historique par étape, sa carte dans le panneau Proof ; un autre projet, comme Fichier > Ouvrir ; un fichier de 10 s ou plus est lu comme le morceau, un plus court posé comme un sample ; ils partent au premier geste dans la toile, une fois par lancement |
| clic droit sur un bloc > Exporter ce pattern en MIDI… | les notes de son pattern, depuis son début, en MIDI standard : une piste par canal, la vélocité, le tempo et la signature du projet |
| déposer un fichier .mid sur la toile | un pattern neuf sous le pointeur, sur sa ligne (sous les lignes, une ligne à lui), au nom du fichier, un canal par piste qui a des notes, ses notes et leurs vélocités ; le tempo et la signature du fichier seulement dans un projet qui ne joue rien encore, sinon l'historique dit « le tempo du projet gardé » ; un Ctrl+Z le retire ; un fichier qui ne se pose pas dit pourquoi |
| piano-roll : clic, glisser une note | écrit, à la longueur de la dernière note cliquée, aussi après la fin du bloc, et la note s'entend tant que le clic est tenu (jamais pendant une prise) ; déplace (avec les notes choisies) jusqu'à la même limite que Maj + droite : les notes déjà au-delà de leur limite suivent le groupe sans être ramenées ; son bord l'allonge (avec les notes choisies, d'autant, jusqu'à un pas de l'aimant) |
| piano-roll : clic droit sur une note | la retire, en une entrée d'historique |
| « Ajouter ma mélodie », sur la carte qui suit « Ton premier beat » | une ligne « Mélodie » vide pour le piano, posée aux mesures 1 et 3, la gamme de la mineur éclairée si rien ne dit la tonalité (un Ctrl+Z la retire) ; puis Montre-moi pas à pas : tes notes, l'écoute, la suite en gris ; à la fin, une carte mène au mixage ou à l'export |
| Maj + glisser une note | la duplique : elle reste, la copie suit la main jusqu'au lâcher, choisie, même longueur et même vélocité ; avec les notes choisies ; une entrée d'historique ; à côté d'une note, Maj + glisser prend une zone de génération |
| Ctrl+Q ; flèches haut et bas, seules ou avec Maj ; Maj + gauche et droite | quantifie les notes choisies ; les transpose d'un demi-ton (Ctrl : une octave) ; les décale d'un pas, toutes ou aucune, du début du pattern jusqu'à la fin du bloc s'il a une longueur à lui (la moitié gauche d'une coupe, un bord droit tiré), sinon jusqu'au bloc suivant, la fin du pattern suivant sa dernière note ; un pattern posé plusieurs fois a la plus courte de ces limites parmi les blocs qui montrent la note (la moitié gauche d'une coupe ne montre pas une note située après la coupe : elle ne la limite pas), quel que soit le bloc par lequel la note est choisie ; au-delà d'une longueur de pattern fixée à la main, une note passe toujours, muette ; les notes déjà au-delà de leur limite suivent le groupe, qui s'arrête quand celles du dedans arrivent à la leur, l'écart gardé, et si toutes sont au-delà rien ne bouge vers la droite (une note hors du bloc reçoit le droit de bouger avec le groupe : un écart dit) ; les flèches seules gardées, un écart à FL (Maj seul) ; en jouant au clavier (Ctrl+T), gauche et droite changent l'octave, sauf avec Maj |
| « Caler sur la grille (1/16) », en haut à droite après une prise jouée au clavier | cale les notes de la prise au pas de l'aimant du roll, en une entrée ; un Ctrl+Z rend la prise jouée ; « Laisser » retire la proposition sans rien écrire ; elle part aussi au geste suivant |
| Ctrl+H, ou Alt + clic droit > « Humaniser les notes choisies » | « Humaniser avec Proof » : les notes choisies décalées de la grille et leurs vélocités nuancées selon leur rôle (accords égrenés, mélodie qui respire, basse serrée, kick, snare, charleston), 20 ms et 12 de vélocité au plus, joué aussitôt en PAT ; en haut à droite : le rôle (un clic le change), l'ampleur (un clic : 10, 25, 50, 100 % ; la molette : 5 %), « Avant » ou « Après », « Garder » ou « Refuser » (Échap) ; une entrée d'historique ; le même essai par la porte « Humaniser » du panneau Proof (les notes choisies, sinon celles du bloc) et par « humanise » dans la fenêtre de génération |
| Ctrl+L, des notes choisies | « Paroles » : une ligne tapée, coupée en syllabes et écrite sous les notes, une par note dans l'ordre du temps ; « pa-pers » coupe un mot sur deux notes, « - » seul tient la syllabe d'avant, les notes après la dernière syllabe ne chantent rien ; Entrée écrit, en une entrée d'historique ; Échap rend |
| Alt+G, des notes choisies | elles glissent, comme le slide de FL : sans son à elles, le son qui sonne va de sa hauteur à la leur pendant leur durée, un trait montant à leur début ; quand toutes glissent déjà, elles ne glissent plus ; une entrée d'historique ; le sampler d'un canal glisse, un synthé ou un plugin seulement s'il lit le portamento |
| Alt + molette sur une note | sa vélocité ; sur une note choisie, celle de toutes les notes choisies, chacune d'autant (Ctrl + molette est le zoom) |
| Alt + glisser depuis le vide (le vide d'un roll aussi), puis Ctrl+G | une zone de génération, puis la demande : Entrée donne les notes des règles de Proof, en gris, tout de suite ; Échap ou Suppr l'oublie, sans rien retirer |
| « Demander à ton IA », dans la fenêtre de Ctrl+G | ta phrase et l'endroit choisi (le canal et ses mesures, ou les lignes du morceau) s'écrivent dans le champ de ton IA, dans le terminal du panneau « Proof » ; rien ne part avant ton Entrée |
| Alt tenu en glissant une note, un bloc, un clip audio ou leur bord, ou en coupant | sans aimant, au pixel, avec la sélection ; pris avant ou pendant le glisser ; relâché, l'aimant revient |
| « Aimant 1/16 », rangée d'outils du piano-roll déplié ; « Aimant Mesure », après les outils de la toile | le pas de la main : le temps (1/4), 1/8, 1/16, 1/32, 1/64, les triolets 1/8 T, 1/16 T, 1/32 T, « Aucun » ; dans la toile, aussi « Mesure ». Dans le roll il commande écrire, déplacer, étirer, Ctrl+Q et Maj + gauche et droite ; gardé pour cette machine, jamais dans le projet |
| F7 | bascule le piano-roll entre sa bande et la grande fenêtre ; rien sans roll déplié ou détaché |
| Échap | efface la suite en gris, s'il y en a une ; sinon replie le piano-roll, lâche les notes ; dans la grande fenêtre, y rattache le roll |
| double-clic dans le vide, dans la grande fenêtre | y rattache le roll, quel que soit l'outil ; le crayon n'y pose aucun bloc |

La grande fenêtre du piano-roll est une option : le roll déplié dans sa bande reste, et la fenêtre est une seconde vue de la même toile. Échap dans la fenêtre rattache, un second Échap replie ; F7 ne fait rien sans roll déplié ou détaché ; l'état détaché vaut pour la séance, la place de la fenêtre aussi (80 % de l'écran la première fois) ; les raccourcis de Proof tapés dans la fenêtre (Espace, F1 à F12, Ctrl+Z, Y, S, T) lui sont rendus, comme depuis la fenêtre d'un plugin.

## Le rack (F6) (`channel_rack`)

| Geste | Ce qu'il fait |
|---|---|
| « + Sample », « + Instrument » | un canal nouveau ; « Piano », le piano de Proof, en tête du menu |
| « + Audio » | un canal « Voix » armé : ● enregistre le micro dessus |
| clic droit : « Armer pour le micro » | ● enregistre le micro sur ce canal ; « Retour » pour s'entendre |
| clic droit sur un canal sampler : « Remplacer ce son » | sa carte dans Proof : d'autres sons du même rôle, parmi tes samples mesurés |
| glisser un sample du navigateur | sur un canal : le remplace ; dessous : un canal ; le rack défile jusqu'à lui, sa rangée s'éclaire une fois et dit le son, comme chaque fois que le son d'un canal change ; un canal qui portait le nom de l'ancien son prend celui du nouveau |
| clic sur un canal | le choisit : la toile et le clavier le suivent, son piano-roll déplié |
| M, S | muet, solo |
| volume, pan : glisser à droite ou vers le haut | les règle, la barre suit la main ; Ctrl : finement ; un double-clic les remet |
| « → Master » | l'insert du canal : le Master, un insert par son numéro, ou « Nouvel insert » à son nom |
| clic sur le nom, ou sur celui de son instrument | ouvre l'instrument du canal ; un double-clic sur le nom le renomme, ou ouvre la page du sample d'un canal sampler |
| pas d'un canal sampler | clic : allume ou éteint ; glisser : peint ; clic droit : efface ; le premier pas de chaque temps est numéroté au-dessus : 1, 5, 9, 13 |
| double-clic, clic droit | renommer (un canal sampler : la page de son sample), retirer |
| F | montre le canal choisi |

## Le transport (`transport`)

| Geste | Ce qu'il fait |
|---|---|
| Espace | lecture, arrêt ; pendant « Avant » ou « Après » d'un mixage ou d'un bus, arrête l'écoute |
| PAT, SONG | joue le pattern du sélecteur seul, ou le morceau ; la toile ne change pas |
| « + Pattern » | le pattern du canal choisi, « Pattern N » au plus petit numéro libre, joué en PAT ; le crayon le pose ; une mesure au moins, puis jusqu'à la fin de sa dernière note |
| « Cloner » au bas du sélecteur | une copie du pattern, « Pattern N » au plus petit numéro libre, pour une variation |
| clic droit sur le sélecteur | cloner, supprimer le pattern (il demande, Ctrl+Z le remet) ; « Longueur du pattern… » la fait taper en place sur le sélecteur, en mesures, « Longueur d'après ses notes » la rend aux notes |
| molette sur le tempo, la mesure ; double-clic ; clic droit sur le tempo | les change ; les saisit en place, Entrée garde, Échap rend, un clic ailleurs garde ; le saisir ou l'automatiser |
| clic sur la position | en mesures ou en temps (minutes, secondes, millièmes) ; le choix reste sur la machine |
| Ctrl+T, Ctrl+R | jouer au clavier, enregistrer une prise (le micro si un canal est armé) |
| Tab tenu, glisser, relâcher | la roue des pages sous la souris, entière au bord de la fenêtre, la souris en son centre : relâchée sur une page, l'ouvre ; au centre ou Échap, rien ; un appui bref la laisse ouverte, un clic choisit |
| la pastille à droite de la ligne (« Toile · Tab ») | dit la page de devant et la touche Tab ; un clic ouvre la roue des pages |
| « ? », à gauche de la pastille | montre les gestes de la page de devant, comme F1 ; un second clic les referme |
| « … » au bout de la barre | Annuler, Rétablir, le clavier de l'ordinateur, sa vélocité et le décompte y sont toujours ; ce qui ne tient pas dans la barre y passe aussi : chaque article fait ce que fait son bouton ; la vélocité y est une liste de huit valeurs, la courante dite dans l'article |
| les vides de la barre | déplacent la fenêtre ; un double-clic l'agrandit |
| –, □, × sur la tête d'une page | la réduit en une étiquette à son nom, en bas à gauche (un clic sur l'étiquette ou sa touche la rend à sa place) ; l'agrandit ou la rend ; la ferme |
| tirer une page par sa tête jusqu'à un bord | le pointeur au bord gauche ou droit, un aperçu montre la moitié qu'elle prendra ; en haut, tout ; dans un coin, le quart ; lâchée, elle la prend ; tirée hors du bord, elle retrouve sa taille |
| « Fenêtres », près de « Fichier » | liste les pages et les ouvre ; la rangée des onglets, masquée, revient par Fichier > Affichage > Rangée des pages |
| Fichier > Les gestes, ou F1 | les gestes de la page de devant, celle sous la souris d'abord ; F1, Échap ou un clic les referme |
| Fichier > Affichage > Thème clair, Thème sombre | le thème, au prochain lancement ; « Relancer », dans la phrase qui le dit, enregistre, ferme et rouvre le même projet |
| Fichier > Affichage > Langue | Proof en français ou en anglais, au prochain lancement ; « Relancer », dans la phrase qui le dit, rouvre le même projet ; au premier lancement, la langue de Windows, l'anglais si ce n'est pas le français |
| Fichier > Affichage > Réduire les animations | plus rien ne glisse ni ne passe, chaque état se pose d'un coup ; un réglage de la machine, qui suit Windows tant qu'il n'a pas été choisi |
| Fichier > Affichage > Verre | les menus, la roue, les boîtes, les bulles, les cartes et la barre du haut en verre, ou un voile plein de la même forme ; un réglage de la machine, allumé par défaut, éteint sur un PC modeste et en affichage léger ; si le verre ralentit la machine, Proof l'éteint et le dit, « Rallumer » dans la phrase |
| Fichier > Génération > Proof parle le premier | quand ton morceau a cessé de changer, Proof peut dire seul un défaut sûr dans son panneau ; décoché, il se tait ; un réglage de la machine, allumé par défaut |
| Fichier > Génération > Modèles de recherche... | la meilleure séparation (HTDemucs, des poids donnés pour la recherche seulement) et, dans une version qui la porte, la batterie en notes (un usage non commercial), après ton oui dans une boîte qui le dit ; sans eux, Proof sépare par Spleeter et ne met pas une batterie en notes ; la boîte vient aussi au premier « Séparer en stems » ; un réglage de la machine |
| Fichier > Génération > Générer des sons | la rangée « Générer » dans la carte « Remplacer ce son » ; un réglage de la machine, éteint par défaut ; la première fois, le dossier du modèle (celui de sons.json) est demandé ; dans l'application installée, qui ne porte pas le modèle, sur un ordinateur loué seulement |
| Fichier > Génération > Générer sur un ordinateur loué (expert) | les sons faits sur un ordinateur loué (RunPod) : ne partent que la phrase, la durée et la graine ; la boîte du premier « Générer » le demande, cette ligne le change ; grisée sans clé de RunPod |
| Fichier > Génération > Chanter les mélodies | la porte « Chanter » du panneau Proof ; un réglage de la machine, éteint par défaut ; sans clé de RunPod, la boîte « Clé de RunPod » s'ouvre d'abord |
| Fichier > Génération > Clé de RunPod… | colle la ligne (les identifiants et la clé, séparés par deux-points), « Enregistrer » : Windows range la clé chiffrée, le chant et les sons s'allument ; « Retirer la clé » l'oublie |
| Fichier > Exporter… | le morceau, ou le morceau et un fichier par insert, comme FL ; il se fait pendant que tu continues : une carte sous la barre dit « Export · 7 pistes sur 15 », la piste en cours et le temps ; « Annuler » n'écrit rien et laisse l'ancien fichier ; ce que tu changes après le clic n'y entre pas ; au format « MIDI (les notes) », les notes en MIDI standard, une piste par canal, avec la vélocité, le tempo et la signature : la toile entière, ou le pattern de PAT avec « La boucle » |
| Fichier > Brancher une IA... | la ligne pour Claude Code, celle pour Codex (expérimental), et le bloc pour Claude Desktop ou une autre IA (expérimental), copiés d'un clic : l'IA pilote alors Proof ouvert avec ton compte, sans clé d'API ; chaque demande est un seul Ctrl+Z, à son nom dans l'historique, Proof écrit ce qui a été fait, et te demande, dans sa fenêtre, ce qui retire beaucoup |
| Fichier > Signaler… | une phrase sur ce que tu faisais, puis « Préparer », « Préparer avec une capture de l'écran » (la fenêtre juste avant « Signaler ») ou « Préparer avec ce projet » : un rapport sur ton bureau, son lisez-moi dit ce qui est joint ; jamais ta clé ; rien ne part seul, tu l'envoies toi-même |
| Ctrl+Z, Ctrl+Y | annuler, rétablir |

## Le navigateur (`browser`)

| Geste | Ce qu'il fait |
|---|---|
| « + Dossier » | ajoute un dossier de samples ; ses sons se mesurent derrière ton travail |
| clic sur une place à gauche | montre ce qu'elle contient dans la table ; un dossier s'ouvre ou se ferme d'un clic |
| clic sur un son, ↑ ↓ | le choisit et l'écoute ; un second clic le rejoue |
| Échap | arrête le son ; puis quitte « Proches » ; puis vide la recherche |
| taper dans la recherche | « kick sombre court », « boucle 140 », « 808 en la » ; le reste cherche dans les noms ; ↓ ou Entrée descend au premier son |
| Rôle, Hauteur, Durée, Brillance, Tempo, Boucle | écrivent leur mot dans la recherche, ou l'en retirent |
| clic sur le titre d'une colonne | trie la table ; encore un clic, dans l'autre sens |
| Entrée, « Remplacer » | met ce son sur le canal sampler choisi ; une entrée d'historique |
| Maj + ↑ ↓ | passe au son d'avant, d'après, sur ce canal ; toute la suite fait une entrée d'historique |
| glisser un son | vers le rack ou la toile ; sur une tranche du Mixer : un canal sur cet insert |
| glisser un instrument | vers le rack : un canal |
| ★ | met le son dans les favoris, ou l'en retire |
| « Au tempo » | joue une boucle au tempo du projet, sa hauteur gardée ; posée, elle y reste |
| « En do » | joue un son accordé en do ; posé, il le reste |
| « Proches » | les sons voisins de celui-ci, du même rôle s'il en a un, plus clairs, plus courts, plus graves… d'après leurs mesures ; Échap revient |
| double-clic sur un projet | l'ouvre, comme Fichier > Ouvrir |

## Le mixer (F10) (`mixer`)

| Geste | Ce qu'il fait |
|---|---|
| clic sur « ＋ effet », sous les effets d'un insert ou du Master (un canal n'a pas d'effets à lui) | choisir un effet : taper son nom, ou les effets de Proof Studio, les derniers utilisés, tes plugins par famille |
| glisser un plugin du navigateur sur une tranche | le pose au bout de sa chaîne |
| « Flux », « Tranches », « Proposer des inserts » | trois vues du même routage ; les tranches d'abord ; Fichier > Affichage > Vue Tranches du Mixer les retire, le flux d'abord alors |
| clic droit sur le nom d'une tranche | « Voir dans le flux » : sa chaîne, dans la vue Flux |
| double-clic sur un effet | ouvre sa fenêtre à côté de sa case ; le point de sa barre le contourne, comme celui de la case |
| clic sur son point | le contourne, ou le rétablit |
| glisser un effet | le déplace dans la chaîne |
| clic droit sur un effet | ouvrir, contourner, retirer, automatiser un paramètre |
| clic droit sur un fader, un pan | ouvre sa ligne d'automation sur la toile |
| « ＋ Nouvel insert » | un insert numéroté, pour des canaux ou des envois |
| un potard par insert, sous chaque tranche | l'envoi vers cet insert ; tout en bas, aucun |
| « → Master » sous la tranche | sa sortie : le Master ou un insert |
| « Mixer le morceau » | le mixage par Proof : mesure, proposition, avant / après |
| « Flux », « Tranches » pendant une proposition, puis « Proposition » | la vue choisie, la proposition derrière (dans le flux, marquée sur le graphe) ; « Proposition » la ramène |

## Le flux audio, la vue « Flux » du mixer (F3) (`flux`)

| Geste | Ce qu'il fait |
|---|---|
| F3 | ouvre le mixer sur son flux ; devant, le referme |
| l'icône des chevrons, en haut du mixer (« Replier », « Déplier » en infobulle) | la chaîne sans les états entre deux effets, ou entière |
| glisser le fader d'une piste, à droite ou vers le haut | son volume ; sur son tiers droit, son pan ; Ctrl : finement ; un double-clic les remet |
| glisser le potard d'un envoi, sur son câble | son niveau ; Ctrl : finement ; tout en bas, l'envoi part |
| « ＋ » au survol d'un lien, ou au bout d'une chaîne, d'un insert ou du Master | choisir un effet, posé à cet endroit |
| glisser un plugin du navigateur sur un lien | le pose à cet endroit |
| glisser un effet sur un lien | le déplace, dans sa chaîne ou dans celle d'un autre insert |
| clic sur le point d'un effet | le contourne, ou le rétablit ; Suppr le retire |
| tirer de la sortie d'une piste vers un insert | un envoi ; le point de sortie se montre au survol du fader |
| « ✕ » au survol d'un envoi ou d'une sortie, ou clic sur le câble puis Suppr | retire l'envoi ; ramène la sortie au master |
| clic droit sur un envoi ou une sortie | « Retirer l'envoi », « Ramener la sortie au master » |
| double-clic sur un effet | sa fenêtre ; pour l'égaliseur et le compresseur, leurs réglages |
| « ＋ Nouvel insert », ou clic droit dans le vide | un insert |
| clic sur un état | l'écouter seul ; un second clic rend le morceau |
| Ctrl + molette, F | zoomer autour de la souris, tout cadrer |

## Proof, tes cartes et ton IA (`copilot`)

| Geste | Ce qu'il fait |
|---|---|
| clic sur un bloc, un clip audio, un canal du rack, une tranche du Mixer, ou dans le vide de la toile | en haut, ce qui est choisi, en mots ; dessous, six cartes au plus pour lui, rangées par ce que tu gardes le plus, chacune dit si elle tourne sur ta machine, avec le modèle distant, ou si elle écrit sa phrase à ton IA ; le terminal est sous les cartes |
| « Fais-moi un beat », « Ton premier beat », les cartes d'un projet vide | un morceau entier écrit à blanc par les règles ; ou le guide de ton premier beat, qui te montre et te laisse faire |
| « Ajoute une basse », « Écris une mélodie ici »… : une carte qui écrit à ton IA | ouvre le terminal et écrit la phrase dans le champ de ton IA ; tu la relis, tu la changes si tu veux, et Entrée l'envoie : Proof ne l'envoie jamais à ta place |
| clic sur une action | l'essaie à blanc : une retouche ou des accords en gris dans la toile, une proposition de mixage, des stems, des notes ou une référence posés ; « Garder » l'écrit en un groupe, un Ctrl+Z le défait ; « Refuser » le retire |
| « La suite », en tête des actions d'un bloc (après « Chanter » quand ses notes ont des paroles) | la suite en gris qu'une pause montrerait, sur le bloc ; sa carte dit combien de mesures, A, A' ou B des tiennes, la tonalité et le nombre de notes (sur un bloc de batterie, le nombre de coups, sans tonalité) ; ◀ ▶ une autre ; « Garder » fait ce que fait Tab |
| « Chanter », en tête des actions d'un bloc dont les notes ont des paroles | la rangée du canal chantée en anglais par la voix du dossier du chant : avec le modèle distant en quelques secondes (seules les notes et les paroles partent ; la machine se réveille dès que Ctrl+L garde des paroles), sans réseau en brouillon sur ta machine, une demi-minute par mesure ; le chant arrive sur une piste neuve « … chanté », au début du bloc, en une entrée d'historique, et Proof passe en SONG pour qu'il s'entende ; « Garder » le laisse, « Refuser » ou Ctrl+Z le retire ; « Annuler » sur sa barre l'arrête |
| « Accorder en do », en tête des actions d'un canal sampler | sa hauteur mesurée sur ta machine (« ré + 12 cents ») et ce qui l'accorde en do (« −2 demi-tons −12 cents ») ; seulement quand le son a une hauteur claire ; « Avant », « Après » l'écoutent ; quand la Direction a une tonique autre que do, « en la » (sa tonique) l'accorde sur elle et « en do » revient ; « Garder » l'écrit en une entrée |
| « Remplacer ce son », sur un canal sampler | le son tel qu'il joue, en mots ; neuf mots (« plus clair », « plus court »…), un ou deux, ou une phrase (« Demander à Proof » : le modèle distant avec ta clé, sinon les mots sûrs) ; cinq samples au plus du même rôle parmi tes samples mesurés, chacun dit sa mesure ; un clic l'écoute seul, puis dans le pattern du canal, écrit à blanc en une entrée ; « Avant », « Après » ; « Remplacer » le garde, « Refuser » le retire, un Ctrl+Z le défait ; un son accordé par sa page : le nouveau sur la même note ; sans samples mesurés, « Ouvrir la page Kit » ou « Chercher dans les sons de Proof » |
| « Générer », sur la carte « Remplacer ce son » | quatre sons du même rôle faits sur ta machine dans le style de tes kits, arrivés un à un, le premier vers 15 s, une minute quand le modèle se charge ; un anneau se remplit d'un huitième par pas ; chacun dit sa mesure ; seulement les mots que le modèle suit, les autres dits avec leur raison ; une 808 dit sa note ; un clic l'écoute comme un sample ; « Encore » en tire quatre de plus ; Échap arrête le son en cours ; « Remplacer » le garde en une entrée, « Refuser » rend l'ancien son |
| « Partir d'un morceau », rien de choisi | le morceau lu ; sa carte dit à quoi il sert de modèle : le tempo, la tonalité, le son, la structure, chaque case se décoche ; quand la lecture hésite entre deux tempos, « ou 93 BPM ? » à côté du premier prend l'autre ; à côté de la tonalité, un bouton ouvre les tonalités proches que la lecture garde, puis les vingt-quatre (« Tu la connais ? » quand elle n'est pas lue) : celle que tu choisis devient celle du morceau, dite « choisie par toi » ; « Préparer ma base » écrit à blanc une batterie, une 808 sur la tonique et des accords sur ses sections, jamais sa mélodie ni sa voix ; « Écouter », « Refaire » (une autre graine, les mêmes nombres), « Garder », « Refuser » ; un Ctrl+Z la retire à l'octet ; « Fermer » n'écrit rien |
| « Lire mon morceau », en tête quand rien n'est choisi | ce que les règles voient à coup sûr dans tes notes, dit sous les cartes, sans rien changer ; ton IA en dit plus si tu le lui demandes ; quand le morceau a cessé de changer, Proof le mesure en fond et peut dire seul un défaut sûr, au même endroit |
| ◀ ▶, « Écouter », sur la carte d'une retouche | une autre variante, l'entendre avant de l'écrire ; dans la toile, Alt + molette, Ctrl+Espace, Tab garde, Échap refuse |
| « Avant », « Après », « Voir dans le Mixer », sur la carte d'un mixage | à niveau égal, le morceau arrêté ; le détail tranche par tranche, dans le flux |
| « Annuler », à côté de l'anneau d'une action longue | arrête la séparation, la lecture d'une référence, le mixage ou la mesure des samples ; l'anneau se remplit de ce qui se compte, tourne quand un modèle se charge, et dit le temps passé |
| la molette sur une carte | la phrase d'une carte plus haute que sa place défile ; « ↓ la suite plus bas » le dit |
| F4 | pose le panneau Proof sur la moitié droite du bureau et donne la main à son terminal ; encore, le rend à sa place |
| clic dans le terminal, ou F4 | lance ton IA dans le terminal, déjà branchée à Proof (Claude Code, sauf si tu en choisis une autre) : ton programme, sur ton compte, que Proof ne modifie pas et dont il ne lit pas l'écran ; rien ne démarre avant ; la première fois, elle demande d'accepter le dossier de Proof, puis de te connecter ; quand elle s'arrête, PowerShell reste |
| « Claude Code ▾ », au-dessus du terminal | choisir ton IA : Claude Code, Codex ou Antigravity (expérimentaux), une autre par la ligne qui la lance, ou PowerShell seul ; Proof dit ce que celle que tu choisis peut faire en plus de ses outils ; le choix reste sur ta machine |
| « Relancer », au-dessus du terminal | quand ton IA n'est plus branchée : la redémarre dans un terminal neuf |
| « Installer Claude Code… », « Je l'ai installé », dans le terminal | quand aucune IA n'est sur ta machine : ouvre la page de celui qui la fait, puis la lance ; Proof n'installe rien à ta place |
| Ctrl+C ; Ctrl+Maj+C, dans le terminal | copie ce qui est choisi, sinon interrompt la commande ; copie, toujours |
| Ctrl+V, Maj+Inser ; clic droit, dans le terminal | colle ; un clic droit sur du texte choisi le copie |
| glisser, dans le terminal | choisit du texte |
| molette, dans le terminal | remonte les lignes passées, 10 000 au plus ; une touche ramène en bas |
| F1 à F12, Ctrl+Z, Ctrl+Y, dans le terminal | restent à Proof : les pages, l'aide, annuler ce qu'une IA a fait sans quitter le terminal ; tout le reste va au terminal, et le clavier ne joue aucune note |
| Entrée, le terminal arrêté | en ouvre un autre |
| « Garder », « Refuser », au-dessus du terminal | sous ce que Proof écrit de la dernière demande de ton IA (« Fait : … », « Pas fait : … ») : la garde, signée ; la défait comme Ctrl+Z, tant que rien n'a été fait après |
| « montre-moi… », écrit ou dit à ton IA ; Échap | Proof allume le vrai contrôle, dit son geste de F1, attend que tu le fasses et voit qu'il est fait, puis passe au suivant, huit au plus ; il ne fait rien à ta place, et ton IA ne peut rien changer pendant ce temps ; Échap sort du guide, et ne fait rien d'autre cette fois |
| tenir Ctrl droit, ou le micro au pied du panneau ; sans la voix, « Installer (641 Mo) » | ta phrase dite, écrite dans le champ de ton IA : tu la relis et tu appuies sur Entrée, rien ne part seul ; l'installe, une fois (environ 641 Mo), sur ta machine |

## L'historique (`history`)

| Geste | Ce qu'il fait |
|---|---|
| Ctrl+Z, Ctrl+Y | annuler, rétablir : chaque geste d'un coup |

## La Direction (F11) (`direction`)

| Geste | Ce qu'il fait |
|---|---|
| F11 | ouvre la Direction ; devant, la referme |
| déposer un fichier audio sur la page | en fait une référence (WAV, AIFF, FLAC, MP3 ou OGG) : Proof la lit et dit ce qu'il y trouve ; rien pendant une lecture en cours |
| « Choisir un fichier… », « Ajouter une référence » | la même chose, par un dialogue ; le même fichier choisi deux fois remplace sa lecture |
| « × » sur une référence | la retire |
| « Annuler », pendant qu'une référence est lue | arrête la lecture |
| « Tout retirer » | plus de référence ni de correction, en une entrée d'historique |
| « Tempo », « Tonalité », « Son », sous « Suivre la référence pour : » | allumé, le projet suit la référence ; éteint, il garde son tempo, sa tonalité, son son |
| la liste, à droite de « Tonalité » | « La référence », ou une des 24 tonalités, choisie à la main |
| « Légère », « Moyenne », « Forte », après « Intensité » | jusqu'où le mixage va vers le son de la référence |

## Le Kit (`kit`)

| Geste | Ce qu'il fait |
|---|---|
| « Mesurer mes samples » ; « Annuler » | mesure les dossiers du navigateur, et dit où il en est ; l'arrête |
| « sombre ↔ brillant », « sec ↔ ample », « propre ↔ saturé » : glisser | la couleur du kit voulu |
| « Axes de la direction » | remet les trois curseurs sur ce que dit la Direction |
| « Composer un kit » | choisit un son par rôle dans tes samples mesurés, et dit pourquoi ; ce qui manque est dit |
| clic sur un élément du kit | l'écoute seul |
| « Écouter », « Stop » | deux mesures du kit au tempo du projet ; l'arrête |
| « Poser le kit » ; « Poser kit et batterie », venu de « Partir d'un kit » | un canal par son, en une entrée d'historique ; avec une batterie de départ au tempo du projet |

## L'Audio (F12) (`audio`)

| Geste | Ce qu'il fait |
|---|---|
| F12 | ouvre la page Audio ; devant, la referme |
| « Pilote » | la façon dont Windows ouvre la carte ; la même sortie est gardée si elle existe |
| « Sortie » | « Celle de Windows » suit la sortie choisie dans Windows ; une sortie nommée reste, quoi que Windows choisisse |
| « Tampon » | sa taille, en échantillons et en millisecondes : plus petit, moins de retard, plus de risque de décrochage |
| « Tester ma carte (≈ 30 s, son coupé) » ; « Annuler l'essai » | essaie chaque réglage quelques secondes, le son coupé, puis rend l'ancien et dit son conseil ; pas pendant la lecture ; l'arrête |
| « Appliquer le conseil » | prend le pilote et le tampon conseillés |
| « Micro » | le micro de la voix ; il n'écoute que pendant que Ctrl droit est tenu ; celui d'un casque Bluetooth est dit |

## La fenêtre d'ouverture, avant les pages

Elle n'a pas de F1 : elle part dès que la première page est là, et ses gestes ne sont pas dans la table. Un seul
geste : « Ouvrir sans le son » (un clic, Entrée ou Espace), proposé quand le service audio de Windows ne répond pas
depuis 10 s ; sans lui, Proof attend la carte en le disant. Ouvert sans le son, Proof le dit sous la position et rouvre
la carte dès que le service répond. On la déplace en la tirant ; Alt+F4 ne l'arrête pas (`--verify-ouverture`).

## La page du sample, une fenêtre à elle (`sample`)

Elle s'ouvre par un double-clic sur le nom d'un canal sampler au rack, ou sur un clip audio dans la toile ; une fenêtre
par sample, dans le cadre de Proof, ramenée devant si elle est déjà ouverte (`--verify-gestes`).
F1 dans sa fenêtre montre ces lignes ; ce n'est pas une page de la roue.

| Geste | Ce qu'il fait |
|---|---|
| tirer le bord gauche ou droit de la forme | coupe le sample, la part gardée en couleur ; écrit au lâcher, une entrée par geste ; la fin tirée au bout du fichier n'est plus une coupe |
| tirer un carré du haut de la forme | un fondu à ce bout |
| « Inverser », « Normaliser » | un clic chacun ; inversé, le fondu d'entrée passe à droite, où le fichier finit |
| la hauteur, en demi-tons et en cents : glisser, la molette ; Ctrl + molette sur les demi-tons ; double-clic | change d'un cran ; d'une octave ; remet à 0 |
| « Aucun », « Au tempo », « Rapport » ; la molette sur sa valeur | l'étirement : aucun, au tempo du projet (lu dans le nom du sample, sinon celui qui en fait des mesures entières), un rapport choisi |
| « Rééchantillonner », « Étirer » | la hauteur suit la vitesse ; la hauteur est gardée |
| le volume et le panoramique du canal (un canal sampler) : glisser ; double-clic | un geste par glisser ; les remet |
| « Accorder en do » (ou en la tonique de la Direction) | la hauteur mesurée et ce qui l'accorde ; « ▶ Avant », « ▶ Après » l'écoutent ; « Garder » l'écrit en une entrée, « Refuser » n'écrit rien ; sans hauteur claire, rien n'est proposé |
| « ▶ Écouter » | ce que la page joue |
| F1 | montre ces gestes ; F1, Échap ou un clic les referme |
| Échap ; Espace, F2 à F12, Ctrl+Z, Ctrl+Y | ferme la page ; vont à Proof ; un sample retiré du projet ferme sa page |

## La grande fenêtre du piano-roll (F7) (`roll`)

Le roll déplié de la toile, dans une fenêtre à lui (« Détacher », F7) : une seconde vue du même roll. F1 dans la fenêtre
montre ces lignes, puis celles du piano-roll de la toile.

| Geste | Ce qu'il fait |
|---|---|
| F7, Échap, « Rattacher », × | rattache le roll à sa bande dans la toile, quel que soit l'outil |
| double-clic dans le vide | rattache le roll ; le crayon n'y pose aucun bloc |
| F1 | montre ces gestes et ceux du piano-roll ; F1, Échap ou un clic les referme |
| Espace, F2 à F12, Ctrl+Z, Ctrl+Y, Ctrl+S, Ctrl+T | vont à Proof, comme depuis la toile |
