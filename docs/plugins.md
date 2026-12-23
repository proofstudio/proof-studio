# Plugins

This page explains how Proof Studio finds, hosts, isolates and records the VST3 and CLAP plugins of the user. Read it
before you change the plugin host, the parameter bridge or the `plugin.*` commands.

## 1. Three formats

A project names a plugin with a `PluginRef`: a format, a stable identifier and a readable name. It **never holds a
path**. A project must survive a plugin that moved on the disk, and a change of machine.

| Format | Identifier |
|---|---|
| `VST3` | Tracktion's identity string: format, name, manufacturer, unique id |
| `CLAP` | the CLAP identifier of the plugin, for example `com.u-he.diva` |
| `internal` | an effect or an instrument of Proof itself, for example `daw.eq` |

`PluginCatalogue::find` looks for the same format and identifier, then for the same format and name. A plugin that is
not installed is never replaced by another. It stays in the project, `ProjectProjector::missingPlugins()` names it,
and its sound comes back when it is installed again.

### Internal effects and instruments

`core/domain/include/daw/domain/project/InternalEffects.h` lists them with their parameters: `daw.eq`,
`daw.compressor`, `daw.limiter`, `daw.reverb`, `daw.delay`, and one instrument, `daw.piano`.

Their parameters are in real units (Hz, dB, ms, ratio), not in 0..1. Their whole state is their parameters, so they
never have a blob. They run in the process of the application. The automatic mix only changes these effects. The
plugins of the user stay opaque to it: it never removes or bypasses them.

`daw.piano` goes only on a channel, once, first in the chain, and never with a sample.

## 2. Two kinds of state

A hosted plugin puts two things in a project. They have neither the same size nor the same rhythm.

| | `PluginParam` | `StateBlobRef` |
|---|---|---|
| What | one value from 0 to 1 per touched parameter | the opaque binary state of the plugin |
| Size | a few bytes | up to tens of megabytes |
| Rhythm | continuous, during a gesture | at one moment, when it is captured |
| In `ProjectState` | the value | the digest only |
| In the journal | one command per value, merged by gesture | `{digest, byteCount}` |

The `params` list is **sparse**: it holds only the parameters that were touched. Some plugins have thousands of
parameters. Storing them all would put megabytes of JSON in each copy of the state.

A parameter that is not in the list means "the value of the blob, or else the default of the plugin". The order is
fixed, and `ProjectProjector::reconcilePlugins` is the only place that applies it: **the blob first, the parameters
over it**.

### What a project does not know

Between two captures, a running plugin holds an internal state that the project does not know: a loaded preset, a
chosen sample, everything that is not a parameter. For this reason the projector pushes a blob only when its digest
has changed. Pushing it again would erase what the user has just done in the window of the plugin.

**Current limit:** `plugin.capture_state` is complete in the domain, the projection and the tests, but the application
never sends it. After a reload, a plugin gets back its parameters from the project, not the rest of its internal
state.

## 3. The content-addressed store

Bytes never travel in a payload. They go to `ContentStore`, in the `blobs/` folder of the project (see
`docs/persistence.md`), under the name of their BLAKE3-256 digest. The store does not know what it holds: a plugin
state, a sample, a recording and a generated sound go in by the same calls.

- **No duplicates**: two instances with the same state are stored once.
- **Nothing changes**: a digest never names other bytes, so a capture can always be undone.
- **Checked**: a read computes the digest again and refuses damaged bytes.

A blob is written to a `.part` file and then moved. A crash cannot leave a file whose name lies about its content.

## 4. The commands

They follow the general rules of `docs/command-bus.md`. No command creates an identifier in `apply()`: the caller
does.

| Type | Payload | `undoRecord` |
|---|---|---|
| `plugin.insert` | `trackId`, `plugin{id, ref, bypassed, params, state}`, `index` | `{pluginId}` |
| `plugin.remove` | `pluginId` | the whole instance, its track, its index, its automation |
| `plugin.move` | `pluginId`, `index`, optional `trackId` | the old place |
| `plugin.set_bypassed` | `pluginId`, `bypassed` | the old value |
| `plugin.set_sidechain` | `pluginId`, optional `sourceId` | the old source |
| `plugin.set_parameter` | `pluginId`, `paramId`, `value` | `{existed, value}` |
| `plugin.capture_state` | `pluginId`, `state{digest, byteCount}` | the old state |

- `plugin.set_parameter` is the only one that merges, and only with a movement of the **same** parameter of the
  **same** plugin. Two knobs moved in one gesture stay two history entries.
- `existed` says whether the parameter was in the list before. Undoing the very first touch **removes** the entry
  instead of writing a default value. The parameter goes back to the blob.
- `plugin.move` changes the place in the chain, or the track. The running plugin is moved, not created again, and
  keeps its automation.
- `plugin.set_sidechain` works on the internal compressor only. It names the track that the compressor listens to.

## 5. Scanning

The list of installed plugins belongs to the machine. It is not in `ProjectState`, not in the journal, and cannot be
undone. `PluginCatalogue` keeps it in `plugins.xml`, in the settings folder of the application. It can be read and
deleted by hand.

- **It is kept.** Starting the application scans nothing. A scan opens only new files and files whose modification
  date changed.
- **It runs in a child process.** `EngineHost` asks Tracktion for a separate process. The first thing the application
  does at start is to check whether it was started as a scanner.
- **It has a blacklist.** `plugins-scanning.txt` names the plugin that is being opened. If that plugin takes the
  scanner down, it goes to the blacklist at the next start and is not tried again.

