# SPDX-License-Identifier: AGPL-3.0-only
# Copyright (C) 2026 Samy B and contributors

"""AMT, the Anticipatory Music Transformer (Stanford CRFM, Apache-2.0), on the CPU.

Exported once to ONNX int8 by services/tools/amt_export.py (float for amt-large,
which a rented graphics card runs); read here with
ONNX Runtime and numpy only (the extra `notes`). A bench model, not a product:
it reads notes alone (no key, chord, role
nor section), and the rules' mask is the only thing that knows the key.

The decoding is AMT's own (anticipation/sample.py), written again for a cache of
keys and values: events are (time, duration, note) triplets, the time absolute
in hundredths of a second, made relative to the first event; the row before
the suite is the prompt, padded with a rest every second; only notes of the
row's instrument are sampled; the decoding stops at the end of the range. Two
modes, as AMT was trained:
- autoregress (generate_ar): the other rows before the suite are in the prompt,
  those during it are put in when the time sampled passes them;
- anticipate (generate, ANTICIPATE): the other rows are controls, each put in
  DELTA before its time, so the row is written knowing the chords to come.

The rules' mask takes out only what
is wrong or broken: the instrument and the key; a time off the request's
grid; a pitch drawn again at a time it was drawn at, and a rest there; the end
of the range, and a rest, before a first note. Onsets and lengths are brought
to the sixteenth, as the generator of today writes them.
"""

from __future__ import annotations

import hashlib
import json
import math
import os
from pathlib import Path

import numpy as np

from daw_services.harmony.theory import degree_index
from daw_services.notes import EPSILON, key_of, role_of

# amt-large (780 M): a bench model for a rented GPU only, float weights.
FOLDERS = {"amt-small": "amt-small-int8", "amt-medium": "amt-medium-int8", "amt-large": "amt-large"}
FILES = ("decoder.onnx", "meta.json")
CPU = "CPUExecutionProvider"
CUDA = "CUDAExecutionProvider"

# The arrival-time vocabulary of AMT (anticipation/vocab.py, config.py).
RESOLUTION = 100  # time bins a second
MAX_TIME = 10000
MAX_DUR = 1000
MAX_PITCH = 128
DUR_OFFSET = MAX_TIME
NOTE_OFFSET = DUR_OFFSET + MAX_DUR
REST_NOTE = MAX_PITCH * 129
REST = NOTE_OFFSET + REST_NOTE
CONTROL_OFFSET = REST + 1  # a control is an event's three tokens in the second copy of the vocabulary
SEPARATOR = CONTROL_OFFSET + NOTE_OFFSET + REST_NOTE  # the special block, after the controls' notes
AUTOREGRESS = SEPARATOR + 1
ANTICIPATE = SEPARATOR + 2
VOCAB = ANTICIPATE + 1
DELTA = 5 * RESOLUTION  # how far ahead a control is put in (anticipation/config.py)
CONTEXT = 1024
TOP_P = 0.95
MAX_EVENTS = 200
MODES = ("autoregress", "anticipate")
# The sixteenths a step of the request's grid holds, as Harmony.cpp's stepsOf.
STEPS = {"1/4": 4, "1/8": 2, "1/16": 1}

# General MIDI, from 0: the instrument a role is played on; the other rows on a piano.
PROGRAMS = {"melody": 80, "bass": 38, "chords": 4}
DRUMS = 128
HARMONY = 0
# The drum a channel's name says, on General MIDI's drum keys; a kick when it says nothing.
DRUM_KEYS = (
    (("kick", "bd", "808 kick"), 36),
    (("snare", "caisse"), 38),
    (("clap",), 39),
    (("open", "ouvert"), 46),
    (("hat", "hh", "charley", "charleys"), 42),
    (("rim", "perc", "shaker"), 37),
    (("tom",), 45),
    (("crash",), 49),
    (("ride",), 51),
)


def folder_of(name: str) -> str:
    return FOLDERS[name]


def providers_of(available: list[str]) -> list[str]:
    """Where ONNX Runtime runs the model: a graphics card when its build has one, the CPU always behind it.
    Asked is not used: ONNX Runtime falls back to the CPU without a word when CUDA's libraries do not load
    (session.get_providers() says what it took)."""
    return [CUDA, CPU] if CUDA in available else [CPU]


