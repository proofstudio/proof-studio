<div align="center">

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/images/banner-dark.svg">
  <img src="docs/images/banner-light.svg" alt="Le logo de Proof Studio : une onde qui finit en coche, et le mot proof" width="100%">
</picture>

### Un studio pour beatmakers, où l'IA passe par les mêmes boutons que toi.

Tout ce qu'elle fait se voit, s'explique, et se défait d'un Ctrl+Z.

<a href="https://proofstudio.fr/fr/"><img src="docs/images/button-site-fr.svg" alt="Essaie-le sur proofstudio.fr"></a>

<a href="https://github.com/proofstudio/proof-studio/releases/latest"><img src="docs/images/button-download-fr.svg" alt="Télécharger pour Windows"></a>

[Construire](BUILDING.md) · [La suite](ROADMAP.md) · [Contribuer](CONTRIBUTING.md) · [English](README.md)

<img src="docs/images/proof.webp" alt="Une mélodie dans le piano-roll de Proof Studio : une note écrite à la main, la suite proposée en gris, gardée avec Tab, puis jouée" width="100%">

</div>

Proof Studio est un logiciel de musique (DAW) libre et gratuit pour Windows. Tu fais un beat du premier kick au
fichier exporté, avec tes plugins VST3 et CLAP. L'IA aide quand tu le demandes. Aucun compte, et aucune clé d'API pour
faire de la musique.

> [!NOTE]
> Proof Studio est en bêta. Il enregistre ton travail en continu, mais garde une copie de ce qui compte pour toi.

## Installer

1. Télécharge l'installeur de la [dernière version](https://github.com/proofstudio/proof-studio/releases/latest).
2. Avant de l'ouvrir, vérifie que le fichier est le nôtre. Dans PowerShell, compare son empreinte à celle écrite dans la
   version. Si elles diffèrent, n'ouvre pas le fichier.

   ```powershell
   Get-FileHash $HOME\Downloads\Proof-Studio-*-installation.exe -Algorithm SHA256
   ```

3. Ouvre-le. Windows affiche « Windows a protégé votre ordinateur » : l'installeur n'est pas encore signé, parce qu'un
   certificat coûte de l'argent, et Windows prévient pour tout programme qu'il a peu vu. Clique sur **Informations
   complémentaires**, puis **Exécuter quand même**.

Il faut Windows 10 ou 11, en 64 bits.

## Ce qu'il fait

Proof se parle en français ou en anglais ; les images le montrent en anglais.

### Composer

Une seule page, la Toile, montre tout le morceau, avec les gestes de FL Studio. Un double-clic sur un bloc ouvre son
piano-roll sur place. Joue au clavier MIDI ou au clavier de l'ordinateur.

<img src="docs/images/canvas.webp" alt="La Toile : un morceau de la mesure 1 à la mesure 11, les pistes Beat, 808, Chords et Lead en blocs de couleur qui montrent leurs notes" width="620">

### Continuer une idée

Écris une mesure ou deux et arrête-toi : Proof montre une suite possible, en gris. Tab la garde.

<img src="docs/images/next-bars.webp" alt="Le piano-roll : dix notes déjà écrites, puis quatre notes grises que Proof propose pour la mesure suivante" width="720">

### Trouver des sons

Le navigateur répond à « kick sombre et court » ou « 808 en la » depuis un index fait sur ta machine, et compose un kit
cohérent avec tes samples.

<img src="docs/images/browser.webp" alt="Le navigateur de sons : un kit de batterie en liste, avec la forme d'onde, le rôle, la hauteur et la durée de chaque son, et des filtres au-dessus" width="620">

### Mixer

Des inserts numérotés, une vue du vrai routage, et un mixage automatique qui donne chaque réglage avec sa raison et sa
mesure. Tu l'écoutes avant de le garder.

<img src="docs/images/mix.webp" alt="Un mixage proposé par Proof : le niveau avant et après, pourquoi il s'arrête là, et les boutons Avant, Après, Montrer dans le Mixer, Garder et Refuser" width="420">

### Et aussi

- **Démonter un morceau.** Sépare un morceau en quatre stems, ou mets une mélodie en notes, sur ta machine.
- **Lui parler.** Tiens Ctrl droit et dis ce que tu veux. La parole est transcrite sur ta machine ; la phrase attend
  ton Entrée dans le champ de ton assistant.
- **Survivre à un plantage.** Chaque plugin tourne dans son propre processus. S'il plante, la session continue.

## L'IA, et qui reste aux commandes

- **Une seule porte.** Toi, l'IA et la voix passez par le même bus de commandes. Rien n'agit dans ton dos.
- **Tout se défait.** Une demande est une entrée de l'historique : un Ctrl+Z.
- **Elle lit des nombres, jamais ton son.** Du code local mesure l'audio. Un modèle ne lit que les mesures.
- **Les gros retraits t'attendent.** Une demande qui retirerait beaucoup te pose la question, dans la fenêtre de Proof.

L'assistant est le tien. Proof ouvre un terminal dans sa fenêtre et y démarre celui que tu as choisi, Claude Code par
exemple, sur ton compte, branché à Proof par un serveur [MCP](https://modelcontextprotocol.io) local. Proof n'installe
aucun assistant, ne change aucun de ses réglages et ne lit jamais l'écran du terminal. Une clé d'API d'Anthropic est
facultative : avec elle, un modèle décide aussi des réglages du mixage automatique, signale un défaut de ton morceau, et
lit ta phrase quand tu remplaces un son ou demandes un beat entier. [docs/reseau.md](docs/reseau.md) liste chaque
adresse que le code peut joindre.

<img src="docs/images/terminal.webp" alt="Claude Code dans le terminal de Proof, en anglais : il a écrit une ligne de basse aux mesures 1 à 4 de la piste 808. Au-dessus, le reçu de Proof dit ce qui a été fait, avec Refuser et Garder, et la toile montre le nouveau bloc" width="540">

La demande était : « Add a bassline on the 808 in bars 1 to 4 » (« ajoute une ligne de basse sur la 808, mesures 1 à 4 »).

## Ce qu'il ne fait pas encore

- Il ne tourne que sur Windows.
- L'installeur n'est pas signé.
- Il ne met pas une batterie enregistrée en notes.
- Ses fonctions d'IA demandent un téléchargement la première fois (jusqu'à plusieurs centaines de mégaoctets), sauf la
  suite en gris et le mixage par des règles, qui marchent tout de suite.

La [suite prévue](ROADMAP.md) est en anglais, comme les autres pages.

## Licence

[GNU Affero General Public License v3.0](LICENSE). Copyright (C) 2026 Samy B and contributors. Le nom et le logo
[n'en font pas partie](TRADEMARK.md). Proof Studio repose sur [JUCE](https://github.com/juce-framework/JUCE) et
[Tracktion Engine](https://github.com/Tracktion/tracktion_engine) ; [chaque autre composant](docs/third-party-licenses.md)
est listé avec sa licence. Ce dépôt ne livre aucun modèle d'IA : ta machine télécharge chacun à sa source.

Fait par Samy B (conception et développement), Omar S (gestion de projet et marketing, sans code).

<div align="center">

**[proofstudio.fr](https://proofstudio.fr/fr/)** : finis un beat dans ton navigateur, puis télécharge Proof.

<sub>Powered by Tracktion Engine</sub>

</div>