A `.clap` file can hold several plugins. Each one is named `<path>|<CLAP identifier>` in this list.

## 6. One process per plugin

Each VST3 or CLAP instance runs in its own process, `daw-plugin-host.exe` (`core/host`). A plugin that crashes stops
alone: the application and the other plugins go on.

| Folder | Role |
|---|---|
| `core/isolation` | what both sides share: the layout of the audio block in shared memory, the messages |
| `core/host` | the host process, which loads the plugin and opens its window |
| `core/engine/src/isolation` | the side of the application |

The application still sees a `juce::AudioPluginInstance` (`RemotePluginInstance`). The parameters keep their
identifiers, so a project does not depend on the isolation.

**Audio.** A block goes to the host and comes back within the same audio block: isolation adds no latency. The host
has half of the period of the audio device to answer, and the plugins of one path share this time. If the answer is
late, the block is silent for that plugin and is counted. Its MIDI messages go first with the next block. An offline
render waits for the plugin instead.

**A dead host.** The plugin is bypassed: an effect lets the sound through, an instrument is silent. « Relancer »
("Restart") starts a new host and gives it the last copy of the plugin state. The host sends this copy after a change,
at most once a second. It is kept in memory, not in the project.

**Sleep.** A plugin that stays under -90 dBFS, without a note or a parameter change, for 10 seconds or for its
announced tail if it is longer, is not called any more. A note, a parameter or a sound wakes it in the same block. It
never sleeps during a render, while its window is open, or while the transport runs.

**Start.** When a project opens, the hosts start in parallel. A plugin added later is in the project at once, and is
shown as « démarre… » ("starting…") until its host answers.

## 7. The CLAP host

JUCE and Tracktion host VST3. The versions used here do not know CLAP, so Proof has its own adapter over the CLAP SDK
headers. It is a `juce::AudioPluginFormat` added to the `pluginFormatManager` of Tracktion
(`core/engine/include/daw/engine/ClapPluginFormat.h`, `core/engine/src/clap/`). From there on, `ExternalPlugin` hosts
a CLAP without a change. The scan, the projection, the parameter bridge and the commands have no branch on the format.

**Supported:** audio ports, notes (as MIDI when the plugin accepts it, else as CLAP note events), parameters with
gestures, `clap.state`, and `clap.gui` embedded on Win32 and X11.

**Not supported:** note expressions, polyphonic modulation, remote controls, surround layouts, the timer and
file-descriptor extensions, preset discovery.

`process()` takes no lock and allocates nothing. Parameter movements cross the thread boundary through rings with
atomic indices, in both directions.

The *thread-check* extension of CLAP does not say which system thread runs. It says **which role the current call
has**. `process()`, `start_processing()`, `stop_processing()` and `reset()` all belong to the audio role. Only the
host knows that no audio callback runs at the same time, so the host declares the role, with a `ScopedAudioThreadRole`
around the exact call. Some plugins refuse these calls otherwise, and they are right.

## 8. The parameter bridge

The user turns a knob in the window of a plugin. `ParameterBridge` turns this movement into `plugin.set_parameter`
commands, inside a gesture. One turn of a knob is one history entry.

1. **Threads.** A plugin can report from the audio thread, and the bus refuses every thread but its own. The movement
   goes through a lock-free ring and becomes a command later, on the message thread. The project sees a **sampled**
   path of the knob. The value at the end of the gesture is exact.
2. **Echo.** When the projector writes a value, the plugin reports it back. Three guards stop the loop: the bridge is
   silent while the projector writes, a value that the project already has gives no command, and the projector writes
   only what differs.
3. **Identity.** An `ExternalPlugin` lists the parameters of Tracktion (`dry level`, `wet level`) **before** those of
   the plugin. The first parameter by index would be Tracktion's. `core/engine/src/HostedParameters.h` keeps only the
   parameters of the plugin.

A parameter that has an automation curve is ignored here: the movement comes from the playback, not from a hand.
The bridge follows the hosted plugins of the tracks, not those of the master.

## 9. Tests

The tests measure a signal that leaves the `Edit`, never a pointer that is not null.

- `core/engine/tests/clap_fixture/` is a **real CLAP plugin** built by this repository: a sine, one gain parameter, a
  binary state that holds the gain, and a gesture around its own parameter change. On demand it also crashes or
  answers late, for the isolation tests. A host cannot be tested against a mock.
- `PluginHostingTests.cpp`, `PluginPersistenceTests.cpp` and `IsolationTests.cpp`, in `core/engine/tests`, render the
  `Edit` offline and measure its level. They have the ctest label `audio` and do not run in CI.
- An environment variable names a real plugin of your machine: `DAW_TEST_VST3` or `DAW_TEST_CLAP` for an instrument,
  `DAW_TEST_VST3_EFFECT` for an effect.

The test presets leave the label `audio` out, so call ctest on the build folder. In PowerShell:

```powershell
$env:DAW_TEST_VST3 = "C:\Program Files\Common Files\VST3\MySynth.vst3"
ctest --test-dir build/windows-msvc-release -L audio --output-on-failure
```

Without the variable, the test is skipped and says so. With the variable and no sound, the test fails.

To listen to a plugin in the application, on three notes, in a throwaway project:

```powershell
& "DAW IA.exe" --demo --plugin "C:\Program Files\Common Files\VST3\MySynth.vst3" --project "$env:TEMP\try.dawproj"
```

`DAW IA.exe` is the file name of the application.
