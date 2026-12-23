# How Proof Studio is built

One page to know where things are and why. Read it before your first change; the pages linked at the end go deeper.

```mermaid
flowchart LR
    person([You]) --> ui
    subgraph app["The application (C++20)"]
        ui["Interface<br/>core/ui, core/app"]
        bus[["Command Bus<br/>core/domain"]]
        state[("ProjectState<br/>core/domain")]
        journal[("Project file and journal<br/>core/persistence")]
        engine["Audio engine<br/>core/engine"]
        ui -->|commands| bus
        bus --> state
        bus --> journal
        state -->|projection| engine
        state -->|observed by| ui
    end
    subgraph services["Services (Python, each in its own process)"]
        model["Mixing and short readings by a model"]
        mcp["MCP server"]
        voice["Voice"]
        stems["Stems, notes from audio"]
    end
    assistant(["Your assistant, in Proof's terminal"]) --> mcp
    model & mcp -->|groups of commands| bus
    voice & stems -->|results| ui
    engine <-->|shared memory| plugins["Your VST3 and CLAP plugins<br/>one process each"]
```

## The one idea: a single door

`ProjectState` is the whole project: tracks, patterns, notes, effects, automation. Nothing changes it except a
**command** sent to the **Command Bus**: `note.add`, `plugin.set_parameter`, `track.set_volume`... A command is a small
serialisable value. It is checked, applied, written in a journal, and it knows how to undo itself.

You, your assistant connected through MCP, the voice and the generators all use that same door. That is why
one Ctrl+Z undoes a whole request, why every action can be replayed, and why a test can drive the application without
a screen.

The audio engine is a **projection** of the state. Tracktion's `Edit` is never read as the truth and its undo manager
is never used: `ProjectProjector` compares the state with the `Edit` and makes only the needed changes, matching
objects by identifier, never by position.

## The folders

| Folder | What it holds | Depends on |
|---|---|---|
| `core/domain` | the project model, the commands, music theory, generation, mixing rules, all as pure C++ | nlohmann_json only |
| `core/persistence` | the project folder: SQLite journal, content store | domain |
| `core/engine` | playback, rendering, plugins, sound cards, on Tracktion Engine and JUCE | domain, isolation |
| `core/host`, `core/isolation` | `daw-plugin-host.exe`, the process that runs one plugin, and what it shares with the application | JUCE |
| `core/ui` | the panels, the design tokens, the view models (`src/model`, no JUCE there) | domain |
| `core/app` | the executable: puts everything together, starts the services, holds the self-checks (`Verification*.cpp`) | all of the above |
| `core/tests` | the tests of the domain and of the view models | domain |
| `services` | the Python services, one package each under `src/daw_services` | numpy; more when a feature needs it |
| `workspaces` | which panels are open, as JSON | |

`core/domain` never includes JUCE, Tracktion or the interface. CMake and `scripts/check_hygiene.py` refuse it. This is
what lets you build and test the heart of Proof in a few minutes, on Windows or Linux.

## What happens when you ask for a mix

1. The engine renders each strip and **measures** it: levels, spectrum, overlaps. Local code, same result each time.
2. Rules, or a language model if you gave a key, **decide** from those numbers. The model never receives audio.
3. Guard rails in C++ check the decision: bounds, protected plugins, what may be touched.
4. The settings become a group of commands, tried first. You compare "before" and "after" at equal loudness.
5. "Keep" makes it one entry of the history. "Refuse" leaves the project as it was.

Every AI feature follows these steps: measure, decide from numbers, check, propose, keep or refuse.

## Threads and processes

- The **message thread** owns the Command Bus: the bus refuses any other thread.
- The **audio thread** never locks and never allocates. What it needs reaches it through lock-free queues.
- Long work (export, rendering a sample, reading a song) runs on its own thread or in a Python service, and comes
  back to the message thread as commands.
- Services speak JSON-RPC on a socket of `127.0.0.1`, and prove who they are with a token given at launch. If one
  stops, Proof says so and the rest goes on.

## Before you change something

- **A new command** needs a new `ProjectStore::schemaVersion`, a project of that schema in
  `core/persistence/tests/corpus`, and its description for the assistants. A test fails if one is missing.
- **Identifiers** are made by the caller, never inside `apply()`: a replay must give the same project.
- **A colour, a size, a duration** comes from `core/ui/tokens/tokens.json`.
- **A panel** never sets its own position: layout hosts do.
- **A gesture** is written in `docs/gestes.md` and in `core/ui/src/model/Gestures.cpp` at once, its English in
  `core/domain/anglais.txt`: F1 shows that page. `python scripts/check_hygiene.py --gestures` writes `docs/gestures.md`.
- **A new Internet address** needs its row in [reseau.md](reseau.md).

## Names you will meet

The product is Proof Studio. The code kept its working name: `DAW IA.exe`, the `daw::` namespace, `%APPDATA%\DAW IA`.
The interface was written in French first, so the code names its texts in French, and many tests are in French.

## Go deeper

[Command Bus](command-bus.md) · [Persistence](persistence.md) · [Plugins](plugins.md) · [Network](reseau.md) ·
[Gestures](gestures.md) · [First tasks](first-tasks.md)
