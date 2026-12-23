# The Command Bus

This page explains how every change to a project goes through one serialisable command, and what the bus guarantees.
Read it before you add a command, call the bus, or read the journal of a project.

## The rule

`daw::domain::ProjectState` is the only truth about a project. The Tracktion `Edit` is a projection of it: it is
updated from the state, never the other way round, and Tracktion's own `UndoManager` is never used.

Every change to `ProjectState` is a command object that can be written as JSON. There is no exception. This one
mechanism gives undo, the journal on disk, and control by another process (the copilot, or an MCP client).

The code is in `core/domain`: `include/daw/domain/command/` for the bus, `include/daw/domain/commands/` for the
commands. The tests are in `core/tests`.

## Two serialised forms

A command has **two** forms. This distinction is the centre of the model.

| Form | Content | Made by | Read by |
|---|---|---|---|
| `payload()` | the intention, and nothing else | the command | the replay, JSON-RPC, MCP |
| `undoRecord` | the state that the command replaced | `apply()` | `revert()` |

A command rebuilt from its `payload` alone can be executed. This makes the replay possible. It cannot be **undone**
alone: undo needs the `undoRecord`, which exists only after the command has run. The bus keeps both. Both are
`daw::domain::Value` objects.

**A hard consequence:** a command never creates an identifier in `apply()`. The caller creates `clipId`, `noteId` and
the others before the execution, and puts them in the payload. Otherwise the same payload, replayed, would give a
different project.

## The command interface

`command/Command.h` declares what a command answers:

| Method | Role |
|---|---|
| `type()` | the name on the wire, for example `note.add` |
| `payload()` | the intention |
| `apply(state)` | validates first, changes the state second, returns the `undoRecord` |
| `revert(state, undoRecord)` | gives back the state from before |
| `canCoalesceWith(newer)` | whether a newer command may be merged into this one (default: no) |
| `historyPolicy()` | `transient` for the transport commands, see below |
| `reach()` | which screens must redraw: `anything` (default), `notes` or `mix` |

The domain throws no exception. Everything returns `Result<T>`, with a code from `ErrorCode` in `Result.h`:
`invalidArgument`, `invalidPayload`, `unknownCommandType`, `notFound`, `conflict`, `nothingToUndo`, `nothingToRedo`,
`gestureClosed`, `reentrantCall`, `wrongThread`, `typeMismatch`, `serialisationError`, `storageError`.

`CommandRegistry` maps a `type` to a factory. Without it, a serialised command is only text. With it, the command can
run again, in another process or on another day. An unknown type is refused with `unknownCommandType`.
`CommandRegistry::withBuiltinCommands()` in `core/domain/src/command/CommandRegistry.cpp` is the complete list.

## The envelope

```json
{
  "v": 3,
  "id": "01K5X8Q2R7M3N0P4V6W8Y9Z1AB",
  "type": "note.add",
  "at": 1758182400123456,
  "gesture": null,
  "group": null,
  "origin": { "actor": "copilot",
              "context": { "digest": "3f2a…", "byteCount": 8412 } },
  "payload": { "clipId": "...", "id": "...", "pitch": 60, "velocity": 100,
               "startBeats": 0.0, "lengthBeats": 0.25 }
}
```

- `id`: a ULID, 26 characters. It sorts by creation time.
- `at`: microseconds UTC since the epoch, as an integer. No text, no locale.
- `type`: the name registered in `CommandRegistry`, also listed in the manifests of `workspaces/`.
- `gesture`: the identifier of the gesture the command belongs to, or `null`.
- `group`: `{ "id", "label" }` when several commands make one history entry, or `null`.
- `origin`: who asked for the command. `actor` is `user`, `copilot` or `generator`. `context` names what the agent
  acted on. It is a digest in the content-addressed store (see `docs/persistence.md`), never the content itself. It
  is `null` when there is nothing to name.

### Versions

`CommandEnvelope::currentVersion` is what is written; every version from `oldestReadableVersion` on is read.

| Version | Difference | Read as |
|---|---|---|
| 1 | no `origin` | actor `user` |
| 2 | adds `origin`; without it the envelope is refused with `invalidPayload` | no group: one entry per command |
| 3 | adds `group` | the current form |

The provenance is in the envelope, not only in a database column. A replay reads envelopes. A provenance kept only in
a column would be lost as soon as a history travels as text.

