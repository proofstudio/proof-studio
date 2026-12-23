// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/ui/model/Gestures.h"

#include "daw/domain/Tr.h"

#include <map>

namespace daw::ui::gestures
{

namespace
{

const std::map<std::string, std::vector<Gesture>, std::less<>>& table()
{
    // French, as the screen is. Each line says one gesture; the order is the
    // order a person meets them.
    static const std::map<std::string, std::vector<Gesture>, std::less<>> gestures{
        {"canvas",
         {
             {"P, B, C, E",
              trKey("les outils, comme dans FL : crayon, pinceau, couper, sélection (aussi en haut de la "
                    "toile ; "
                    "au-dessus d'un piano-roll déplié, leurs icônes et leurs lettres ; chacun dit en "
                    "infobulle ce "
                    "qu'il fait)")},
             {trKey("crayon : clic sur une ligne"),
              trKey(
                  "pose le pattern du sélecteur, à la mesure (Maj : au temps) ; tenu, le bloc suit la main")},
             {trKey("pinceau : glisser sur une ligne"),
              trKey("pose le pattern bout à bout jusqu'au pointeur")},
             {trKey("couper : clic sur un bloc"), trKey("le coupe en deux, au temps (Maj : au pas)")},
             {trKey("sélection : glisser dans le vide"), trKey("choisit les blocs")},
             {trKey("clic dans le vide, des blocs ou des notes choisis"),
              trKey("les lâche, sans rien poser ni écrire ; le clic suivant pose, comme FL ; ce qu'un clic "
                    "vient "
                    "de poser, d'écrire ou de prendre n'est pas un choix")},
             {trKey("tirer le bord d'un bloc"),
              trKey(
                  "le raccourcit ou l'allonge ; au-delà de son pattern, du silence, sauf « Répéter le "
                  "pattern "
                  "dans le bloc » ; choisi avec d'autres, son bord droit les raccourcit ou les allonge tous "
                  "d'autant, jusqu'à une mesure")},
             {trKey("glisser un bloc"), trKey("le déplace, avec la sélection")},
             {trKey("Maj + glisser un bloc"),
              trKey(
                  "le duplique : il reste, la copie suit la main jusqu'au lâcher (au temps tant que Maj est "
                  "tenue), choisie ; avec la sélection ; une entrée d'historique")},
             {trKey("double-clic sur un bloc"),
              trKey(
                  "ouvre son pattern : à plusieurs canaux, toutes ses rangées à l'échelle des notes, sans "
                  "piano-roll (un clic pose un coup dans la rangée d'un sampler, un double-clic dans une "
                  "rangée "
                  "déplie le roll de son canal) ; à un seul canal, ou dans la bande d'un canal, son "
                  "piano-roll "
                  "déplié dans la ligne, cadré sur ses notes ; au crayon, un double-clic dans le vide d'une "
                  "ligne pose le bloc, puis l'ouvre")},
             {trKey("double-clic sur un clip audio"), trKey("ouvre la page de son sample")},
             {trKey("clic droit sur un bloc"), trKey("le retire")},
             {trKey("Alt + clic droit sur un bloc"),
              trKey("« Rendre unique », « Répéter le pattern dans le bloc », « Humaniser les notes "
                    "choisies » ; sur un clip audio, les stems et « En faire des notes » (sur un canal "
                    "neuf)")},
             {trKey("Ctrl + glisser"), trKey("choisit les blocs, ou les notes à l'échelle des notes")},
             {trKey("Ctrl+A, Ctrl+C, Ctrl+X, Ctrl+V, Ctrl+B, Suppr"),
              trKey("tout choisir, copier, couper, coller, dupliquer, retirer : les notes du piano-roll "
                    "déplié, "
                    "sinon les blocs")},
             {trKey("molette, Maj + molette"), trKey("défile les lignes, le temps")},
             {trKey("Ctrl + molette"), trKey("zoome jusqu'aux notes")},
             {trKey("F, Maj+F"),
              trKey("cadre la sélection, sinon le bloc sous le pointeur à l'échelle des notes ; montre le "
                    "morceau")},
             {trKey("règle : clic, glisser"), trKey("la tête de lecture suit la main")},
             {trKey("règle : clic droit glissé"),
              trKey("la boucle, sur les mesures ; un clic droit seul l'enlève")},
             {trKey("pointeur sur la règle"), trKey("les sections de la référence, en bandeau")},
             {trKey("« Arranger comme la référence », en haut à droite"),
              trKey("pose les patterns sur les sections de la référence, joué aussitôt ; « Garder » ou « "
                    "Refuser "
                    "»")},
             {trKey("« … », après les outils de la toile quand la rangée est étroite"),
              trKey("ce qui n'y tient plus : l'aimant et « Arranger comme la référence »")},
             {trKey("bande d'un sampler : clic ou glisser"),
              trKey("écrit des pas ; clic droit : les efface ; double-clic : son piano-roll, à toutes les "
                    "hauteurs "
                    "(le sample joué hors de sa racine), sans pas peint")},
             {trKey("double-clic dans une bande"),
              trKey(
                  "déplie son piano-roll, sur presque toute la hauteur de la toile, deux octaves au moins, "
                  "cadré "
                  "sur les notes du bloc s'il est dans un bloc : les autres lignes deviennent des liserés de "
                  "18 px, et les autres canaux de la ligne une pile de rangées au-dessus du roll, cinq en "
                  "vue, "
                  "le reste compté (« +19 »)")},
             {trKey("clic sur « + Nouvelle ligne »"),
              trKey("une ligne vide, en bas ; un bloc glissé dessus en fait une aussi")},
             {trKey("clic sur le nom d'une ligne"),
              trKey(
                  "ouvre son bloc à l'écran (sinon son premier bloc qui a des notes) : le piano-roll de son "
                  "canal, ou du premier qui a des notes, cadré sur elles ; un double-clic renomme la ligne")},
             {trKey("glisser le nom d'une ligne vers le haut ou le bas"),
              trKey("la range à cette place, ses blocs avec elle, en une entrée d'historique")},
             {trKey("la lumière au bout du nom d'une ligne : clic, clic droit"),
              trKey(
                  "le clic coupe la ligne ou la rend : ses blocs et ses clips ne jouent plus, ses canaux "
                  "jouent toujours sur les autres lignes ; le clic droit la laisse jouer seule, les autres "
                  "coupées, en une entrée d'historique ; un clic droit sur la ligne qui joue seule les rend "
                  "toutes ; cachée tant qu'un piano-roll est déplié")},
             {trKey("piano-roll : la barre de droite"),
              trKey("les 128 hauteurs, un trait par hauteur qui a des notes ; les autres lignes restent à la "
                    "molette, sur leurs liserés")},
             {trKey("piano-roll : molette, clic sur une touche, glisser"),
              trKey("fait défiler les 128 hauteurs ; fait sonner la touche, puis chaque touche que la souris "
                    "atteint")},
             {trKey("piano-roll : Ctrl + molette sur le clavier"),
              trKey("la hauteur des rangées, la note sous la souris gardée sous elle, un pavé tactile en "
                    "douceur ; gardée pour cette machine, jamais dans le projet")},
             {trKey(
                  "piano-roll : la poignée au bout de la règle, tenue, glisser vers le haut ou le bas, ou la "
                  "molette"),
              trKey(
                  "la hauteur des rangées, de 8 à 48 unités, la note au centre de la vue gardée au centre ; "
                  "gardée pour cette machine, jamais dans le projet")},
             {trKey("piano-roll : tirer le bord haut de la vélocité"),
              trKey("la grandit ou la réduit, de 32 unités à la moitié de la place du roll, qui donne ou "
                    "reprend "
                    "ses rangées ; gardée pour cette machine, jamais dans le projet")},
             {trKey("« Gamme », à droite de la rangée d'outils, piano-roll déplié"),
              trKey("choisit les rangées éclairées : la tonalité de la Direction, aucune, ou l'une des "
                    "vingt-quatre gammes ; les touches hors de la gamme sont voilées comme leurs rangées, la "
                    "tonique filetée ; gardée pour cette machine, jamais dans le projet")},
             {trKey("le nom du canal du roll suivi d'un chevron « ▾ », dans la rangée d'outils, piano-roll "
                    "déplié"),
              trKey(
                  "le menu « Canal » de FL : tous les canaux du rack, cochés quand ils ont des notes dans le "
                  "pattern, celui du roll à l'accent ; le choisi devient le canal du roll (sa rangée s'ouvre "
                  "à "
                  "sa "
                  "première note) ; la molette sur le nom passe au canal suivant qui a des notes (Ctrl : à "
                  "tous) "
                  "; "
                  "la rangée étroite : le nom du canal se rogne d'abord, la barre ne se retire qu'en dernier "
                  "recours ; « Garder » et « "
                  "Refuser » (une proposition en attente) et « Annuler » (une séparation en cours) gardent "
                  "leur "
                  "place ; le texte de la zone (« Arranger comme la référence », la question, la "
                  "progression, "
                  "l'échec) cède, compacté, caché sous 140 px")},
             {trKey("clic dans une rangée de la pile, piano-roll déplié"),
              trKey(
                  "pose un coup pour ce canal, à sa hauteur à lui, sans ouvrir son roll ; glisser en pose "
                  "d'autres ; clic droit : retire ce qui commence là ; double-clic : lui passe le roll, sans "
                  "coup écrit")},
             {trKey("molette sur la pile, ou clic sur son compteur (« +19 »), piano-roll déplié"),
              trKey("fait défiler les rangées des autres canaux ; le clic montre les suivantes, puis revient "
                    "aux "
                    "premières")},
             {trKey("Alt+V, piano-roll déplié"),
              trKey("montre ou cache les notes des autres canaux du pattern sous celles du roll (les "
                    "fantômes de "
                    "FL), pour la séance")},
             {trKey("« Ajouter un canal », sous les bandes du bloc, piano-roll replié (déplié, son menu « "
                    "Canal » "
                    "liste tout le rack)"),
              trKey("la liste des canaux que le pattern n'a pas encore, pour les y ajouter")},
             {trKey("« Détacher », l'icône au bout de la rangée d'outils, piano-roll déplié (son nom en "
                    "infobulle)"),
              trKey("le roll passe dans une grande fenêtre à part, qu'un second écran peut prendre : le même "
                    "canal, la gamme, le zoom, les notes choisies ; la toile garde le morceau, sa bande "
                    "repliée ; « Rattacher », dans la barre de la fenêtre, ou la fermer, le remet déplié "
                    "dans sa bande ; pour la séance")},
             {trKey("une pause d'une seconde et demie après une note écrite à la main, piano-roll déplié ou "
                    "grande "
                    "fenêtre"),
              trKey(
                  "« la suite », en gris : ce qui vient après la rangée, de la barre de mesure après sa "
                  "dernière "
                  "note, une à quatre mesures, l'unité écrite reprise en A, A' ou B, dans la tonalité, sur "
                  "les "
                  "accords des autres rangées ; pendant la lecture aussi, entendue au prochain passage de la "
                  "tête, "
                  "la boucle et la tête laissées ; jamais pendant un appui ou un glisser, une prise, un "
                  "essai "
                  "d'Humaniser ou une génération ouverte ; rien n'est écrit ; quand elle ne vient pas, le "
                  "roll "
                  "dit "
                  "pourquoi là où elle viendrait, jusqu'au geste suivant")},
             {trKey("la suite en gris : Tab ; Alt + molette sur elle ; Espace ; Échap, un clic"),
              trKey(
                  "la garde, en une entrée d'historique, la longueur du pattern refaite comme à la main ; en "
                  "montre "
                  "une autre, dans l'autre sens la précédente ; la fait entendre avec la rangée, de l'unité "
                  "reprise "
                  "à sa fin, Espace l'arrête (pendant la lecture, Espace arrête la lecture, la suite reste) "
                  "; "
                  "l'efface sans rien écrire (le clic fait aussi ce qu'il fait)")},
             {trKey("Alt+S, ou clic sur « Suite · Alt+S », après « Gamme »"),
              trKey("coupe ou rallume la suite, pour cette machine ; la ligne dit son état (« Suite coupée "
                    "»)")},
             {trKey("sur un projet vide : « Partir d'un morceau que j'aime », « Partir d'un kit », « Page "
                    "blanche "
                    "», « Ton premier beat », « Fais-moi un beat » et sa case, « Ouvrir un projet… » ; "
                    "déposer un "
                    "fichier sur la toile"),
              trKey(
                  "le morceau lu sur ta machine (20 à 60 s), sa carte dans le panneau Proof ; la page Kit, "
                  "tes "
                  "samples mesurés ou un kit choisi, « Poser kit et batterie » le pose avec une batterie de "
                  "départ au tempo du projet ; la toile vide ; les sons de Proof dans le rack, un canal par "
                  "son, et un pattern prêt en PAT (un Ctrl+Z les retire), puis Montre-moi pas à pas, sans "
                  "clé : leurs pas, quatre mesures, SONG puis Espace ; un morceau entier écrit par Proof, "
                  "d'après la phrase tapée dans la case (Entrée, « trap sombre à 140 ») ou à son choix, une "
                  "entrée d'historique par étape, sa carte dans le panneau Proof ; un autre projet, comme "
                  "Fichier > Ouvrir ; un fichier de 10 s ou plus est lu "
                  "comme le "
                  "morceau, un plus court posé comme un sample ; ils partent au premier geste dans la toile, "
                  "une fois par lancement")},
             {trKey("clic droit sur un bloc > Exporter ce pattern en MIDI…"),
              trKey("les notes de son pattern, depuis son début, en MIDI standard : une piste par canal, la "
                    "vélocité, le tempo et la signature du projet")},
             {trKey("déposer un fichier .mid sur la toile"),
              trKey("un pattern neuf sous le pointeur, sur sa ligne (sous les lignes, une ligne à lui), au "
                    "nom du "
                    "fichier, un canal par piste qui a des notes, ses notes et leurs vélocités ; le tempo et "
                    "la "
                    "signature du fichier seulement dans un projet qui ne joue rien encore, sinon "
                    "l'historique dit "
                    "« le tempo du projet gardé » ; un Ctrl+Z le retire ; un fichier qui ne se pose pas dit "
                    "pourquoi")},
             {trKey("piano-roll : clic, glisser une note"),
              trKey(
                  "écrit, à la longueur de la dernière note cliquée, aussi après la fin du bloc, et la note "
                  "s'entend tant que le clic est tenu (jamais pendant une prise) ; "
                  "déplace (avec les notes choisies) jusqu'à la même limite que Maj + droite : les "
                  "notes déjà au-delà de leur limite suivent le groupe sans être ramenées ; son bord "
                  "l'allonge (avec les notes choisies, d'autant, jusqu'à un pas de l'aimant)")},
             {trKey("piano-roll : clic droit sur une note"), trKey("la retire, en une entrée d'historique")},
             {trKey("« Ajouter ma mélodie », sur la carte qui suit « Ton premier beat »"),
              trKey(
                  "une ligne « Mélodie » vide pour le piano, posée aux mesures 1 et 3, la gamme de la mineur "
                  "éclairée si rien ne dit la tonalité (un Ctrl+Z la retire) ; puis Montre-moi pas à pas : "
                  "tes "
                  "notes, l'écoute, la suite en gris ; à la fin, une carte mène au mixage ou à l'export")},
             {trKey("Maj + glisser une note"),
              trKey("la duplique : elle reste, la copie suit la main jusqu'au lâcher, choisie, même longueur "
                    "et "
                    "même vélocité ; avec les notes choisies ; une entrée d'historique ; à côté d'une note, "
                    "Maj + "
                    "glisser prend une zone de génération")},
             {trKey("Ctrl+Q ; flèches haut et bas, seules ou avec Maj ; Maj + gauche et droite"),
              trKey("quantifie les notes choisies ; les transpose d'un demi-ton (Ctrl : une octave) ; les"
                    " décale d'un pas, toutes ou aucune, du début du pattern jusqu'à la fin du bloc s'il "
                    "a une longueur à lui (la moitié gauche d'une coupe, un bord droit tiré), sinon "
                    "jusqu'au bloc suivant, la fin du pattern suivant sa dernière note ; un pattern posé "
                    "plusieurs fois a la plus courte de ces limites parmi les blocs qui montrent la note "
                    "(la moitié gauche d'une coupe ne montre pas une note située après la coupe : elle ne"
                    " la limite pas), quel que soit le bloc par lequel la note est choisie ; au-delà "
                    "d'une longueur de pattern fixée à la main, une note passe toujours, muette ; les "
                    "notes déjà au-delà de leur limite suivent le groupe, qui s'arrête quand celles du "
                    "dedans arrivent à la leur, l'écart gardé, et si toutes sont au-delà rien ne bouge "
                    "vers la droite (une note hors du bloc reçoit le droit de bouger avec le groupe : un "
                    "écart dit) ; les flèches seules gardées, un écart à FL (Maj seul) ; en jouant au "
                    "clavier (Ctrl+T), gauche et droite changent l'octave, sauf avec Maj")},
             {trKey("« Caler sur la grille (1/16) », en haut à droite après une prise jouée au clavier"),
              trKey(
                  "cale les notes de la prise au pas de l'aimant du roll, en une entrée ; un Ctrl+Z rend la "
                  "prise "
                  "jouée ; « Laisser » retire la proposition sans rien écrire ; elle part aussi au geste "
                  "suivant")},
             {trKey("Ctrl+H, ou Alt + clic droit > « Humaniser les notes choisies »"),
              trKey("« Humaniser avec Proof » : les notes choisies décalées de la grille et "
                    "leurs vélocités nuancées selon leur rôle (accords égrenés, mélodie qui "
                    "respire, basse serrée, kick, snare, charleston), 20 ms et 12 de vélocité "
                    "au plus, joué aussitôt en PAT ; en haut à droite : le rôle (un clic le "
                    "change), l'ampleur (un clic : 10, 25, 50, 100 % ; la molette : 5 %), "
                    "« Avant » ou « Après », « Garder » ou « Refuser » (Échap) ; une entrée "
                    "d'historique ; le même essai par la porte « Humaniser » du panneau Proof (les "
                    "notes choisies, sinon celles du bloc) et par « humanise » dans la fenêtre de "
                    "génération")},
             {trKey("Ctrl+L, des notes choisies"),
              trKey(
                  "« Paroles » : une ligne tapée, coupée en syllabes et écrite sous les notes, une par note "
                  "dans l'ordre du temps ; « pa-pers » coupe un mot sur deux notes, « - » seul tient la "
                  "syllabe d'avant, les notes après la dernière syllabe ne chantent rien ; Entrée écrit, en "
                  "une entrée d'historique ; Échap rend")},
             {trKey("Alt+G, des notes choisies"),
              trKey("elles glissent, comme le slide de FL : sans son à elles, le son qui sonne va de sa "
                    "hauteur à la leur pendant leur durée, un trait montant à leur début ; quand toutes "
                    "glissent déjà, elles ne glissent plus ; une entrée d'historique ; le sampler d'un canal "
                    "glisse, un synthé ou un plugin seulement s'il lit le portamento")},
             {trKey("Alt + molette sur une note"),
              trKey(
                  "sa vélocité ; sur une note choisie, celle de toutes les notes choisies, chacune d'autant "
                  "(Ctrl + molette est le zoom)")},
             {trKey("Alt + glisser depuis le vide (le vide d'un roll aussi), puis Ctrl+G"),
              trKey(
                  "une zone de génération, puis la demande : Entrée donne les notes des règles de Proof, en "
                  "gris, tout de suite ; Échap ou Suppr l'oublie, sans rien retirer")},
             {trKey("« Demander à ton IA », dans la fenêtre de Ctrl+G"),
              trKey("ta phrase et l'endroit choisi (le canal et ses mesures, ou les lignes du morceau) "
                    "s'écrivent "
                    "dans le champ de ton IA, dans le terminal du panneau « Proof » ; rien ne part avant ton "
                    "Entrée")},
             {trKey("Alt tenu en glissant une note, un bloc, un clip audio ou leur bord, ou en coupant"),
              trKey("sans aimant, au pixel, avec la sélection ; pris avant ou pendant le glisser ; relâché, "
                    "l'aimant revient")},
             {trKey("« Aimant 1/16 », rangée d'outils du piano-roll déplié ; « Aimant Mesure », après les "
                    "outils "
                    "de la toile"),
              trKey("le pas de la main : le temps (1/4), 1/8, 1/16, 1/32, 1/64, les triolets 1/8 T, 1/16 T, "
                    "1/32 T, « Aucun » ; dans la toile, aussi « Mesure ». Dans le roll il commande écrire, "
                    "déplacer, étirer, Ctrl+Q et Maj + gauche et droite ; gardé pour cette machine, jamais "
                    "dans "
                    "le projet")},
             {"F7",
              trKey("bascule le piano-roll entre sa bande et la grande fenêtre ; rien sans roll déplié ou "
                    "détaché")},
             {trKey("Échap"),
              trKey("efface la suite en gris, s'il y en a une ; sinon replie le piano-roll, lâche les notes "
                    "; dans "
                    "la grande fenêtre, y rattache le roll")},
             {trKey("double-clic dans le vide, dans la grande fenêtre"),
              trKey("y rattache le roll, quel que soit l'outil ; le crayon n'y pose aucun bloc")},
         }},
        {"channel_rack",
         {
             {trKey("« + Sample », « + Instrument »"),
              trKey("un canal nouveau ; « Piano », le piano de Proof, en tête du menu")},
             {trKey("« + Audio »"), trKey("un canal « Voix » armé : ● enregistre le micro dessus")},
             {trKey("clic droit : « Armer pour le micro »"),
              trKey("● enregistre le micro sur ce canal ; « Retour » pour s'entendre")},
             {trKey("clic droit sur un canal sampler : « Remplacer ce son »"),
              trKey("sa carte dans Proof : d'autres sons du même rôle, parmi tes samples mesurés")},
             {trKey("glisser un sample du navigateur"),
              trKey("sur un canal : le remplace ; dessous : un canal ; le rack défile jusqu'à lui, sa rangée "
                    "s'éclaire une fois et dit le son, comme chaque fois que le son d'un canal change ; un "
                    "canal "
                    "qui portait le nom de l'ancien son prend celui du nouveau")},
             {trKey("clic sur un canal"),
              trKey("le choisit : la toile et le clavier le suivent, son piano-roll déplié")},
             {"M, S", trKey("muet, solo")},
             {trKey("volume, pan : glisser à droite ou vers le haut"),
              trKey("les règle, la barre suit la main ; Ctrl : finement ; un double-clic les remet")},
             {trKey("« → Master »"),
              trKey(
                  "l'insert du canal : le Master, un insert par son numéro, ou « Nouvel insert » à son nom")},
             {trKey("clic sur le nom, ou sur celui de son instrument"),
              trKey("ouvre l'instrument du canal ; un double-clic sur le nom le renomme, ou ouvre la page du "
                    "sample d'un canal sampler")},
             {trKey("pas d'un canal sampler"),
              trKey("clic : allume ou éteint ; glisser : peint ; clic droit : efface ; le premier pas de "
                    "chaque "
                    "temps est numéroté au-dessus : 1, 5, 9, 13")},
             {trKey("double-clic, clic droit"),
              trKey("renommer (un canal sampler : la page de son sample), retirer")},
             {"F", trKey("montre le canal choisi")},
         }},
        {"transport",
         {
             {trKey("Espace"),
              trKey("lecture, arrêt ; pendant « Avant » ou « Après » d'un mixage ou d'un bus, arrête "
                    "l'écoute")},
             {"PAT, SONG",
              trKey("joue le pattern du sélecteur seul, ou le morceau ; la toile ne change pas")},
             {trKey("« + Pattern »"),
              trKey("le pattern du canal choisi, « Pattern N » au plus petit numéro libre, joué en PAT ; "
                    "le crayon le pose ; une mesure au moins, puis jusqu'à la fin de sa dernière note")},
             {trKey("« Cloner » au bas du sélecteur"),
              trKey("une copie du pattern, « Pattern N » au plus petit numéro libre, pour une variation")},
             {trKey("clic droit sur le sélecteur"),
              trKey("cloner, supprimer le pattern (il demande, Ctrl+Z le remet) ; « Longueur du pattern… » "
                    "la fait "
                    "taper en place sur le sélecteur, en mesures, « Longueur d'après ses notes » la rend aux "
                    "notes")},
             {trKey("molette sur le tempo, la mesure ; double-clic ; clic droit sur le tempo"),
              trKey("les change ; les saisit en place, Entrée garde, Échap rend, un clic ailleurs garde ; le "
                    "saisir ou "
                    "l'automatiser")},
             {trKey("clic sur la position"),
              trKey("en mesures ou en temps (minutes, secondes, millièmes) ; le choix reste sur la machine")},
             {"Ctrl+T, Ctrl+R",
              trKey("jouer au clavier, enregistrer une prise (le micro si un canal est armé)")},
             {trKey("Tab tenu, glisser, relâcher"),
              trKey("la roue des pages sous la souris, entière au bord de la fenêtre, la souris en son "
                    "centre : "
                    "relâchée sur une page, l'ouvre ; au centre ou Échap, rien "
                    "; un "
                    "appui bref la laisse ouverte, un clic choisit")},
             {trKey("la pastille à droite de la ligne (« Toile · Tab »)"),
              trKey("dit la page de devant et la touche Tab ; un clic ouvre la roue des pages")},
             {trKey("« ? », à gauche de la pastille"),
              trKey("montre les gestes de la page de devant, comme F1 ; un second clic les referme")},
             {trKey("« … » au bout de la barre"),
              trKey("Annuler, Rétablir, le clavier de l'ordinateur, sa vélocité et le décompte y sont "
                    "toujours ; "
                    "ce "
                    "qui ne tient pas dans la barre y passe aussi : chaque article fait ce que fait son "
                    "bouton ; "
                    "la "
                    "vélocité y est une liste de huit valeurs, la courante dite dans l'article")},
             {trKey("les vides de la barre"), trKey("déplacent la fenêtre ; un double-clic l'agrandit")},
             {trKey("–, □, × sur la tête d'une page"),
              trKey("la réduit en une étiquette à son nom, en bas à gauche (un clic sur l'étiquette ou sa "
                    "touche "
                    "la "
                    "rend à sa place) ; l'agrandit ou la rend ; la ferme")},
             {trKey("tirer une page par sa tête jusqu'à un bord"),
              trKey("le pointeur au bord gauche ou droit, un aperçu montre la moitié qu'elle prendra ; en "
                    "haut, "
                    "tout ; "
                    "dans un coin, le quart ; lâchée, elle la prend ; tirée hors du bord, elle retrouve sa "
                    "taille")},
             {trKey("« Fenêtres », près de « Fichier »"),
              trKey("liste les pages et les ouvre ; la rangée des onglets, masquée, revient par Fichier > "
                    "Affichage > Rangée des pages")},
             {trKey("Fichier > Les gestes, ou F1"),
              trKey(
                  "les gestes de la page de devant, celle sous la souris d'abord ; F1, Échap ou un clic les "
                  "referme")},
             {trKey("Fichier > Affichage > Thème clair, Thème sombre"),
              trKey("le thème, au prochain lancement ; « Relancer », dans la phrase qui le dit, enregistre, "
                    "ferme "
                    "et rouvre le même projet")},
             {trKey("Fichier > Affichage > Langue"),
              trKey("Proof en français ou en anglais, au prochain lancement ; « Relancer », dans la phrase "
                    "qui le dit, "
                    "rouvre le même projet ; "
                    "au premier lancement, la langue de Windows, l'anglais "
                    "si ce n'est pas le français")},
             {trKey("Fichier > Affichage > Réduire les animations"),
              trKey("plus rien ne glisse ni ne passe, chaque état se pose d'un coup ; un réglage de la "
                    "machine, "
                    "qui suit Windows tant qu'il n'a pas été choisi")},
             {trKey("Fichier > Affichage > Verre"),
              trKey("les menus, la roue, les boîtes, les bulles, les cartes et la barre du haut en verre, ou "
                    "un "
                    "voile plein de la même forme ; un réglage de la machine, allumé par défaut, éteint sur "
                    "un PC "
                    "modeste et en affichage léger ; si le verre ralentit la machine, Proof l'éteint et le "
                    "dit, "
                    "« Rallumer » dans la phrase")},
             {trKey("Fichier > Génération > Proof parle le premier"),
              trKey("quand ton morceau a cessé de changer, Proof peut dire seul un défaut sûr dans son "
                    "panneau ; "
                    "décoché, il se tait ; un réglage de la machine, allumé par défaut")},
             {trKey("Fichier > Génération > Modèles de recherche..."),
              trKey(
                  "la meilleure séparation (HTDemucs, des poids donnés pour la recherche seulement) et, "
                  "dans une version qui la porte, la batterie en notes (un usage non commercial), après ton "
                  "oui dans une boîte qui le dit ; "
                  "sans "
                  "eux, Proof sépare par Spleeter et ne met pas une batterie en notes ; la boîte vient aussi "
                  "au "
                  "premier « Séparer en stems » ; un réglage de la machine")},
             {trKey("Fichier > Génération > Générer des sons"),
              trKey("la rangée « Générer » dans la carte « Remplacer ce son » ; un réglage de la machine, "
                    "éteint "
                    "par défaut ; la première fois, le dossier du modèle (celui de sons.json) est demandé ; "
                    "dans "
                    "l'application installée, qui ne porte pas le modèle, sur un ordinateur loué seulement")},
             {trKey("Fichier > Génération > Générer sur un ordinateur loué (expert)"),
              trKey(
                  "les sons faits sur un ordinateur loué (RunPod) : ne partent que la phrase, la "
                  "durée "
                  "et la graine ; la boîte du premier « Générer » le demande, cette ligne le change ; grisée "
                  "sans clé de RunPod")},
             {trKey("Fichier > Génération > Chanter les mélodies"),
              trKey("la porte « Chanter » du panneau Proof ; un réglage de la machine, éteint par défaut ; "
                    "sans "
                    "clé de RunPod, la boîte « Clé de RunPod » s'ouvre d'abord")},
             {trKey("Fichier > Génération > Clé de RunPod…"),
              trKey("colle la ligne (les identifiants et la clé, séparés par deux-points), « "
                    "Enregistrer » : "
                    "Windows range la clé chiffrée, le chant et les sons s'allument ; « Retirer la clé » "
                    "l'oublie")},
             {trKey("Fichier > Exporter…"),
              trKey(
                  "le morceau, ou le morceau et un fichier par insert, comme FL ; il se fait pendant que tu "
                  "continues : une carte sous la barre dit « Export · 7 pistes sur 15 », la piste en cours "
                  "et le "
                  "temps ; « Annuler » n'écrit rien et laisse l'ancien fichier ; ce que tu changes après le "
                  "clic "
                  "n'y entre pas ; au format « MIDI (les notes) », les notes en MIDI standard, une piste par "
                  "canal, avec la vélocité, le tempo et la signature : la toile entière, ou le pattern de "
                  "PAT "
                  "avec "
                  "« La boucle »")},
             {trKey("Fichier > Brancher une IA..."),
              trKey("la ligne pour Claude Code, celle pour Codex (expérimental), et le bloc pour Claude "
                    "Desktop ou une autre IA (expérimental), copiés d'un clic : l'IA pilote alors Proof "
                    "ouvert avec ton compte, sans "
                    "clé "
                    "d'API ; chaque demande est un seul Ctrl+Z, à son nom dans l'historique, Proof écrit ce "
                    "qui a "
                    "été fait, et te demande, dans sa fenêtre, ce qui retire beaucoup")},
             {trKey("Fichier > Signaler…"),
              trKey(
                  "une phrase sur ce que tu faisais, puis « Préparer », « Préparer avec une capture de "
                  "l'écran » "
                  "(la fenêtre juste avant « Signaler ») ou « Préparer avec ce projet » : un rapport sur ton "
                  "bureau, son lisez-moi dit ce qui est joint ; jamais ta clé ; rien ne part seul, tu "
                  "l'envoies "
                  "toi-même")},
             {"Ctrl+Z, Ctrl+Y", trKey("annuler, rétablir")},
         }},
        {"browser",
         {
             {trKey("« + Dossier »"),
              trKey("ajoute un dossier de samples ; ses sons se mesurent derrière ton travail")},
             {trKey("clic sur une place à gauche"),
              trKey("montre ce qu'elle contient dans la table ; un dossier s'ouvre ou se ferme d'un clic")},
             {trKey("clic sur un son, ↑ ↓"), trKey("le choisit et l'écoute ; un second clic le rejoue")},
             {trKey("Échap"), trKey("arrête le son ; puis quitte « Proches » ; puis vide la recherche")},
             {trKey("taper dans la recherche"),
              trKey("« kick sombre court », « boucle 140 », « 808 en la » ; le reste cherche dans les noms ; "
                    "↓ ou "
                    "Entrée "
                    "descend au premier son")},
             {trKey("Rôle, Hauteur, Durée, Brillance, Tempo, Boucle"),
              trKey("écrivent leur mot dans la recherche, ou l'en retirent")},
             {trKey("clic sur le titre d'une colonne"),
              trKey("trie la table ; encore un clic, dans l'autre sens")},
             {trKey("Entrée, « Remplacer »"),
              trKey("met ce son sur le canal sampler choisi ; une entrée d'historique")},
             {trKey("Maj + ↑ ↓"),
              trKey("passe au son d'avant, d'après, sur ce canal ; toute la suite fait une entrée "
                    "d'historique")},
             {trKey("glisser un son"),
              trKey("vers le rack ou la toile ; sur une tranche du Mixer : un canal sur cet insert")},
             {trKey("glisser un instrument"), trKey("vers le rack : un canal")},
             {"★", trKey("met le son dans les favoris, ou l'en retire")},
             {trKey("« Au tempo »"),
              trKey("joue une boucle au tempo du projet, sa hauteur gardée ; posée, elle y reste")},
             {trKey("« En do »"), trKey("joue un son accordé en do ; posé, il le reste")},
             {trKey("« Proches »"),
              trKey("les sons voisins de celui-ci, du même rôle s'il en a un, plus clairs, plus courts, plus "
                    "graves… "
                    "d'après leurs mesures ; Échap revient")},
             {trKey("double-clic sur un projet"), trKey("l'ouvre, comme Fichier > Ouvrir")},
         }},
        {"mixer",
         {
             {trKey("clic sur « ＋ effet », sous les effets d'un insert ou du Master (un canal n'a pas "
                    "d'effets à "
                    "lui)"),
              trKey("choisir un effet : taper son nom, ou les effets de Proof Studio, les derniers utilisés, "
                    "tes "
                    "plugins "
                    "par famille")},
             {trKey("glisser un plugin du navigateur sur une tranche"),
              trKey("le pose au bout de sa chaîne")},
             {trKey("« Flux », « Tranches », « Proposer des inserts »"),
              trKey(
                  "trois vues du même routage ; les tranches d'abord ; Fichier > Affichage > Vue Tranches du "
                  "Mixer les retire, le flux d'abord alors")},
             {trKey("clic droit sur le nom d'une tranche"),
              trKey("« Voir dans le flux » : sa chaîne, dans la vue Flux")},
             {trKey("double-clic sur un effet"),
              trKey(
                  "ouvre sa fenêtre à côté de sa case ; le point de sa barre le contourne, comme celui de la "
                  "case")},
             {trKey("clic sur son point"), trKey("le contourne, ou le rétablit")},
             {trKey("glisser un effet"), trKey("le déplace dans la chaîne")},
             {trKey("clic droit sur un effet"),
              trKey("ouvrir, contourner, retirer, automatiser un paramètre")},
             {trKey("clic droit sur un fader, un pan"), trKey("ouvre sa ligne d'automation sur la toile")},
             {trKey("« ＋ Nouvel insert »"), trKey("un insert numéroté, pour des canaux ou des envois")},
             {trKey("un potard par insert, sous chaque tranche"),
              trKey("l'envoi vers cet insert ; tout en bas, aucun")},
             {trKey("« → Master » sous la tranche"), trKey("sa sortie : le Master ou un insert")},
             {trKey("« Mixer le morceau »"),
              trKey("le mixage par Proof : mesure, proposition, avant / après")},
             {trKey("« Flux », « Tranches » pendant une proposition, puis « Proposition »"),
              trKey("la vue choisie, la proposition derrière (dans le flux, marquée sur le graphe) ; « "
                    "Proposition "
                    "» la "
                    "ramène")},
         }},
        {"flux",
         {
             {"F3", trKey("ouvre le mixer sur son flux ; devant, le referme")},
             {trKey("l'icône des chevrons, en haut du mixer (« Replier », « Déplier » en infobulle)"),
              trKey("la chaîne sans les états entre deux effets, ou entière")},
             {trKey("glisser le fader d'une piste, à droite ou vers le haut"),
              trKey(
                  "son volume ; sur son tiers droit, son pan ; Ctrl : finement ; un double-clic les remet")},
             {trKey("glisser le potard d'un envoi, sur son câble"),
              trKey("son niveau ; Ctrl : finement ; tout en bas, l'envoi part")},
             {trKey("« ＋ » au survol d'un lien, ou au bout d'une chaîne, d'un insert ou du Master"),
              trKey("choisir un effet, posé à cet endroit")},
             {trKey("glisser un plugin du navigateur sur un lien"), trKey("le pose à cet endroit")},
             {trKey("glisser un effet sur un lien"),
              trKey("le déplace, dans sa chaîne ou dans celle d'un autre insert")},
             {trKey("clic sur le point d'un effet"), trKey("le contourne, ou le rétablit ; Suppr le retire")},
             {trKey("tirer de la sortie d'une piste vers un insert"),
              trKey("un envoi ; le point de sortie se montre au survol du fader")},
             {trKey("« ✕ » au survol d'un envoi ou d'une sortie, ou clic sur le câble puis Suppr"),
              trKey("retire l'envoi ; ramène la sortie au master")},
             {trKey("clic droit sur un envoi ou une sortie"),
              trKey("« Retirer l'envoi », « Ramener la sortie au master »")},
             {trKey("double-clic sur un effet"),
              trKey("sa fenêtre ; pour l'égaliseur et le compresseur, leurs réglages")},
             {trKey("« ＋ Nouvel insert », ou clic droit dans le vide"), trKey("un insert")},
             {trKey("clic sur un état"), trKey("l'écouter seul ; un second clic rend le morceau")},
             {trKey("Ctrl + molette, F"), trKey("zoomer autour de la souris, tout cadrer")},
         }},
        {"copilot",
         {
             {trKey("clic sur un bloc, un clip audio, un canal du rack, une tranche du Mixer, ou dans le "
                    "vide de "
                    "la toile"),
              trKey("en haut, ce qui est choisi, en mots ; dessous, six cartes au plus pour lui, rangées par "
                    "ce "
                    "que tu gardes le plus, chacune dit si elle tourne sur ta machine, avec le modèle "
                    "distant, ou "
                    "si elle écrit sa phrase à ton IA ; le terminal est sous les cartes")},
             {trKey("« Fais-moi un beat », « Ton premier beat », les cartes d'un projet vide"),
              trKey(
                  "un morceau entier écrit à blanc par les règles ; ou le guide de ton premier beat, qui te "
                  "montre et te laisse faire")},
             {trKey("« Ajoute une basse », « Écris une mélodie ici »… : une carte qui écrit à ton IA"),
              trKey("ouvre le terminal et écrit la phrase dans le champ de ton IA ; tu la relis, tu la "
                    "changes si "
                    "tu veux, et Entrée l'envoie : Proof ne l'envoie jamais à ta place")},
             {trKey("clic sur une action"),
              trKey(
                  "l'essaie à blanc : une retouche ou des accords en gris dans la toile, une proposition de "
                  "mixage, des stems, des notes ou une référence posés ; « Garder » l'écrit en un groupe, un "
                  "Ctrl+Z le "
                  "défait ; « Refuser » le retire")},
             {trKey("« La suite », en tête des actions d'un bloc (après « Chanter » quand ses notes ont des "
                    "paroles)"),
              trKey("la suite en gris qu'une pause montrerait, sur le bloc ; sa carte dit combien de "
                    "mesures, A, "
                    "A' ou B des tiennes, la tonalité et le nombre de notes (sur un bloc de batterie, le "
                    "nombre de "
                    "coups, sans tonalité) ; ◀ ▶ une autre ; « Garder » fait ce que fait Tab")},
             {trKey("« Chanter », en tête des actions d'un bloc dont les notes ont des paroles"),
              trKey("la rangée du canal chantée en anglais par la voix du dossier du chant : avec le modèle "
                    "distant "
                    "en quelques secondes (seules les notes et les paroles partent ; la machine se réveille "
                    "dès "
                    "que "
                    "Ctrl+L garde des paroles), sans réseau en brouillon sur ta machine, une demi-minute par "
                    "mesure "
                    "; le chant arrive sur une piste neuve « … chanté », au début du bloc, "
                    "en une entrée d'historique, et Proof passe en SONG pour qu'il s'entende ; « Garder » le "
                    "laisse, « Refuser » ou Ctrl+Z le retire ; « Annuler » sur sa barre l'arrête")},
             {trKey("« Accorder en do », en tête des actions d'un canal sampler"),
              trKey("sa hauteur mesurée sur ta machine (« ré + 12 cents ») et ce qui l'accorde en do (« −2 "
                    "demi-tons −12 cents ») ; seulement quand le son a une hauteur claire ; « Avant », « "
                    "Après » "
                    "l'écoutent ; quand la Direction a une tonique autre que do, « en la » (sa tonique) "
                    "l'accorde "
                    "sur "
                    "elle et « en do » revient ; « Garder » l'écrit en une entrée")},
             {trKey("« Remplacer ce son », sur un canal sampler"),
              trKey(
                  "le son tel qu'il joue, en mots ; neuf mots (« plus clair », « plus court »…), un ou deux, "
                  "ou "
                  "une phrase (« Demander à Proof » : le modèle distant avec ta clé, sinon les mots sûrs) ; "
                  "cinq "
                  "samples au plus du même rôle parmi tes samples mesurés, chacun dit sa mesure ; un clic "
                  "l'écoute "
                  "seul, puis dans le pattern du canal, écrit à blanc en une entrée ; « Avant », « Après » ; "
                  "« Remplacer » le garde, « Refuser » le retire, un Ctrl+Z le défait ; un son accordé par "
                  "sa "
                  "page : le nouveau sur la même note ; sans samples mesurés, « Ouvrir la page Kit » ou "
                  "« Chercher dans les sons de Proof »")},
             {trKey("« Générer », sur la carte « Remplacer ce son »"),
              trKey(
                  "quatre sons du même rôle faits sur ta machine dans le style de tes kits, arrivés un à un, "
                  "le "
                  "premier vers 15 s, une minute quand le modèle se charge ; un anneau se remplit d'un "
                  "huitième "
                  "par pas ; chacun dit sa mesure ; seulement les mots que le modèle suit, les autres "
                  "dits "
                  "avec leur raison ; une 808 dit sa note ; un clic l'écoute comme un sample ; « Encore » en "
                  "tire "
                  "quatre de plus ; Échap arrête le son en cours ; « Remplacer » le garde en une entrée, « "
                  "Refuser » "
                  "rend l'ancien son")},
             {trKey("« Partir d'un morceau », rien de choisi"),
              trKey(
                  "le morceau lu ; sa carte dit à quoi il sert de modèle : le tempo, la tonalité, le son, la "
                  "structure, chaque case se décoche ; quand la lecture hésite entre deux tempos, "
                  "« ou 93 BPM ? » à côté du premier prend l'autre ; à côté de la tonalité, un bouton ouvre "
                  "les tonalités proches que la lecture garde, puis les vingt-quatre (« Tu la connais ? » "
                  "quand elle n'est pas lue) : celle que tu choisis devient celle du morceau, dite « choisie "
                  "par toi » ; « Préparer ma base » écrit à blanc une "
                  "batterie, une 808 "
                  "sur la tonique et des accords sur ses sections, jamais sa mélodie ni sa voix ; « Écouter "
                  "», "
                  "« Refaire » (une autre graine, les mêmes nombres), « Garder », « Refuser » ; un Ctrl+Z la "
                  "retire à l'octet ; « Fermer » n'écrit rien")},
             {trKey("« Lire mon morceau », en tête quand rien n'est choisi"),
              trKey(
                  "ce que les règles voient à coup sûr dans tes notes, dit sous les cartes, sans rien "
                  "changer ; "
                  "ton IA en dit plus si tu le lui demandes ; quand le morceau a cessé de changer, Proof le "
                  "mesure en fond et peut dire seul un défaut sûr, au même endroit")},
             {trKey("◀ ▶, « Écouter », sur la carte d'une retouche"),
              trKey("une autre variante, l'entendre avant de l'écrire ; dans la toile, Alt + molette, "
                    "Ctrl+Espace, "
                    "Tab garde, Échap refuse")},
             {trKey("« Avant », « Après », « Voir dans le Mixer », sur la carte d'un mixage"),
              trKey("à niveau égal, le morceau arrêté ; le détail tranche par tranche, dans le flux")},
             {trKey("« Annuler », à côté de l'anneau d'une action longue"),
              trKey(
                  "arrête la séparation, la lecture d'une référence, le mixage ou la mesure des samples ; "
                  "l'anneau "
                  "se remplit de ce qui se compte, tourne quand un modèle se charge, et dit le temps passé")},
             {trKey("la molette sur une carte"),
              trKey("la phrase d'une carte plus haute que sa place défile ; « ↓ la suite plus bas » le dit")},
             {"F4",
              trKey("pose le panneau Proof sur la moitié droite du bureau et donne la main à son terminal ; "
                    "encore, "
                    "le rend à sa place")},
             {trKey("clic dans le terminal, ou F4"),
              trKey(
                  "lance ton IA dans le terminal, déjà branchée à Proof (Claude Code, sauf si tu en choisis "
                  "une "
                  "autre) : ton programme, sur ton compte, que Proof ne modifie pas et dont il ne lit pas "
                  "l'écran ; rien ne démarre avant ; la première fois, elle demande d'accepter le dossier de "
                  "Proof, puis de te connecter ; quand elle s'arrête, PowerShell reste")},
             {trKey("« Claude Code ▾ », au-dessus du terminal"),
              trKey(
                  "choisir ton IA : Claude Code, Codex ou Antigravity (expérimentaux), une autre par la "
                  "ligne "
                  "qui la lance, ou "
                  "PowerShell seul ; Proof dit ce que celle que tu choisis peut faire en plus de ses outils "
                  "; "
                  "le choix reste sur ta machine")},
             {trKey("« Relancer », au-dessus du terminal"),
              trKey("quand ton IA n'est plus branchée : la redémarre dans un terminal neuf")},
             {trKey("« Installer Claude Code… », « Je l'ai installé », dans le terminal"),
              trKey("quand aucune IA n'est sur ta machine : ouvre la page de celui qui la fait, puis la "
                    "lance ; "
                    "Proof n'installe rien à ta place")},
             {trKey("Ctrl+C ; Ctrl+Maj+C, dans le terminal"),
              trKey("copie ce qui est choisi, sinon interrompt la commande ; copie, toujours")},
             {trKey("Ctrl+V, Maj+Inser ; clic droit, dans le terminal"),
              trKey("colle ; un clic droit sur du texte choisi le copie")},
             {trKey("glisser, dans le terminal"), trKey("choisit du texte")},
             {trKey("molette, dans le terminal"),
              trKey("remonte les lignes passées, 10 000 au plus ; une touche ramène en bas")},
             {trKey("F1 à F12, Ctrl+Z, Ctrl+Y, dans le terminal"),
              trKey("restent à Proof : les pages, l'aide, annuler ce qu'une IA a fait sans quitter le "
                    "terminal ; "
                    "tout le reste va au terminal, et le clavier ne joue aucune note")},
             {trKey("Entrée, le terminal arrêté"), trKey("en ouvre un autre")},
             {trKey("« Garder », « Refuser », au-dessus du terminal"),
              trKey("sous ce que Proof écrit de la dernière demande de ton IA (« Fait : … », « Pas fait : … "
                    "») : "
                    "la garde, signée ; la défait comme Ctrl+Z, tant que rien n'a été fait après")},
             {trKey("« montre-moi… », écrit ou dit à ton IA ; Échap"),
              trKey(
                  "Proof allume le vrai contrôle, dit son geste de F1, attend que tu le fasses et voit qu'il "
                  "est fait, puis passe au suivant, huit au plus ; il ne fait rien à ta place, et ton IA ne "
                  "peut rien changer pendant ce temps ; Échap sort du guide, et ne fait rien d'autre cette "
                  "fois")},
             {trKey(
                  "tenir Ctrl droit, ou le micro au pied du panneau ; sans la voix, « Installer (641 Mo) »"),
              trKey("ta phrase dite, écrite dans le champ de ton IA : tu la relis et tu appuies sur Entrée, "
                    "rien "
                    "ne part seul ; l'installe, une fois (environ 641 Mo), sur ta machine")},
         }},
        {"history",
         {
             {"Ctrl+Z, Ctrl+Y", trKey("annuler, rétablir : chaque geste d'un coup")},
         }},
        {"direction",
         {
             {"F11", trKey("ouvre la Direction ; devant, la referme")},
             {trKey("déposer un fichier audio sur la page"),
              trKey("en fait une référence (WAV, AIFF, FLAC, MP3 ou OGG) : Proof la lit et dit ce qu'il y "
                    "trouve ; "
                    "rien pendant une lecture en cours")},
             {trKey("« Choisir un fichier… », « Ajouter une référence »"),
              trKey("la même chose, par un dialogue ; le même fichier choisi deux fois remplace sa lecture")},
             {trKey("« × » sur une référence"), trKey("la retire")},
             {trKey("« Annuler », pendant qu'une référence est lue"), trKey("arrête la lecture")},
             {trKey("« Tout retirer »"),
              trKey("plus de référence ni de correction, en une entrée d'historique")},
             {trKey("« Tempo », « Tonalité », « Son », sous « Suivre la référence pour : »"),
              trKey(
                  "allumé, le projet suit la référence ; éteint, il garde son tempo, sa tonalité, son son")},
             {trKey("la liste, à droite de « Tonalité »"),
              trKey("« La référence », ou une des 24 tonalités, choisie à la main")},
             {trKey("« Légère », « Moyenne », « Forte », après « Intensité »"),
              trKey("jusqu'où le mixage va vers le son de la référence")},
         }},
        {"kit",
         {
             {trKey("« Mesurer mes samples » ; « Annuler »"),
              trKey("mesure les dossiers du navigateur, et dit où il en est ; l'arrête")},
             {trKey("« sombre ↔ brillant », « sec ↔ ample », « propre ↔ saturé » : glisser"),
              trKey("la couleur du kit voulu")},
             {trKey("« Axes de la direction »"),
              trKey("remet les trois curseurs sur ce que dit la Direction")},
             {trKey("« Composer un kit »"),
              trKey("choisit un son par rôle dans tes samples mesurés, et dit pourquoi ; ce qui manque est "
                    "dit")},
             {trKey("clic sur un élément du kit"), trKey("l'écoute seul")},
             {trKey("« Écouter », « Stop »"), trKey("deux mesures du kit au tempo du projet ; l'arrête")},
             {trKey("« Poser le kit » ; « Poser kit et batterie », venu de « Partir d'un kit »"),
              trKey("un canal par son, en une entrée d'historique ; avec une batterie de départ au tempo du "
                    "projet")},
         }},
        {"audio",
         {
             {"F12", trKey("ouvre la page Audio ; devant, la referme")},
             {trKey("« Pilote »"),
              trKey("la façon dont Windows ouvre la carte ; la même sortie est gardée si elle existe")},
             {trKey("« Sortie »"),
              trKey("« Celle de Windows » suit la sortie choisie dans Windows ; une sortie nommée reste, "
                    "quoi que "
                    "Windows choisisse")},
             {trKey("« Tampon »"),
              trKey("sa taille, en échantillons et en millisecondes : plus petit, moins de retard, plus de "
                    "risque "
                    "de "
                    "décrochage")},
             {trKey("« Tester ma carte (≈ 30 s, son coupé) » ; « Annuler l'essai »"),
              trKey("essaie chaque réglage quelques secondes, le son coupé, puis rend l'ancien et dit son "
                    "conseil "
                    "; pas "
                    "pendant la lecture ; l'arrête")},
             {trKey("« Appliquer le conseil »"), trKey("prend le pilote et le tampon conseillés")},
             {trKey("« Micro »"),
              trKey(
                  "le micro de la voix ; il n'écoute que pendant que Ctrl droit est tenu ; celui d'un casque "
                  "Bluetooth "
                  "est dit")},
         }},
        // A window of its own, not a page of the wheel: F1 in it shows these.
        {"sample",
         {
             {trKey("tirer le bord gauche ou droit de la forme"),
              trKey("coupe le sample, la part gardée en couleur ; écrit au lâcher, une entrée par geste ; la "
                    "fin "
                    "tirée "
                    "au bout du fichier n'est plus une coupe")},
             {trKey("tirer un carré du haut de la forme"), trKey("un fondu à ce bout")},
             {trKey("« Inverser », « Normaliser »"),
              trKey("un clic chacun ; inversé, le fondu d'entrée passe à droite, où le fichier finit")},
             {trKey("la hauteur, en demi-tons et en cents : glisser, la molette ; Ctrl + molette sur les "
                    "demi-tons "
                    "; "
                    "double-clic"),
              trKey("change d'un cran ; d'une octave ; remet à 0")},
             {trKey("« Aucun », « Au tempo », « Rapport » ; la molette sur sa valeur"),
              trKey("l'étirement : aucun, au tempo du projet (lu dans le nom du sample, sinon celui qui en "
                    "fait "
                    "des "
                    "mesures entières), un rapport choisi")},
             {trKey("« Rééchantillonner », « Étirer »"),
              trKey("la hauteur suit la vitesse ; la hauteur est gardée")},
             {trKey("le volume et le panoramique du canal (un canal sampler) : glisser ; double-clic"),
              trKey("un geste par glisser ; les remet")},
             {trKey("« Accorder en do » (ou en la tonique de la Direction)"),
              trKey(
                  "la hauteur mesurée et ce qui l'accorde ; « ▶ Avant », « ▶ Après » l'écoutent ; « Garder » "
                  "l'écrit en une entrée, « Refuser » n'écrit rien ; sans hauteur claire, rien n'est "
                  "proposé")},
             {trKey("« ▶ Écouter »"), trKey("ce que la page joue")},
             {"F1", trKey("montre ces gestes ; F1, Échap ou un clic les referme")},
             {trKey("Échap ; Espace, F2 à F12, Ctrl+Z, Ctrl+Y"),
              trKey("ferme la page ; vont à Proof ; un sample retiré du projet ferme sa page")},
         }},
        // The big window of the piano roll: its own lines, then the roll's of the canvas (RollWindow).
        {"roll",
         {
             {trKey("F7, Échap, « Rattacher », ×"),
              trKey("rattache le roll à sa bande dans la toile, quel que soit l'outil")},
             {trKey("double-clic dans le vide"), trKey("rattache le roll ; le crayon n'y pose aucun bloc")},
             {"F1", trKey("montre ces gestes et ceux du piano-roll ; F1, Échap ou un clic les referme")},
             {trKey("Espace, F2 à F12, Ctrl+Z, Ctrl+Y, Ctrl+S, Ctrl+T"),
              trKey("vont à Proof, comme depuis la toile")},
         }},
    };
    return gestures;
}

} // namespace

const std::vector<Gesture>& of(std::string_view panel)
{
    static const std::vector<Gesture> none;
    const auto found = table().find(panel);
    return found != table().end() ? found->second : none;
}

std::vector<std::string> pages()
{
    std::vector<std::string> names;
    for (const auto& [name, gestures] : table())
        names.push_back(name);
    return names;
}

} // namespace daw::ui::gestures
