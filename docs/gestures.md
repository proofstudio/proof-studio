# Proof Studio, every gesture

Page by page, exactly what F1 shows on the page under the pointer. Written from the French page
([gestes.md](gestes.md)) and `core/domain/anglais.txt` by `python scripts/check_hygiene.py --gestures`:
change those, not this file.

## The Canvas (F5) (`canvas`)

| Gesture | What it does |
|---|---|
| P, B, C, E | the tools, as in FL: Draw, Paint, Slice, Select (also at the top of the Canvas; above an open piano roll, their icons and their letters; each one's tooltip says what it does) |
| Draw: click on a track | places the current pattern, on the bar (Shift: on the beat); held, the clip follows your hand |
| Paint: drag on a track | places the pattern end to end up to the pointer |
| Slice: click a clip | cuts it in two, on the beat (Shift: on the step) |
| Select: drag in empty space | selects the clips |
| click in empty space, with clips or notes selected | deselects them, without placing or writing anything; the next click places, like FL; what a click has just placed, written or grabbed doesn't count as a selection |
| drag the edge of a clip | shortens or lengthens it; past its pattern, silence, unless “Repeat the pattern in the clip”; selected with others, its right edge shortens or lengthens them all by the same amount, down to one bar |
| drag a clip | moves it, with the selection |
| Shift + drag a clip | duplicates it: the clip stays, and the copy follows your hand until you let go (on the beat while Shift is held), then stays selected; several selected clips go together; one history entry |
| double-click a clip | opens its pattern: with several channels, all its rows at note scale, without a piano roll (a click places a hit in a sampler's row, a double-click in a row opens its channel's roll); with a single channel, or in a channel's strip, its piano roll open in the track, framed on its notes; with Draw, a double-click in a track's empty space places the clip, then opens it |
| double-click an audio clip | opens its sample's page |
| right-click a clip | removes it |
| Alt + right-click a clip | “Make unique”, “Repeat the pattern in the clip”, “Humanize the selected notes”; on an audio clip, the stems and “Turn into notes” (on a new channel) |
| Ctrl + drag | selects the clips, or the notes at note scale |
| Ctrl+A, Ctrl+C, Ctrl+X, Ctrl+V, Ctrl+B, Del | select all, copy, cut, paste, duplicate, remove: the notes of the open piano roll, otherwise the clips |
| wheel, Shift + wheel | scrolls the tracks, the time |
| Ctrl + wheel | zooms all the way to the notes |
| F, Shift+F | frames the selection, otherwise the clip under the pointer at note scale; shows the song |
| ruler: click, drag | the playhead follows your hand |
| ruler: right-click and drag | the loop, on the bars; a right-click alone removes it |
| pointer on the ruler | the reference's sections, as a band |
| “Arrange like the reference”, top right | places the patterns on the reference's sections, played at once; “Keep” or “Discard” |
| “…”, after the Canvas tools when the row is narrow | what no longer fits there: the snap and “Arrange like the reference” |
| a sampler's strip: click or drag | writes steps; right-click: erases them; double-click: its piano roll, at every pitch (the sample played away from its root), without painted steps |
| double-click in a strip | opens its piano roll, over almost the whole height of the Canvas, two octaves at least, framed on the clip's notes if it is in a clip: the other tracks become 18 px edges, and the track's other channels a stack of rows above the roll, five in view, the rest counted (“+19”) |
| click “+ New track” | an empty track, at the bottom; a clip dragged onto it makes one too |
| click a track's name | opens its clip on screen (otherwise its first clip that has notes): the piano roll of its channel, or of the first one that has notes, framed on them; a double-click renames the track |
| drag a track's name up or down | puts it in that place, its clips with it, in one history entry |
| the light at the end of a track's name: click, right-click | the click mutes the track or unmutes it: its clips and its audio no longer play, its channels still play on the other tracks; the right-click leaves it playing alone, the others muted, in one history entry; a right-click on the track playing alone unmutes them all; hidden while a piano roll is open |
| piano roll: the bar on the right | the 128 pitches, a mark for each pitch that has notes; the other tracks stay within reach of the wheel, on their edges |
| piano roll: wheel, click a key, drag | scrolls through the 128 pitches; plays the key, then each key the mouse reaches |
| piano roll: Ctrl + wheel on the keyboard | the row height, the note under the mouse kept under it, smooth on a trackpad; kept for this machine, never in the project |
| piano roll: the handle at the end of the ruler, held, drag up or down, or the wheel | the row height, from 8 to 48 units, the note at the center of the view kept at the center; kept for this machine, never in the project |
| piano roll: drag the top edge of the velocity | makes it taller or shorter, from 32 units to half of the roll's space, which gives or takes back its rows; kept for this machine, never in the project |
| “Scale”, to the right of the tool row, piano roll open | chooses the lit rows: the Direction's key, none, or one of the twenty-four scales; keys outside the scale are dimmed like their rows, the tonic outlined; kept for this machine, never in the project |
| the name of the roll's channel followed by a “▾”, in the tool row, piano roll open | FL's channel menu: every channel of the rack, checked when it has notes in the pattern, the roll's own in the accent color; the one you choose becomes the roll's channel (its row opens at its first note); the wheel on the name moves to the next channel that has notes (Ctrl: to all of them); in a narrow row, the channel's name is cropped first, the bar only goes away as a last resort; “Keep” and “Discard” (a waiting suggestion) and “Cancel” (a split in progress) keep their place; the area's text (“Arrange like the reference”, the question, the progress, the failure) gives way, compacted, hidden under 140 px |
| click in a row of the stack, piano roll open | places a hit for that channel, at its own pitch, without opening its roll; dragging places more; right-click: removes what starts there; double-click: gives it the roll, without writing a hit |
| wheel on the stack, or click its counter (“+19”), piano roll open | scrolls the rows of the other channels; the click shows the next ones, then returns to the first |
| Alt+V, piano roll open | shows or hides the notes of the pattern's other channels under the roll's own (FL's ghost notes), for this session |
| “Add a channel”, under the clip's strips, piano roll closed (open, its channel menu lists the whole rack) | the list of channels the pattern doesn't have yet, to add them to it |
| “Detach”, the icon at the end of the tool row, piano roll open (its name in a tooltip) | the roll moves to a large window of its own, which a second screen can take: the same channel, the scale, the zoom, the selected notes; the Canvas keeps the song, its strip closed; “Attach”, in the window's bar, or closing it, puts it back open in its strip; for this session |
| a pause of a second and a half after a note written by hand, piano roll open or large window | “the next bars”, in gray: what comes after the row, from the bar line after its last note, one to four bars, the written unit taken up again as A, A' or B, in the key, over the chords of the other rows; during playback too, heard the next time the playhead comes around, loop and playhead left alone; never during a press or a drag, a take, a Humanize preview or an open generation; nothing is written; when they don't come, the roll says why where they would have been, until your next gesture |
| the next bars in gray: Tab; Alt + wheel on them; Space; Esc, a click | keeps them, in one history entry, the pattern's length reworked as if by hand; shows others, the other way shows the previous ones; plays them with the row, from the unit taken up to their end, Space stops it (during playback, Space stops playback, the next bars stay); erases them without writing anything (the click also does what it does) |
| Alt+S, or click “Next bars · Alt+S”, after “Scale” | turns the next bars off or back on, for this machine; the line says where they stand (“Next bars off”) |
| on an empty project: “Start from a song I like”, “Start from a kit”, “Start empty”, “Your first beat”, “Make me a beat” and its box, “Open a project…”; drop a file on the Canvas | the song read on your machine (20 to 60 s), its card in the Proof panel; the Kit page, your samples measured or a kit chosen, “Place kit and drums” places it with a starting drum pattern at the project's tempo; the empty Canvas; Proof's sounds in the rack, a channel per sound, and a pattern ready in PAT (one Ctrl+Z removes them), then Show me, step by step, without a key: their steps, four bars, SONG then Space; a whole song written by Proof, from the sentence typed in the box (Enter, “dark trap at 140”) or of its own choosing, one history entry per step, its card in the Proof panel; another project, like File > Open; a file of 10 s or more is read as the song, a shorter one placed as a sample; they go away at the first gesture on the Canvas, once per launch |
| right-click a clip > Export this pattern as MIDI… | its pattern's notes, from its start, as standard MIDI: one track per channel, the velocity, the project's tempo and time signature |
| drop a .mid file on the Canvas | a new pattern under the pointer, on its track (below the tracks, a track of its own), named after the file, one channel per track that has notes, its notes and their velocities; the file's tempo and time signature only in a project that plays nothing yet, otherwise the history says “kept the project's tempo”; one Ctrl+Z removes it; a file that can't be placed says why |
| piano roll: click, drag a note | writes one, at the length of the last note clicked, even after the end of the clip, and the note sounds as long as the click is held (never during a take); moves it (with the selected notes) up to the same limit as Shift + right: notes already past their limit follow the group without being pulled back; its edge lengthens it (with the selected notes, by as much, down to one snap step) |
| piano roll: right-click a note | removes it, in one history entry |
| “Add my melody”, on the card that follows “Your first beat” | an empty “Melody” track for the piano, placed at bars 1 and 3, the A minor scale lit if no key is known (one Ctrl+Z removes it); then “Show me”, step by step: your notes, listening, the next bars in gray; at the end, a card leads to the mix or the export |
| Shift + drag a note | duplicates it: the note stays, and the copy follows your hand until you let go, then stays selected, same length and same velocity; the selected notes go together; one history entry; next to a note, Shift + drag draws a generation zone |
| Ctrl+Q; up and down arrows, alone or with Shift; Shift + left and right | quantizes the selected notes; transposes them by a semitone (Ctrl: an octave); moves them by a step, all or none, from the start of the pattern to the end of the clip if it has a length of its own (the left half of a cut, a dragged right edge), otherwise to the next clip, the end of the pattern following its last note; a pattern placed several times has the shortest of those limits among the clips that show the note (the left half of a cut doesn't show a note located after the cut: it doesn't limit it), whichever clip the note is selected through; past a pattern length set by hand, a note always goes through, silent; notes already past their limit follow the group, which stops when the ones inside reach theirs, the spacing kept, and if all of them are past it nothing moves to the right (a note outside the clip gets to move with the group, unlike in FL); the arrows alone kept, a difference from FL (Shift only); while playing on the keyboard (Ctrl+T), left and right change the octave, except with Shift |
| “Quantize (1/16)”, top right after a take played on the keyboard | quantizes the take's notes to the roll's snap step, in one entry; one Ctrl+Z gives back the take as played; “Leave it” removes the suggestion without writing anything; it also goes away at your next gesture |
| Ctrl+H, or Alt + right-click > “Humanize the selected notes” | “Humanize with Proof”: the selected notes moved off the grid and their velocities varied according to their role (strummed chords, a melody that breathes, a tight bass, kick, snare, hi-hat), 20 ms and 12 of velocity at most, played at once in PAT; top right: the role (a click changes it), the amount (a click: 10, 25, 50, 100%; the wheel: 5%), “Before” or “After”, “Keep” or “Discard” (Esc); one history entry; the same preview through the Proof panel's “Humanize” (the selected notes, otherwise the clip's) and through “humanize” in the generation window |
| Ctrl+L, with notes selected | “Lyrics”: a typed line, cut into syllables and written under the notes, one each in time order; “pa-pers” splits a word over two notes, “-” alone holds the previous syllable, the notes after the last syllable sing nothing; Enter writes, in one history entry; Esc puts it back |
| Alt+G, with notes selected | they slide, like FL's slide: with no sound of their own, the sounding note goes from its pitch to theirs over their length, a rising line at their start; when all of them already slide, they stop sliding; one history entry; a channel's sampler slides, a synth or a plugin only if it reads portamento |
| Alt + wheel on a note | its velocity; on a selected note, that of every selected note, each by as much (Ctrl + wheel is the zoom) |
| Alt + drag from empty space (a roll's empty space too), then Ctrl+G | a generation zone, then the request: Enter gives the notes from Proof's rules, in gray, right away; Esc or Del forgets it, without removing anything |
| “Ask your AI”, in the Ctrl+G window | your sentence and the chosen place (the channel and its bars, or the song's tracks) are written into your AI's field, in the “Proof” panel's terminal; nothing is sent before you press Enter |
| Alt held while dragging a note, a clip, an audio clip or their edge, or while slicing | without snap, to the pixel, with the selection; pressed before or during the drag; released, the snap comes back |
| “Snap: 1/16”, tool row of the open piano roll; “Snap: Bar”, after the Canvas tools | your hand's step: the beat (1/4), 1/8, 1/16, 1/32, 1/64, the triplets 1/8 T, 1/16 T, 1/32 T, “None”; on the Canvas, also “Bar”. In the roll it governs writing, moving, stretching, Ctrl+Q and Shift + left and right; kept for this machine, never in the project |
| F7 | switches the piano roll between its strip and the large window; nothing without an open or detached roll |
| Esc | erases the next bars in gray, if there are any; otherwise closes the piano roll, deselects the notes; in the large window, attaches the roll |
| double-click in empty space, in the large window | attaches the roll, whatever the tool; Draw places no clip there |

## The channel rack (F6) (`channel_rack`)

| Gesture | What it does |
|---|---|
| “+ Sample”, “+ Instrument” | a new channel; “Piano”, Proof's piano, at the top of the menu |
| “+ Audio” | an armed “Vocals” channel: ● records the mic on it |
| right-click: “Arm for the mic” | ● records the mic on this channel; “Monitor during the take” to hear yourself |
| right-click a sampler channel: “Replace this sound” | its card in Proof: other sounds of the same role, among your measured samples |
| drag a sample from the browser | onto a channel: replaces its sound; below: a new channel; the rack scrolls to it, its row lights up once and shows the name of the sound, as it does each time a channel's sound changes; a channel that carried its old sound's name takes the new one's |
| click a channel | selects it: the Canvas and the keyboard follow it, its piano roll open |
| M, S | mute, solo |
| volume, pan: drag right or up | sets them, the bar follows your hand; Ctrl: finely; a double-click resets them |
| “→ Master” | the channel's insert: the Master, an insert by its number, or “New insert” with its name |
| click the name, or its instrument's name | opens the channel's instrument; a double-click on the name renames it, or opens the sample page of a sampler channel |
| steps of a sampler channel | click: turns on or off; drag: paints; right-click: erases; the first step of each beat is numbered above: 1, 5, 9, 13 |
| double-click, right-click | rename (a sampler channel: its sample's page), remove |
| F | shows the selected channel |

## The transport (`transport`)

| Gesture | What it does |
|---|---|
| Space | play, stop; during a mix's or an insert's “Before” or “After”, stops the preview |
| PAT, SONG | plays the selector's pattern alone, or the song; the Canvas doesn't change |
| “+ Pattern” | the selected channel's pattern, “Pattern N” with the smallest free number, played in PAT; Draw places it; one bar at least, then up to the end of its last note |
| “Clone” at the bottom of the selector | a copy of the pattern, “Pattern N” with the smallest free number, for a variation |
| right-click the selector | clone, delete the pattern (it asks, Ctrl+Z brings it back); “Pattern length…” lets you type it in place on the selector, in bars, “Length from its notes” gives it back to the notes |
| wheel on the tempo, the time signature; double-click; right-click the tempo | changes them; lets you type them in place, Enter keeps, Esc puts it back, a click elsewhere keeps; type it or automate it |
| click the position | in bars or in time (minutes, seconds, thousandths); the choice stays on the machine |
| Ctrl+T, Ctrl+R | play on the keyboard, record a take (the mic if a channel is armed) |
| hold Tab, drag, release | the page wheel under the mouse, whole at the window's edge, the mouse at its center: released on a page, opens it; at the center or Esc, nothing; a short press leaves it open, a click chooses |
| the pill to the right of the line (“Canvas · Tab”) | says the front page and the Tab key; a click opens the page wheel |
| “?”, to the left of the pill | shows the front page's shortcuts, like F1; a second click closes them |
| “…” at the end of the bar | Undo, Redo, the computer keyboard, its velocity and the count-in are always there; what doesn't fit in the bar goes there too: each item does what its button does; the velocity there is a list of eight values, the current one said in the item |
| the bar's empty space | moves the window; a double-click maximizes it |
| –, □, × on a page's header | minimizes it to a label with its name, bottom left (a click on the label or its key puts it back in place); maximizes it or restores it; closes it |
| drag a page by its header to an edge | the pointer at the left or right edge, a preview shows the half it will take; at the top, everything; in a corner, a quarter; released, it takes it; dragged off the edge, it gets its size back |
| “Windows”, near “File” | lists the pages and opens them; the tab row, when hidden, comes back through File > Display > Page tabs |
| File > Shortcuts, or F1 | the front page's shortcuts, the one under the mouse first; F1, Esc or a click closes them |
| File > Display > Light theme, Dark theme | the theme, at the next launch; “Restart”, in the sentence that says so, saves, closes and reopens the same project |
| File > Display > Language | Proof in French or in English, at the next launch; “Restart”, in the message that says it, opens the same project again; at the first launch, the language of Windows, English if it is not French |
| File > Display > Reduce motion | nothing slides or fades anymore, each state lands at once; a setting of the machine, which follows Windows until you choose |
| File > Display > Glass | the menus, the wheel, the boxes, the tooltips, the cards and the top bar in glass, or a solid panel of the same shape; a setting of the machine, on by default, off on a modest PC and in low power display; if the glass slows the machine down, Proof turns it off and says so, “Turn back on” in the sentence |
| File > Generation > Proof speaks first | once your song has stopped changing, Proof can point out a clear problem on its own in its panel; unchecked, it stays quiet; a setting of the machine, on by default |
| File > Generation > Research models... | the best split (HTDemucs, weights given for research only) and, in a version that has it, drums into notes (non-commercial use), after your yes in a box that says so; without them, Proof splits with Spleeter and doesn't turn drums into notes; the box also comes at the first “Split into stems”; a setting of the machine |
| File > Generation > Generate sounds | the “Generate” row in the “Replace this sound” card; a setting of the machine, off by default; the first time, the model's folder (the one with sons.json) is asked for; in the installed app, which doesn't carry the model, on a rented computer only |
| File > Generation > Generate on a rented computer (expert) | the sounds made on a rented computer (RunPod): only the sentence, the length and the seed are sent; the box at the first “Generate” asks, this line changes it; grayed out without a RunPod key |
| File > Generation > Sing the melodies | the Proof panel's “Sing”; a setting of the machine, off by default; without a RunPod key, the “RunPod key” box opens first |
| File > Generation > RunPod key… | paste the line (the identifiers and the key, separated by colons), “Save”: Windows stores the key encrypted, singing and sounds turn on; “Remove the key” forgets it |
| File > Export… | the song, or the song and one file per insert, like FL; it runs while you keep working: a card under the bar says “Export · 7 of 15 inserts”, the current insert and the time; “Cancel” writes nothing and leaves the old file; what you change after the click doesn't go in; in the “MIDI (the notes)” format, the notes as standard MIDI, one track per channel, with the velocity, the tempo and the time signature: the whole Canvas, or the PAT pattern with “The loop” |
| File > Connect an AI... | the line for Claude Code, the one for Codex (experimental), and the block for Claude Desktop or another AI (experimental), copied with a click: the AI then drives the open Proof with your account, without an API key; each request is a single Ctrl+Z, under its name in the history, Proof writes what was done, and asks you, in its own window, about anything that removes a lot |
| File > Report a problem… | a sentence about what you were doing, then “Prepare”, “Prepare with a screenshot” (the window just before “Report a problem”) or “Prepare with this project”: a report on your desktop, its readme says what is attached; never your key; nothing is sent on its own, you send it yourself |
| Ctrl+Z, Ctrl+Y | undo, redo |

## The browser (`browser`)

| Gesture | What it does |
|---|---|
| “+ Folder” | adds a folder of samples; its sounds are measured in the background while you work |
| click a place on the left | shows what it holds in the table; a folder opens or closes with a click |
| click a sound, ↑ ↓ | selects it and plays it; a second click plays it again |
| Esc | stops the sound; then leaves “Similar”; then clears the search |
| type in the search | “short dark kick”, “loop 140”, “808 in A”; the rest searches the names; ↓ or Enter goes down to the first sound |
| Role, Pitch, Length, Brightness, Tempo, Loop | add their word to the search, or remove it |
| click a column's title | sorts the table; one more click, the other way |
| Enter, “Replace” | puts this sound on the selected sampler channel; one history entry |
| Shift + ↑ ↓ | gives this channel the previous or next sound; the whole run makes one history entry |
| drag a sound | to the rack or the Canvas; onto a Mixer strip: a channel on that insert |
| drag an instrument | to the rack: a channel |
| ★ | puts the sound in the favorites, or takes it out |
| “In tempo” | plays a loop at the project's tempo, its pitch kept; placed, it stays that way |
| “In C” | plays a sound tuned to C; placed, it stays that way |
| “Similar” | this sound's neighbors, of the same role if it has one, brighter, shorter, lower… going by their measurements; Esc goes back |
| double-click a project | opens it, like File > Open |

## The Mixer (F10) (`mixer`)

| Gesture | What it does |
|---|---|
| click “＋ effect”, under the effects of an insert or the Master (a channel has no effects of its own) | choose an effect: type its name, or Proof Studio's effects, the recently used ones, your plugins by family |
| drag a plugin from the browser onto a strip | puts it at the end of its chain |
| “Flow”, “Strips”, “Suggest inserts” | three views of the same routing; the strips first; File > Display > Mixer strips view hides them, and the flow then comes first |
| right-click a strip's name | “Show in the flow”: its chain, in the Flow view |
| double-click an effect | opens its window next to its slot; the dot in its bar bypasses it, like the slot's |
| click its dot | bypasses it, or turns it back on |
| drag an effect | moves it along the chain |
| right-click an effect | open, bypass, remove, automate a parameter |
| right-click a fader, a pan | opens its automation lane on the Canvas |
| “＋ New insert” | a numbered insert, for channels or sends |
| a knob per insert, under each strip | the send to that insert; all the way down, none |
| “→ Master” under the strip | its output: the Master or an insert |
| “Mix the song” | mixing by Proof: measurement, suggestion, before / after |
| “Flow”, “Strips” during a suggestion, then “Suggestion” | the chosen view, the suggestion behind it (in the flow, marked on the graph); “Suggestion” brings it back |

## The signal flow, the “Flow” view of the Mixer (F3) (`flux`)

| Gesture | What it does |
|---|---|
| F3 | opens the Mixer on its flow; when in front, closes it |
| the chevrons icon, at the top of the Mixer (“Collapse”, “Expand” in a tooltip) | the chain without the states between two effects, or in full |
| drag a channel's fader, right or up | its volume; on its right third, its pan; Ctrl: finely; a double-click resets them |
| drag a send's knob, on its cable | its level; Ctrl: finely; all the way down, the send goes away |
| “＋” when hovering a link, or at the end of a chain, an insert or the Master | choose an effect, placed at that spot |
| drag a plugin from the browser onto a link | places it at that spot |
| drag an effect onto a link | moves it, in its chain or in another insert's |
| click an effect's dot | bypasses it, or turns it back on; Del removes it |
| drag from a channel's output to an insert | a send; the output dot shows when you hover the fader |
| “✕” when hovering a send or an output, or click the cable then Del | removes the send; brings the output back to the Master |
| right-click a send or an output | “Remove the send”, “Bring the output back to the Master” |
| double-click an effect | its window; for the equalizer and the compressor, their settings |
| “＋ New insert”, or right-click in empty space | an insert |
| click a state | listen to it alone; a second click gives back the song |
| Ctrl + wheel, F | zoom around the mouse, frame everything |

## Proof, your cards and your AI (`copilot`)

| Gesture | What it does |
|---|---|
| click a clip, an audio clip, a rack channel, a Mixer strip, or empty space on the Canvas | at the top, what is selected, in words; below, six cards at most for it, ordered by what you keep most, each says whether it runs on your machine, with the remote model, or writes its sentence to your AI; the terminal is under the cards |
| “Make me a beat”, “Your first beat”, the cards of an empty project | a whole draft song made by Proof; or the guide to your first beat, which shows you and lets you do it |
| “Add a bass”, “Write a melody here”…: a card that writes to your AI | opens the terminal and writes the sentence in your AI's field; you read it over, change it if you like, and Enter sends it: Proof never sends it for you |
| click an action | drafts it: an edit or chords in gray on the Canvas, a mix suggestion, stems, notes or a reference placed; “Keep” writes it in one group, one Ctrl+Z undoes it; “Discard” removes it |
| “The next bars”, first among a clip's actions (after “Sing” when its notes have lyrics) | the next bars in gray that a pause would show, on the clip; its card says how many bars, whether they repeat yours (A), vary them (A') or answer them (B), the key and the number of notes (on a drum clip, the number of hits, without a key); ◀ ▶ another; “Keep” does what Tab does |
| “Sing”, first among the actions of a clip whose notes have lyrics | the channel's row sung in English by the voice of the singing folder: with the remote model in a few seconds (only the notes and the lyrics are sent; that remote machine wakes up as soon as Ctrl+L keeps lyrics), without a network, as a draft on your own machine, half a minute per bar; the singing arrives on a new “… sung” channel, at the start of the clip, in one history entry, and Proof switches to SONG so you hear it; “Keep” leaves it, “Discard” or Ctrl+Z removes it; “Cancel” on its bar stops it |
| “Tune to C”, first among a sampler channel's actions | its pitch measured on your machine (“D + 12 cents”) and what tunes it to C (“−2 semitones −12 cents”); only when the sound has a clear pitch; “Before”, “After” play it; when the Direction has a tonic other than C, “to A” (its tonic) tunes it to that and “to C” goes back; “Keep” writes it in one entry |
| “Replace this sound”, on a sampler channel | the sound as it plays, in words; nine words (“brighter”, “shorter”…), one or two, or a sentence (“Ask Proof”: the remote model with your key, otherwise the words Proof knows); five samples at most of the same role among your measured samples, each says its measurement; a click plays it alone, then in the channel's pattern, drafted in one entry; “Before”, “After”; “Replace” keeps it, “Discard” removes it, one Ctrl+Z undoes it; a sound tuned through its page: the new one on the same note; without measured samples, “Open the Kit page” or “Search Proof's sounds” |
| “Generate”, on the “Replace this sound” card | four sounds of the same role made on your machine in the style of your kits, arriving one by one, the first at about 15 s, a minute when the model loads; a ring fills by an eighth per step; each says its measurement; only the words the model follows, the others named with their reason; an 808 says its note; a click plays it like a sample; “More” draws four more; Esc stops the current sound; “Replace” keeps it in one entry, “Discard” gives back the old sound |
| “Start from a song”, nothing selected | the song read; its card says what it serves as a model for: the tempo, the key, the sound, the structure, each box can be unchecked; when the reading hesitates between two tempos, “or 93 BPM?” next to the first takes the other; next to the key, a button opens the close keys the reading keeps, then all twenty-four (“Do you know it?” when it isn't read): the one you choose becomes the song's, marked “chosen by you”; “Prepare my base” drafts drums, an 808 on the tonic and chords on its sections, never its melody or its vocals; “Listen”, “Redo” (another seed, the same numbers), “Keep”, “Discard”; one Ctrl+Z removes it to the byte; “Close” writes nothing |
| “Read my song”, first when nothing is selected | what the rules see for certain in your notes, said under the cards, without changing anything; your AI says more if you ask it; once the song has stopped changing, Proof measures it in the background and can point out a clear problem on its own, in the same place |
| ◀ ▶, “Listen”, on an edit's card | another variant, hear it before writing it; on the Canvas, Alt + wheel, Ctrl+Space, Tab keeps, Esc discards |
| “Before”, “After”, “Show in the Mixer”, on a mix's card | at equal level, the song stopped; the detail strip by strip, in the flow |
| “Cancel”, next to a long action's ring | stops the split, the reading of a reference, the mix or the measuring of the samples; the ring fills with what can be counted, spins while a model loads, and says the time elapsed |
| the wheel on a card | the sentence of a card taller than its space scrolls; “↓ more below” says so |
| F4 | puts the Proof panel on the right half of the desktop and gives its terminal the focus; again, puts it back in place |
| click in the terminal, or F4 | launches your AI in the terminal, already connected to Proof (Claude Code, unless you choose another): your program, on your account, which Proof doesn't modify and whose screen it doesn't read; nothing starts before; the first time, it asks you to accept Proof's folder, then to sign in; when it stops, PowerShell stays |
| “Claude Code ▾”, above the terminal | choose your AI: Claude Code, Codex or Antigravity (experimental), another one by the line that launches it, or PowerShell alone; Proof says what the one you choose can do beyond its tools; the choice stays on your machine |
| “Restart”, above the terminal | when your AI is no longer connected: restarts it in a fresh terminal |
| “Install Claude Code…”, “I've installed it”, in the terminal | when no AI is on your machine: opens its maker's page, then launches it; Proof installs nothing for you |
| Ctrl+C; Ctrl+Shift+C, in the terminal | copies what is selected, otherwise interrupts the command; copies, always |
| Ctrl+V, Shift+Ins; right-click, in the terminal | pastes; a right-click on selected text copies it |
| drag, in the terminal | selects text |
| wheel, in the terminal | goes back up through past lines, 10,000 at most; a key returns to the bottom |
| F1 to F12, Ctrl+Z, Ctrl+Y, in the terminal | stay with Proof: the pages, the help, undoing what an AI did without leaving the terminal; everything else goes to the terminal, and the keyboard plays no notes |
| Enter, with the terminal stopped | opens another one |
| “Keep”, “Discard”, above the terminal | under what Proof writes about your AI's last request (“Done: …”, “Not done: …”): keeps it, signed; undoes it like Ctrl+Z, as long as nothing was done after it |
| “show me…”, written or said to your AI; Esc | Proof lights up the real control, says its F1 gesture, waits for you to do it and sees that it is done, then moves on to the next, eight at most; it does nothing for you, and your AI can't change anything meanwhile; Esc leaves the guide, and does nothing else that time |
| hold right Ctrl, or the mic at the foot of the panel; without the voice, “Install (641 MB)” | what you said, written in your AI's field: you read it over and press Enter, nothing is sent on its own; installs it, once (about 641 MB), on your machine |

## The history (`history`)

| Gesture | What it does |
|---|---|
| Ctrl+Z, Ctrl+Y | undo, redo: one action at a time |

## The Direction (F11) (`direction`)

| Gesture | What it does |
|---|---|
| F11 | opens the Direction; when in front, closes it |
| drop an audio file on the page | makes it a reference (WAV, AIFF, FLAC, MP3 or OGG): Proof reads it and says what it finds there; not while another one is being read |
| “Choose a file…”, “Add a reference” | the same thing, through a dialog; choosing the same file again reads it again |
| “×” on a reference | removes it |
| “Cancel”, while a reference is being read | stops the reading |
| “Remove all” | no more references or corrections, in one history entry |
| “Tempo”, “Key”, “Sound”, under “Follow the reference for:” | on, the project follows the reference; off, it keeps its tempo, its key, its sound |
| the list, to the right of “Key” | “The reference”, or one of the 24 keys, chosen by hand |
| “Light”, “Medium”, “Strong”, after “Intensity” | how far the mix goes toward the reference's sound |

## The Kit (`kit`)

| Gesture | What it does |
|---|---|
| “Measure my samples”; “Cancel” | measures the browser's folders, and says how far along it is; stops it |
| “dark ↔ bright”, “tight ↔ full”, “clean ↔ saturated”: drag | the tone of the kit you want |
| “Match the Direction” | sets the three sliders back to what the Direction says |
| “Build a kit” | picks one sound per role from your measured samples, says why, and tells you what is missing |
| click an item of the kit | plays it alone |
| “Listen”, “Stop” | two bars of the kit at the project's tempo; stops it |
| “Place the kit”; “Place kit and drums”, coming from “Start from a kit” | one channel per sound, in one history entry; with a starting drum pattern at the project's tempo |

## Audio (F12) (`audio`)

| Gesture | What it does |
|---|---|
| F12 | opens the Audio page; when in front, closes it |
| “Driver” | how Windows opens the sound card; your output stays the same if it still exists |
| “Output” | “Windows default” follows the output chosen in Windows; a named output stays, whatever Windows chooses |
| “Buffer” | its size, in samples and in milliseconds: smaller, less delay, more risk of dropouts |
| “Test my card (≈ 30 s, sound off)”; “Cancel the test” | tries each setting for a few seconds, with the sound off, then puts the old one back and says what it recommends; not during playback; stops it |
| “Apply the recommendation” | takes the recommended driver and buffer |
| “Mic” | the mic for dictation; it only listens while you hold right Ctrl; Proof tells you if it belongs to a Bluetooth headset |

## The sample page, a window of its own (`sample`)

| Gesture | What it does |
|---|---|
| drag the left or right edge of the waveform | trims the sample, the kept part in color; written when you let go, one entry per gesture; the end dragged to the end of the file is no longer a trim |
| drag a square at the top of the waveform | a fade at that end |
| “Reverse”, “Normalize” | one click each; reversed, the fade-in moves to the right, where the file ends |
| the pitch, in semitones and cents: drag, the wheel; Ctrl + wheel on the semitones; double-click | changes it by a notch; by an octave; resets to 0 |
| “None”, “In tempo”, “Ratio”; the wheel on its value | the stretch: none, at the project's tempo (read in the sample's name, otherwise the one that makes whole bars of it), a ratio you choose |
| “Resample”, “Stretch” | the pitch follows the speed; the pitch is kept |
| the channel's volume and pan (a sampler channel): drag; double-click | one gesture per drag; resets them |
| “Tune to C” (or to the Direction's tonic) | the measured pitch and what tunes it; “▶ Before”, “▶ After” play it; “Keep” writes it in one entry, “Discard” writes nothing; without a clear pitch, nothing is suggested |
| “▶ Listen” | what the page plays |
| F1 | shows these shortcuts; F1, Esc or a click closes them |
| Esc; Space, F2 to F12, Ctrl+Z, Ctrl+Y | closes the page; go to Proof; a sample removed from the project closes its page |

## The large piano roll window (F7) (`roll`)

| Gesture | What it does |
|---|---|
| F7, Esc, “Attach”, × | attaches the roll to its strip on the Canvas, whatever the tool |
| double-click in empty space | attaches the roll; Draw places no clip there |
| F1 | shows these shortcuts and the piano roll's; F1, Esc or a click closes them |
| Space, F2 to F12, Ctrl+Z, Ctrl+Y, Ctrl+S, Ctrl+T | go to Proof, as from the Canvas |