The copilot and the generators use the bus like any user. They have no privilege, and the provenance is the trace
they leave.

## Gestures and coalescing

A gesture turns a continuous movement into one history entry. The caller decides it. There is no timer.

```cpp
const auto gesture = bus.beginGesture("volume fader, track 3");
for (/* each frame */)
    bus.execute(std::make_unique<SetTrackVolume>(track, dB), {.gesture = gesture});
bus.endGesture(gesture);
```

Two commands are merged only if all these conditions are true:

1. the caller passes a `gesture`, and it is the open one;
2. the entry on top of the history has the same `gesture`;
3. that entry has the same `origin`: a copilot never continues a gesture that a person started;
4. that entry holds one command and is not a group;
5. `canCoalesceWith()` of the command on top accepts the new one.

Both halves must agree: the type says that it *can* merge, the caller says that it *wants* to. Nothing merges by
accident.

The merged entry keeps the `id`, the date and the `undoRecord` of the **first** command, and the `payload` of the
**last** one. Sixty frames of a fader give one history entry and one envelope in `journal()`. One undo goes back to
before the gesture.

`endGesture` is mandatory. After it, the next command opens a new entry, even with the same type and the same target.
Opening a second gesture closes the first. An undo closes the open gesture. A command that names a closed gesture is
refused with `gestureClosed`.

## Groups

`executeGroup(commands, {.label = "...", .origin = ...})` runs several commands as one history entry, undone by one
undo. The label is required and holds at most 120 bytes. An empty group is refused.

- A group is **all or nothing**. When one command fails, those already applied are reverted in reverse order. The
  error of the failing command is returned, no observer is told, and nothing is written.
- Undo reverts the commands in reverse order. Redo applies them again in order.
- Observers receive one receipt per command. `closesGroup` is true on the last one only.

`executeSerializedGroup()` does the same from envelopes, which must all name the same group. The replay uses it.

## Transient commands

The transport commands have the policy `HistoryPolicy::transient`: `transport.play`, `transport.stop`,
`transport.set_position`, `transport.set_loop` and `transport.set_mode` (`"song"` or `"pattern"`).

They are validated, and the observers are told. They leave no history entry and no journal row, and they keep the redo
stack. Otherwise a project would start to play when it opens.

A transient command cannot be reverted. If it runs inside a group that fails later, it stays applied.

## What the bus guarantees

- A new history entry empties the redo stack.
- A command that fails leaves no trace: the state is unchanged, there is no entry and no success notification.
- Observers are told after the change, before the method returns. A call to the bus from an observer fails with
  `reentrantCall`.
- The bus remembers the thread that built it and refuses the others with `wrongThread`, in release builds too.
  `rebindToCurrentThread()` hands the bus over to another thread, on purpose.
- Beyond `BusLimits::maxUndoDepth` (512 by default), the oldest entry is dropped and `onHistoryTruncated` is called.
  This never changes the project.
- `setRefusalListener` is told of each refused `execute`, group, undo or redo.

### From another thread

In the application, the bus belongs to the JUCE message thread. The copilot and the MCP door read a socket on another
thread. They use `CommandQueue`: `submit()` takes a list of `{type, payload}` steps, a label and an origin, and
returns a future. The message thread calls `drain()`, which executes them. With a label, the steps make one history
entry. Without a label, each step makes its own.

## `journal()` is not the journal on disk

`CommandBus::journal()` returns the envelopes of the undo stack, in order, after merging. Replayed on an empty
project, they give the same state, identifiers included, as long as the stack was never truncated or cleared.

The journal on disk is something else. `core/persistence` writes an append-only sequence that keeps everything,
undone commands and the undos themselves included. See `docs/persistence.md`.

## The commands

The tables below say what each family does. "Merges" names the target that two commands must share to be merged in one
gesture. A blank cell means that the command never merges.

### Tracks and buses

A project has channels (tracks that play) and inserts (buses of the mixer, 125 at most). A channel sends its sound to
an insert or to the master.

