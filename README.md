<div align="center">

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/images/banner-dark.svg">
  <img src="docs/images/banner-light.svg" alt="The Proof Studio logo: a waveform that ends in a check mark, and the word proof" width="100%">
</picture>

### A music studio for beatmakers, where the AI works through the same buttons as you.

Everything it does is visible, explained, and undone with one Ctrl+Z.

<a href="https://proofstudio.fr"><img src="docs/images/button-site.svg" alt="Try it on proofstudio.fr"></a>

<a href="https://github.com/proofstudio/proof-studio/releases/latest"><img src="docs/images/button-download.svg" alt="Download for Windows"></a>

[Build it](BUILDING.md) · [Roadmap](ROADMAP.md) · [Contribute](CONTRIBUTING.md) · [Français](README.fr.md)

<img src="docs/images/proof.webp" alt="A melody in Proof Studio's piano roll: one note written by hand, the next bars suggested in grey, kept with Tab, then played" width="100%">

</div>

Proof Studio is a free, open source digital audio workstation (DAW) for Windows. You make a beat from the first drum to
the exported file, with your own VST3 and CLAP plugins. The AI helps when you ask. No account, and no API key needed
to make music.

> [!NOTE]
> Proof Studio is in beta. It saves your work continuously, but keep a copy of what matters to you.

## Install

1. Download the installer from the [latest release](https://github.com/proofstudio/proof-studio/releases/latest).
2. Before you open it, check that the file is ours. In PowerShell, compare its fingerprint with the one written in the
   release. If they differ, do not open the file.

   ```powershell
   Get-FileHash $HOME\Downloads\Proof-Studio-*-installation.exe -Algorithm SHA256
   ```

3. Open it. Windows shows "Windows protected your PC": the installer is not signed yet, because a certificate costs
   money, and Windows warns about any program it has not seen often. Click **More info**, then **Run anyway**.

It needs Windows 10 or 11, 64-bit.

## What it does

### Compose

One page, the Canvas, shows the whole song, with the gestures of FL Studio. Double-click a block to open its piano roll
in place. Play from a MIDI keyboard or the computer keyboard.

<img src="docs/images/canvas.webp" alt="The Canvas: a song from bar 1 to bar 11, with the tracks Beat, 808, Chords and Lead as coloured blocks that show their notes" width="620">

### Continue an idea

Write a bar or two and pause: Proof shows what could come next, in grey. Tab keeps it.

<img src="docs/images/next-bars.webp" alt="The piano roll: ten notes already written, then four grey notes that Proof suggests for the next bar" width="720">

### Find sounds

The browser answers "dark short kick" or "808 in A" from an index built on your machine, and builds a coherent kit from
your own samples.

<img src="docs/images/browser.webp" alt="The sound browser: a drum kit listed with the waveform, role, pitch and length of each sound, and filters above" width="620">

### Mix

Numbered inserts, a view of the real routing, and an automatic mix that gives each setting with its reason and its
measurement. You hear it before you keep it.

<img src="docs/images/mix.webp" alt="A mix proposed by Proof: the loudness before and after, why it stops there, and the buttons Before, After, Show in the Mixer, Keep and Discard" width="420">

### And also

- **Take a song apart.** Split a song into four stems, or turn a melody into notes, on your machine.
- **Talk to it.** Hold right Ctrl and say what you want. Speech is transcribed on your machine; the sentence waits in
  your assistant's field until you press Enter.
- **Survive a crash.** Each plugin runs in a process of its own. If one crashes, the session goes on.

## The AI, and who stays in charge

- **One door.** You, the AI and the voice go through the same command bus. Nothing acts behind your back.
- **Everything undoes.** Each request is one entry in the history: one Ctrl+Z.
- **It reads numbers, never your sound.** Local code measures the audio. A model only reads the measurements.
- **Big removals wait for you.** A request that would remove a lot asks first, in Proof's own window.

The assistant is yours. Proof opens a terminal in its own window and starts the one you chose there, Claude Code for
example, on your own account, connected to Proof through a local [MCP](https://modelcontextprotocol.io) server. Proof
installs no assistant, changes none of its settings and never reads the terminal's screen. An Anthropic API key is
optional: with one, a model also decides the settings of the automatic mix, points out one flaw of your song, and reads
your sentence when you replace a sound or ask for a whole beat. [docs/reseau.md](docs/reseau.md) lists every address the
code can reach.

<img src="docs/images/terminal.webp" alt="Claude Code in Proof's terminal: it has written a bassline in bars 1 to 4 of the 808 track. Above it, Proof's receipt says what was done, with Discard and Keep, and the canvas shows the new block" width="540">

The request here was “Add a bassline on the 808 in bars 1 to 4”.

## What it does not do yet

- It runs on Windows only.
- The installer is not signed.
- It does not turn a drum recording into notes.
- Its AI features need a download the first time (up to several hundred megabytes), except the grey suggestions and
  the automatic mix by rules, which work at once.

The [roadmap](ROADMAP.md) says what comes next.

## Build it, understand it, change it

[BUILDING.md](BUILDING.md) goes from a fresh Windows to a running Proof. The core logic alone builds in a few minutes,
without JUCE. [docs/architecture.md](docs/architecture.md) explains the code in one page, and
[docs/first-tasks.md](docs/first-tasks.md) lists real tasks to begin with.

## Licence

[GNU Affero General Public License v3.0](LICENSE). Copyright (C) 2026 Samy B and contributors. The name and the logo are
[not included](TRADEMARK.md). Proof Studio stands on [JUCE](https://github.com/juce-framework/JUCE) and
[Tracktion Engine](https://github.com/Tracktion/tracktion_engine); [every other component](docs/third-party-licenses.md) is
listed with its licence. This repository ships no AI model: your machine downloads each one from its source.

Made by Samy B (design and development), Omar S (project management and marketing, no code).

<div align="center">

**[proofstudio.fr](https://proofstudio.fr)**: finish a beat in your browser, then download Proof.

<sub>Powered by Tracktion Engine</sub>

</div>