def installed(folder: Path) -> bool:
    # Float weights over 2 GB (amt-large) are kept beside the graph: without them the session cannot open.
    beside = ("decoder.onnx.data",) if folder.name == FOLDERS["amt-large"] else ()
    return all((folder / name).is_file() for name in (*FILES, *beside))


def drum_key(name: str) -> int:
    lowered = name.lower()
    for words, key in DRUM_KEYS:
        if any(word in lowered for word in words):
            return key
    return 36


def pitches_allowed(request: dict, instrument: int, masked: bool) -> list[int]:
    """The pitches the row may play: its drum, or every pitch; in the key under the rules' mask."""
    if instrument == DRUMS:
        return [drum_key(request["trackName"])]
    key = key_of(request)
    return [p for p in range(MAX_PITCH) if not masked or degree_index(p, key) is not None]


def grid_of(request: dict) -> list[float]:
    """The onsets the request's grid allows in its range, in beats: steps of its resolution from the pattern's
    start, as the generator's gridOf counts them."""
    step = STEPS.get(request["constraints"].get("resolution"), 1) / 4
    out = []
    k = math.ceil(request["fromBeats"] / step - EPSILON)
    while k * step < request["toBeats"] - EPSILON:
        out.append(k * step)
        k += 1
    return out


def pad(events: list[tuple], until: int) -> list[tuple]:
    """ops.pad: a rest every second without an event, from 0 up to `until`."""
    out: list[tuple] = []
    previous = 0
    for e in events:
        while e[0] > previous + RESOLUTION:
            previous += RESOLUTION
            out.append((previous, 0, REST_NOTE, False))
        out.append(e)
        previous = e[0]
    while until > previous + RESOLUTION:
        previous += RESOLUTION
        out.append((previous, 0, REST_NOTE, False))
    return out


def interleave(events: list[tuple], controls: list[tuple]) -> tuple[list[tuple], list[tuple]]:
    """ops.anticipate: a control goes in before the first event that follows one at DELTA or less before its
    time; the controls still to come are given back."""
    out: list[tuple] = []
    pending = list(controls)
    at = 0
    for e in events:
        while pending and at >= pending[0][0] - DELTA:
            out.append(pending.pop(0))
        at = e[0]
        out.append(e)
    return out, pending


def tokens_of(triplets: list[tuple], offset: int) -> list[int]:
    """(time, duration, note, control) as AMT's three tokens, the time made relative to `offset`."""
    out = []
    for time, duration, note, control in triplets:
        base = CONTROL_OFFSET if control else 0
        out += [base + time - offset, base + DUR_OFFSET + duration, base + NOTE_OFFSET + note]
    return out


def seed_of(request: dict) -> int:
    """The same request draws the same suite; another variant, another one."""
    text = json.dumps(request, sort_keys=True).encode("utf-8")
    return int.from_bytes(hashlib.sha256(text).digest()[:8], "little")


def nucleus(logits: np.ndarray, rng: np.random.Generator, top_p: float = TOP_P) -> int:
    """A token drawn among the most likely whose probabilities add up to top_p (-inf is never drawn)."""
    order = np.argsort(-logits, kind="stable")
    ordered = logits[order]
    probabilities = np.exp(ordered - ordered[0])  # a forbidden token: exp(-inf), never drawn
    probabilities /= probabilities.sum()
    keep = min(len(ordered), int(np.searchsorted(np.cumsum(probabilities), top_p) + 1))
    kept = probabilities[:keep] / probabilities[:keep].sum()
    return int(order[rng.choice(keep, p=kept)])