| Type | What it does | Merges |
|---|---|---|
| `track.add` | creates a channel; with `insertId`, also its own insert, as its output | |
| `bus.add` | creates an insert | |
| `track.remove` | removes a channel or an insert; the master is refused | |
| `track.rename` | changes the name | |
| `track.reorder` | moves to an index; an index past the end means last | per track |
| `track.set_volume` | volume in dB, from -100 to +6 | per track |
| `track.set_pan` | position in the stereo field, from -1 to +1 | per track |
| `track.set_muted` | switches the track off or on | |
| `track.set_solo` | separate from mute; `ProjectState::isAudible` decides what is silenced | |
| `track.set_role` | the role in the mix (kick, bass, ...); `null` lets the application guess | |
| `track.set_channel_pitch` | the pitch a new step plays; existing notes do not change | per track |
| `track.set_sample` | the sample that the channel plays | |
| `track.set_output` | the insert that receives the sound; none means the master; a loop is refused | |
| `track.set_send` | creates or changes a send after the fader | per track and bus |
| `track.remove_send` | removes a send | |

`track.reorder` carries an index, never "move up". A relative verb would replay differently from another state.

The `undoRecord` of `track.remove` holds everything that left with the track: its place, its rows in each pattern, its
audio clips and its automation. For an insert, it also holds the outputs and sends that pointed to it.

### Patterns, blocks and playlist lines

| Type | What it does | Merges |
|---|---|---|
| `pattern.create` | an empty pattern: content, without a position | |
| `pattern.add_track` | opens the row of a track in a pattern | |
| `pattern.set_length` | the length; notes past the end are kept, never cut | per pattern |
| `pattern.rename`, `pattern.remove` | a removed pattern takes its blocks with it | |
| `pattern.place` | puts a pattern on the timeline, whole or in part; no note is copied | |
| `placement.move` | changes the beat or the line of a block | per block |
| `placement.trim` | changes which part of the pattern a block plays | per block |
| `placement.set_repeat` | the block repeats its pattern instead of playing it once, then silence | |
| `placement.remove` | removes a block | |
| `lane.create`, `lane.rename` | a playlist line | |
| `lane.move` | changes the place of a line | per line |
| `lane.set_muted` | a muted line is silent; its channels still play elsewhere | |
| `lane.remove` | removes a line and the blocks on it | |
| `clip.create_midi` | a pattern of one row **and** its block, in one command | |

### Notes

| Type | What it does | Merges |
|---|---|---|
| `note.add` | adds a note; fails if the row does not exist | |
| `note.remove` | the `undoRecord` holds the whole note and its index | |
| `note.move` | pitch and start, never the length | per note |
| `note.resize` | the length, never the start | per note |
| `note.set_velocity` | the velocity | per note |
| `note.set_lyrics` | one syllable per note, for the sung voice; `-` holds the previous one | |
| `note.set_glide` | the note makes no new sound: the sounding one slides to its pitch | |
| `note.quantize` | moves starts to a grid in beats; lengths do not change | |
| `note.transpose` | shifts by an interval | |

### Audio, samples and automation

| Type | What it does | Merges |
|---|---|---|
| `audio.place`, `audio.remove` | an audio clip on the timeline; its sample is named by digest | |
| `audio.move` | changes its beat or its line | per clip |
| `sample.edit` | how a sample is played (start, fades, pitch, ...), written whole | |
| `automation.create_line`, `automation.remove_line` | the curve of one target | |
| `automation.add_point`, `automation.remove_point` | a point of the curve | |
| `automation.move_point`, `automation.set_curve` | the place of a point, the shape after it | per point |
| `automation.write` | replaces the points between two beats; creates the line if needed | |

### Plugins, tempo and project

The `plugin.*` commands are described in `docs/plugins.md`, the tempo commands below.

| Type | What it does | Merges |
|---|---|---|
| `project.set_time_signature` | one per project; it moves no sound | per project |
| `direction.set` | what was read from the reference songs: numbers only, never their audio | |

## Commands that carry a list

`note.quantize`, `note.transpose`, `note.set_lyrics` and `note.set_glide` take a list of note identifiers, never "the
selection". A selection lives in the interface. It is not in the journal, it cannot be undone, and two windows on the
same project would have two of them. The interface reads its own selection and puts the identifiers in the payload.
Every other caller does the same.

These commands are **all or nothing**. Each note is read and checked before the first one changes.

`note.transpose` refuses to leave `[0, 127]` instead of clamping. With clamping, twelve semitones down and then up
could give another chord, and undo would no longer be the inverse of the command. For the same reason its `undoRecord`
holds the interval, not the old pitches.

## Pan and its law

`track.set_pan` carries a position in `[-1, +1]`, never a pair of gains. The projection turns the position into gains.
A payload with gains would freeze the law in every journal already written.

