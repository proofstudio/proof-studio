# First tasks

Real defects, each small enough to finish without knowing the whole project, from the easiest to the hardest. Set up
with [BUILDING.md](../BUILDING.md), read [CONTRIBUTING.md](../CONTRIBUTING.md), and before running `ctest` rebuild
with `scripts\build.cmd domain-only` (no JUCE, no submodule, a short build) or, where a task says "engine", with
`scripts\build.cmd windows-msvc-release`.

## 1. Say in plain words that memory ran out

**What happens now.** When a Python service fails, the screen shows a sentence such as "The split
failed: ...". A lost connection and a full disk have a clear ending, but running out of memory does not: the sentence
ends with nothing after the colon, or with a technical line about an array.

**Where.** `services/src/daw_services/failures.py`, function `reason`.

**What done looks like.** A `MemoryError`, with or without a message, gives a sentence that says what to do, in French and
in English as the function already does: for example "la mémoire manque. Ferme d'autres applications, puis
recommence." and "memory ran out. Close other applications, then try again." The other cases do not change. Add the
test next to the one about the full disk:

```
cd services && uv run pytest tests/test_failures.py
```

**Size.** Small. Skills: beginner Python.

## 2. Read a very large whole number without changing its sign

**What happens now.** Project commands and messages between processes are written as JSON. When the reader meets a
whole number too large for a signed 64-bit integer, it forces it into one: 18446744073709551615 comes back as -1, with
no error.

**Where.** `core/domain/src/serialization/Json.cpp`, function `fromJson` (the branch for whole numbers).

**What done looks like.** A whole number above the largest signed 64-bit value is kept as a floating-point number, as
the same reader already does for numbers with a decimal point. Numbers that fit still come back as integers. Add a
test case to `core/tests/SerializationRoundTripTests.cpp`, with the largest value that fits and the first one that
does not:

```
ctest --preset domain-only -R "A whole number too large for 64 bits keeps its sign"
```

**Size.** Small. Skills: basic C++.

## 3. Close the link cleanly when a line is not valid text

**What happens now.** The app and some of its Python services talk over a local socket, one JSON message per line. A
line that is not JSON is ignored, but a line that is not valid UTF-8 stops the reading loop with an exception,
although its own description says it never raises. The link is then never marked as closed, and a request that was
waiting for an answer waits until its time limit.

**Where.** `services/src/daw_services/rpc/__init__.py`, class `Peer`, functions `serve_forever` and `_dispatch`.

**What done looks like.** An unreadable line is ignored, exactly like a line that is not JSON, and the next valid line
is still answered. Whatever ends the loop, the link is closed and every waiting request is told. Create
`tests/test_rpc.py`; `socket.socketpair()` gives you both ends of a link without a network:

```
cd services && uv run pytest tests/test_rpc.py
```

**Size.** Small. Skills: Python, a little about sockets and threads.

## 4. Refuse a damaged MIDI file without stopping

**What happens now.** `daw-services corpus build` counts the notes of a folder of MIDI files, and lists the files it
cannot read instead of stopping. That only works when the reader raises its own `MidiError`. A file cut short in the
wrong place raises `IndexError` or `struct.error` instead, and one damaged file ends the whole run.

**Where.** `services/src/daw_services/harmony/midi.py`, functions `read` and `_read_track`. The caller is `build` in
`services/src/daw_services/harmony/corpus.py`; it should not need a change.

**What done looks like.** `read` either returns a song or raises `MidiError`, never anything else. Files that are read
today give the same notes as before, including the shortened ones it already accepts. Add a test that writes a small
file with `midi.write`, then reads it cut at every possible length:

```
cd services && uv run pytest tests/test_corpus.py
```

**Size.** Small. Skills: Python, reading a binary format.

## 5. Read curly quotes in the track names of old MIDI files

**What happens now.** Older Windows music software writes track names in an encoding called Windows-1252. Proof reads
accented letters correctly, but treats 27 other characters of that encoding, such as the curly apostrophe, the long
dash and the euro sign, as invisible control codes. "Rock’n’roll" loses its apostrophes on the way in.

**Where.** `core/engine/src/MidiFiles.cpp`, function `textOf` (engine).

**What done looks like.** The bytes 0x80 to 0x9F give the characters Windows-1252 defines, and names in UTF-8 or with
accented letters read as before. Add a test case to `core/engine/tests/MidiFileTests.cpp`, modelled on the one about
Latin-1:

```
ctest --test-dir build/windows-msvc-release -R "midi file" --output-on-failure
```

The command has no `--preset` because the presets skip every engine test. This one needs no sound card.

**Size.** Small. Skills: basic C++, text encodings.

## 6. Put a limit on how deeply JSON can be nested

**What happens now.** The JSON reader copies what it parsed with a function that calls itself once per level of
nesting. Nothing limits the number of levels, so a text made of a very long run of opening brackets uses more and more
of the program's stack, and enough of them can crash it. The reader is used on files and on messages from other
processes.

**Where.** `core/domain/src/serialization/Json.cpp`, functions `fromJson` and `read`.

**What done looks like.** Past a named limit, far above what a real project needs (256 levels, for example), `read`
returns the error it already uses for malformed JSON, `ErrorCode::serialisationError`. Text exactly at the limit is
still read. Add a test case to `core/tests/SerializationRoundTripTests.cpp`, one level under and one level over the
limit:

```
ctest --preset domain-only -R "JSON nested too deeply is refused"
```

**Size.** Small. Skills: C++, recursion.

## 7. Do not learn bass lines from a drum kit

**What happens now.** Proof counts the rhythms and intervals of your own notes, so that the notes it proposes resemble
yours. It sorts each row of notes into melody, bass, chords or rhythm. When a whole drum kit is played on one channel
with a neutral name such as "Piste 1", its low notes make it a bass, so your kick and snare teach Proof how to write
bass lines. They also weigh on the key it finds.