class AmtModel:
    def __init__(
        self,
        folder: Path,
        name: str = "amt-small",
        masked: bool = True,
        threads: int = 0,
        mode: str = MODES[0],
    ) -> None:
        import onnxruntime

        if mode not in MODES:
            raise ValueError(f"unknown mode {mode}")
        self.name = name
        self.masked = masked
        self.mode = mode
        self.meta = json.loads((folder / "meta.json").read_text(encoding="utf-8"))
        options = onnxruntime.SessionOptions()
        if threads:
            options.intra_op_num_threads = threads
        self.session = onnxruntime.InferenceSession(
            str(folder / "decoder.onnx"),
            options,
            providers=providers_of(onnxruntime.get_available_providers()),
        )
        self.vocab = self.meta["vocab"]
        # On a card the cache stays there: sent back and forth at each token, AMT large's is
        # 184 kB a position and a tensor. DAW_IA_AMT_CACHE_CPU=1 brings back the plain path.
        on_card = self.session.get_providers()[0] == CUDA and not os.environ.get("DAW_IA_AMT_CACHE_CPU")
        self.device = "cuda" if on_card else None

    # --- the model ---------------------------------------------------------------------------

    def _empty(self) -> np.ndarray:
        meta = self.meta
        return np.zeros((meta["layers"], 1, meta["heads"], 0, meta["headSize"]), dtype=np.float32)

    def _step(self, tokens: list[int], keys, values):
        """The logits after `tokens`, and the cache with them: numpy arrays, or ONNX Runtime's values left
        on self.device, which the next step reads where they are."""
        ids = np.array([tokens], dtype=np.int64)
        if self.device is None:
            logits, keys, values = self.session.run(
                None, {"input_ids": ids, "past_key": keys, "past_value": values}
            )
            return logits[0].astype(np.float64), keys, values
        binding = self.session.io_binding()
        binding.bind_cpu_input("input_ids", ids)
        for name, cache in (("past_key", keys), ("past_value", values)):
            if isinstance(cache, np.ndarray):  # the empty cache of a first step
                binding.bind_cpu_input(name, cache)
            else:
                binding.bind_ortvalue_input(name, cache)
        binding.bind_output("logits")  # on the CPU: the draw reads them
        binding.bind_output("present_key", self.device)
        binding.bind_output("present_value", self.device)
        self.session.run_with_iobinding(binding)
        logits, keys, values = binding.get_outputs()
        return logits.numpy()[0].astype(np.float64), keys, values

    # --- the request, in AMT's events --------------------------------------------------------

    def suite(self, request: dict) -> list[dict]:
        role = role_of(request)
        seconds_per_beat = 60.0 / request["bpm"]

        def to_bins(beats: float) -> int:
            return round(beats * seconds_per_beat * RESOLUTION)

        start, end = to_bins(request["fromBeats"]), to_bins(request["toBeats"])
        instrument = DRUMS if role == "rhythm" else PROGRAMS.get(role, 80)

        def event(n: dict, instr: int, control: bool = False) -> tuple[int, int, int, bool]:
            pitch = drum_key(request["trackName"]) if instr == DRUMS else n["pitch"]
            duration = min(MAX_DUR - 1, max(1, to_bins(n["lengthBeats"])))
            return to_bins(n["startBeats"]), duration, instr * MAX_PITCH + pitch, control

        written = [
            event(n, instrument) for n in request["row"] if n["startBeats"] < request["fromBeats"] - EPSILON
        ]
        anticipating = self.mode == "anticipate"
        others = sorted(event(n, HARMONY, anticipating) for n in request["harmony"])
        # The other rows' notes the decoding can reach only: a long pattern's would leave the context no room.
        if anticipating:  # controls, put in DELTA before their time: those due after the range never are
            prompt = sorted(written)
            future = [e for e in others if e[0] < end + DELTA]
        else:  # those before the suite in the prompt, those during it put in when the time passes them
            prompt = sorted(written + [e for e in others if e[0] < start])
            future = [e for e in others if start <= e[0] < end]
        prompt = pad(prompt, start)
        now = prompt[-1][0] if prompt else 0  # AMT's current time: the padded prompt's last event
        if anticipating:
            prompt, future = interleave(prompt, future)
            due = [e for e in future if now >= e[0] - DELTA]
            prompt, future = prompt + due, future[len(due) :]
        # The context holds 1024 positions: the oldest events of the prompt go first.
        room = (CONTEXT - 1) // 3 - MAX_EVENTS - len(future)
        prompt = prompt[max(0, len(prompt) - room) :]
        # Never after the suite's start: a range's time before it would index the mask from its end.
        offset = min([start, *(e[0] for e in prompt)])

        # The notes the row may play: its instrument only, in the key under the mask.
        allowed = pitches_allowed(request, instrument, self.masked)
        pitches = {NOTE_OFFSET + instrument * MAX_PITCH + p for p in allowed}
        durations_allowed = np.full(self.vocab, -np.inf)
        durations_allowed[DUR_OFFSET : DUR_OFFSET + MAX_DUR] = 0.0
        grid = [to_bins(beats) for beats in grid_of(request)]
        drawn: dict[int, set[int]] = {}  # a time sampled, the note tokens drawn at it (REST included)
        out: list[tuple[int, int, int]] = []

        def free(time: int) -> set[int]:
            """What may still be drawn at a time: every note of the row the first time; after, only a pitch
            not drawn there yet, never a rest (a pitch or a rest drawn again is how AMT degenerates)."""
            if time not in drawn:
                return pitches | ({REST} if out else set())  # no rest before a first note: no empty answer
            return set() if REST in drawn[time] else pitches - drawn[time]

        rng = np.random.default_rng(seed_of(request))
        mode = ANTICIPATE if anticipating else AUTOREGRESS
        logits, keys, values = self._step([mode, *tokens_of(prompt, offset)], self._empty(), self._empty())
        for _ in range(MAX_EVENTS):
            times_allowed = np.full(self.vocab, -np.inf)
            floor = max(start, now)
            on_grid = [t - offset for t in grid if t >= floor and t - offset < MAX_TIME and free(t)]
            times_allowed[on_grid] = 0.0
            if out:  # the end of the range, never before a first note
                times_allowed[min(MAX_TIME, end - offset) : MAX_TIME] = 0.0
            if not np.isfinite(times_allowed).any():
                break
            time = nucleus(logits + times_allowed, rng) + offset
            if time >= end:
                break
            before = keys, values  # the cache without this event: where other rows' notes go in before it
            logits, keys, values = self._step([time - offset], keys, values)
            duration = nucleus(logits + durations_allowed, rng)
            logits, keys, values = self._step([duration], keys, values)
            notes_allowed = np.full(self.vocab, -np.inf)
            notes_allowed[sorted(free(time))] = 0.0
            note = nucleus(logits + notes_allowed, rng)
            drawn.setdefault(time, set()).add(note)
            now = time
            if anticipating:  # as generate: the controls now within DELTA come after the new event
                due = [e for e in future if now >= e[0] - DELTA]
                future = future[len(due) :]
                logits, keys, values = self._step([note, *tokens_of(due, offset)], keys, values)
            else:  # as generate_ar: the other rows' notes the time has passed come before the new event
                passed = [e for e in future if e[0] <= now]
                future = future[len(passed) :]
                if passed:
                    keys, values = before  # a bound value cannot be sliced; the same positions
                    back = [*tokens_of(passed, offset), time - offset, duration, note]
                    logits, keys, values = self._step(back, keys, values)
                else:
                    logits, keys, values = self._step([note], keys, values)
            if note != REST:
                out.append((time, duration - DUR_OFFSET, note - NOTE_OFFSET))

        return self._notes(out, request, seconds_per_beat)

    def _notes(
        self, events: list[tuple[int, int, int]], request: dict, seconds_per_beat: float
    ) -> list[dict]:
        """On the grid of sixteenths, in the range, once each; a drum on its channel's pitch."""
        velocities = sorted(n["velocity"] for n in request["row"]) or [100]
        velocity = velocities[len(velocities) // 2]
        sample = request["sampleChannel"]
        seen = set()
        out = []
        for time, duration, note in events:
            beats = round(time / RESOLUTION / seconds_per_beat * 4) / 4
            length = max(0.25, round(duration / RESOLUTION / seconds_per_beat * 4) / 4)
            pitch = request["channelPitch"] if sample else note % MAX_PITCH
            if not (request["fromBeats"] - EPSILON <= beats < request["toBeats"] - EPSILON):
                continue
            if (pitch, beats) in seen:
                continue
            seen.add((pitch, beats))
            out.append({"pitch": pitch, "velocity": velocity, "startBeats": beats, "lengthBeats": length})
        return sorted(out, key=lambda n: (n["startBeats"], n["pitch"]))