`core/engine/include/daw/engine/ProjectProjector.h` holds two laws:

| Strip | Law | Why |
|---|---|---|
| channel | `PanLaw3dBCenter` | constant power: the level does not change across the field |
| insert, master | `PanLawLinear` | unity gain at the centre: a signal that only passes through is untouched |

The law is written on each volume plugin at each projection. Tracktion's `getDefaultPanLaw()` is a mutable global of
the process: a project that relied on it could sound different on two machines.

With `PanLawLinear`, the right gain is `g + pan * g`. Fully to the right, it is `2g`: 6 dB louder. This is why
channels do not use it.

`core/engine/tests/PanProjectionTests.cpp` measures the rendered level of each side. It computes the expected ratio
from the definition of the law and never asks Tracktion for it. A test that asks Tracktion what Tracktion does would
agree with any law.

There is no stereo width command: Tracktion has no plugin for it.

## The tempo is a sequence

A project holds a sorted list of `TempoPoint`. The list is never empty, and its first point is always at beat 0.

| Decision | Reason |
|---|---|
| points are placed in **beats**, never in seconds | clips and notes are in beats, so no content moves |
| a point has an **identity** | a command that named a beat would hit another point after a move |
| the identifier of the first point is **constant** | nobody creates it; two empty projects must be equal |
| no curve between points | a tempo holds until the next point |

| Type | What it does | Merges |
|---|---|---|
| `tempo.insert` | adds a change; the caller gives the identifier | |
| `tempo.remove` | the `undoRecord` holds the whole point | |
| `tempo.set_bpm` | changes the tempo of a point, from 20 to 300 BPM (Tracktion's limits) | per point |
| `tempo.move` | moves the point, without changing its tempo | per point |

The first point refuses `tempo.remove` and `tempo.move`. Its tempo changes like any other. Two points cannot share a
beat.

`ProjectState::fromValue` also accepts a plain number for `"tempo"`. It means one point at beat 0.

### The proof is a duration

Reading `edit.tempoSequence` back would only prove that a number was stored. A tempo is a speed: it changes how long
the music lasts. `core/engine/tests/TempoProjectionTests.cpp` measures the offline render.

| Sequence | Rendered duration |
|---|---|
| 8 beats at 120 BPM | 4 s |
| 8 beats at 240 BPM | 2 s |
| 4 beats at 120, then 4 at 240 | 3 s |
| the same change, two beats later | 3.5 s |

## The pattern model

Content and position are separate. This makes the playlist possible.

| Entity | What it holds | What it does not hold |
|---|---|---|
| `Clip` | a track and its notes: the **row** that a track plays in a pattern | a start, a length |
| `Pattern` | a name, a length, at most one row per track | a position |
| `Placement` | a pattern, a beat, a line; offset, length and repeat when they were set | notes |
| `Lane` | a playlist line: a name, muted or not | a track |
| `AudioClip` | a track, a sample, a beat, a line; it is not in a pattern | notes |

They refer to each other by identifier, never by position in a list.

A pattern placed eight times is changed by **one** command: the eight blocks hold no note. In song mode, the
projection makes one Tracktion clip per pair (block, row). This is the only place where content and position meet.

`clip.create_midi` has the payload `trackId`, `clipId`, `startBeats`, `lengthBeats`. The identifiers of its pattern
and of its block are **derived from the bytes of `clipId`**, never drawn at random. The rule "no command creates an
identifier" holds, and projects written before patterns existed (schema 3 and older) replay unchanged.

## What the domain does not link

`core/domain` links neither JUCE, nor Tracktion, nor `core/ui`. CMake fails to configure if it does, and a static
check in CI refuses the includes.

nlohmann/json is used **only** in `core/domain/src/serialization/Json.cpp`, linked as `PRIVATE`. It appears in no
header. Commands only handle `daw::domain::Value`.

## Adding a command

1. Write the class in `core/domain/include/daw/domain/commands/`, with a static `commandType` and `fromPayload`.
2. Register it in `CommandRegistry::withBuiltinCommands()`.
3. Describe it in `core/domain/src/copilot/Tools.cpp`, the tools offered to the copilot. A test compares this table
   with the registry, in both directions.
4. Raise `ProjectStore::schemaVersion`, and add a project of that schema to the corpus: see `docs/persistence.md`.
5. Test the inverse: apply, revert, and compare the whole state.