**Where.** `core/domain/src/generation/Learning.cpp`, function `learn`. The question "does this channel play drums?"
already has an answer: `playsDrums`, declared in `core/domain/include/daw/domain/generation/Generator.h`. Leave
`roleOfRow` as it is: the feature that adds small human timing variations uses it too.

**What done looks like.** A kit on an unnamed channel is counted as rhythm, and nothing is counted as bass. A real
bass line on an unnamed channel is still a bass. Add a test case to `core/tests/LearningTests.cpp` with both, using
the General MIDI drum notes 36 (kick), 38 (snare) and 42 (hi-hat), some of them struck together:

```
ctest --preset domain-only -R "a drum kit on an unnamed channel teaches no bass"
```

**Size.** Small. Skills: C++, a little music vocabulary.

## 8. Leave the drums out of the project's own key

**What happens now.** On the Direction page, you can follow the key of a reference song or keep your project's own
key. To find your own key, the page adds up all the notes of the project, and leaves out only the channels that play
an audio sample. Drums played by an instrument are counted as if they were pitched notes, and can give a wrong key.
The rest of Proof leaves them out.

**Where.** `core/ui/src/panels/DirectionPanel.cpp`, function `projectKey`. The right reading is the second half of
`keyOfSong` in `core/domain/src/generation/Continuation.cpp`. Do not simply call `keyOfSong`: it answers with the
reference's key first, which is the opposite of what the person asked for here.

**What done looks like.** The part of `keyOfSong` that reads the notes becomes a function of its own in the domain,
used by both, and the page no longer has its own calculation. Add a test case to
`core/tests/DirectionArrangementTests.cpp`: chords in a clear key plus a busy drum kit on an unnamed channel, and a
reference in another key, give the key of the chords. The page itself needs the full build (engine) to compile:

```
ctest --preset domain-only -R "The key read from the notes leaves out the drums"
```

**Size.** Medium. Skills: C++, light refactoring.

## 9. Make a plugin test independent of the tests before it

**What happens now.** The engine test "A CLAP plugin is scanned, and its identity is its own plugin id" passes when it
runs alone, but has failed when the whole test program runs in one go. CLAP is a format for audio plugins. An earlier
test registers a copy of the same plugin under another file name, `plus-tard.clap`, and the later test finds that copy
instead of its own file. `ctest` hides this, because it starts a new process for each test.

**Where.** `core/engine/tests/IsolationTests.cpp` (the test whose name starts with "Relancer on a plugin whose host
never started"), `core/engine/tests/PluginHostingTests.cpp`, and `core/engine/tests/TestSettings.h`, whose function
`engineSettingsFolder` gives one settings folder to all the tests of a process (engine).

**What done looks like.** First reproduce the failure and find how the entry travels from one test to the other; the
shared settings folder is the first place to look. Then make each test start with a clean list of plugins, without
weakening what either test checks. The proof is the existing tests, run together in one process; this may open your
sound card:

```
cd build\windows-msvc-release\core\engine\tests\daw_engine_tests_artefacts\Release
.\daw_engine_tests.exe -tc="*CLAP*,Relancer*"
```

**Size.** Medium. Skills: C++, debugging. Background: [plugins.md](plugins.md).

## 10. Keep the glides when exporting MIDI

**What happens now.** A note can glide: instead of starting a new sound, it slides the sound already playing to its
own pitch. Proof plays it by sending two standard MIDI controllers at the start of the note: number 5, the duration of
the slide, and number 84, the note it comes from. The exported MIDI file contains the note without them, so another
program plays it as an ordinary note.

**Where.** `core/engine/src/MidiFiles.cpp`, function `writeMidiFile`. What to write is already worked out in
`writeNotes`, in `core/engine/src/ProjectProjector.cpp`; the notes that reach `writeMidiFile` still carry their
`glide` flag (engine).

**What done looks like.** The file holds both controllers, at the same instant as the gliding note and before it, with
the values Proof plays. The calculation is shared, not copied. Remember that the duration depends on the tempo at that
note, and that a value in a MIDI file goes from 0 to 127. A song without a glide gives the same file as before.
Reading glides back is not part of this task. Add a test case to `core/engine/tests/MidiFileTests.cpp` that opens the
file with `juce::MidiFile` and looks at the events:

```
ctest --test-dir build/windows-msvc-release -R "midi file" --output-on-failure
```

**Size.** Medium. Skills: C++, the basics of MIDI.

## 11. Follow tempo changes when turning audio into notes

**What happens now.** Proof can listen to a recording and write the notes it hears. They are heard in seconds and must
be placed in beats. The conversion uses one tempo, the one where the recording starts. If the song changes tempo while
the recording plays, every note after the change is written at the wrong beat, although the recording itself keeps its
speed.

**Where.** `core/domain/src/transcription/Laying.cpp`, function `commandsFor`. The list of tempo changes is
`ProjectState::tempoPoints`; a tempo holds until the next point, there are no gradual changes. `secondsAt` in
`core/domain/src/copilot/SongReading.cpp` does the opposite conversion and is a good model.

**What done looks like.** Note starts, note ends and the length of the new pattern all follow the tempo changes. With
a single tempo, the result is the same as before. Add a test case to `core/tests/TranscriptionLayingTests.cpp`. For
example, a recording starts at beat 8 at 120 beats per minute and the tempo drops to 60 at beat 10: a note heard after
two seconds belongs at beat 3 of the pattern, not at beat 4.

```
ctest --preset domain-only -R "Transcription: notes heard after a tempo change"
```

**Size.** Medium. Skills: C++, careful arithmetic. Background: [command-bus.md](command-bus.md).
