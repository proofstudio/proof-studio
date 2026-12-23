# SPDX-License-Identifier: AGPL-3.0-only
# Copyright (C) 2026 Samy B and contributors

"""AMT on the CPU: the draw and the notes given back, without weights; with the weights
on this machine (never in the CI), a suite in its range, in the key under the mask, the same twice."""

from __future__ import annotations

import numpy as np
import pytest
from test_notes import request

from daw_services import notes
from daw_services.harmony.theory import degree_index
from daw_services.notes import amt, key_of


def test_the_special_tokens_are_amt_s_own():
    # anticipation/vocab.py (Stanford CRFM, af37397): SEPARATOR, then the flag of the autoregressive mode,
    # then that of anticipation; in earlier versions the two flags were swapped here.
    assert (amt.SEPARATOR, amt.AUTOREGRESS, amt.ANTICIPATE, amt.VOCAB) == (55025, 55026, 55027, 55028)


def test_the_draw_never_takes_a_token_the_mask_forbids():
    logits = np.full(10, -np.inf)
    logits[[3, 7]] = [2.0, 1.0]
    rng = np.random.default_rng(1)
    assert {amt.nucleus(logits, rng) for _ in range(200)} == {3, 7}


def test_the_draw_keeps_only_the_most_likely_up_to_top_p():
    logits = np.log(np.array([0.9, 0.06, 0.04]))
    rng = np.random.default_rng(1)
    # 0.9 then 0.96 reach 0.95: the third is never drawn.
    assert {amt.nucleus(logits, rng, top_p=0.95) for _ in range(500)} == {0, 1}


def test_under_the_mask_a_row_plays_the_key_without_it_every_pitch_a_drum_its_own():
    asked = request()  # C major
    masked = amt.pitches_allowed(asked, amt.PROGRAMS["melody"], masked=True)
    assert {p % 12 for p in masked} == {0, 2, 4, 5, 7, 9, 11}
    assert len(amt.pitches_allowed(asked, amt.PROGRAMS["melody"], masked=False)) == 128
    asked["trackName"] = "Clap"
    assert amt.pitches_allowed(asked, amt.DRUMS, masked=True) == [39]


def test_the_same_request_draws_the_same_seed_and_another_variant_another():
    assert amt.seed_of(request()) == amt.seed_of(request())
    assert amt.seed_of(request(1)) != amt.seed_of(request())


def test_a_drum_takes_the_key_its_channel_name_says():
    assert amt.drum_key("808 Kick") == 36
    assert amt.drum_key("Clap") == 39
    assert amt.drum_key("Charleys ouverts") == 46
    assert amt.drum_key("Charleys") == 42
    assert amt.drum_key("Perc 2") == 37
    assert amt.drum_key("Machin") == 36


def test_the_events_come_back_on_sixteenths_in_the_range_once_each():
    model = object.__new__(amt.AmtModel)
    asked = request()  # 120 bpm: a beat is 50 hundredths of a second; the range is 8 to 14 beats
    events = [
        (393, 20, 80 * 128 + 72),  # 7.86 beats: before the range
        (402, 12, 80 * 128 + 72),  # 8.04 beats, on the sixteenth at 8.0; 0.24 beats long, at 0.25
        (404, 3, 80 * 128 + 72),  # the same pitch on the same sixteenth: once
        (430, 60, 80 * 128 + 74),  # 8.6 beats, at 8.5; 1.2 beats long, at 1.25
        (700, 30, 80 * 128 + 76),  # 14.0 beats: the range ends there
    ]
    assert model._notes(events, asked, 0.5) == [
        {"pitch": 72, "velocity": 100, "startBeats": 8.0, "lengthBeats": 0.25},
        {"pitch": 74, "velocity": 100, "startBeats": 8.5, "lengthBeats": 1.25},
    ]


def test_a_sample_channel_plays_its_own_pitch():
    model = object.__new__(amt.AmtModel)
    asked = request(role="rhythm")
    asked["channelPitch"] = 48
    assert [n["pitch"] for n in model._notes([(400, 10, 128 * 128 + 36)], asked, 0.5)] == [48]


class Recorder(amt.AmtModel):
    """AMT without weights: the logits favour the tokens given, every token fed is kept."""

    def __init__(self, favour=(), mode="autoregress"):
        self.name, self.masked, self.mode = "recorder", True, mode
        self.meta = {"layers": 1, "heads": 1, "headSize": 1}
        self.vocab = amt.VOCAB
        self.favour = list(favour)
        self.fed = []

    def _step(self, tokens, keys, values):
        self.fed.append(list(tokens))
        logits = np.zeros(self.vocab)
        logits[self.favour] = 20.0
        grown = np.zeros((1, 1, 1, keys.shape[3] + len(tokens), 1), dtype=np.float32)
        return logits, grown, grown.copy()

    def sampled(self):
        """The (time, duration, note) drawn in order: a token a step after the prompt, without other rows."""
        steps = [tokens[0] for tokens in self.fed[1:]]
        return list(zip(steps[0::3], steps[1::3], steps[2::3], strict=True))


LEAD = amt.NOTE_OFFSET + amt.PROGRAMS["melody"] * amt.MAX_PITCH  # the lead's note tokens start there


def test_a_time_off_the_request_s_grid_is_never_drawn():
    asked = request()  # 120 bpm, a beat is 50 hundredths; the row from 0, so no offset
    asked["constraints"]["resolution"] = "1/4"
    model = Recorder(favour=[410, 430, 455])  # off the grid of beats, which is 400, 450, ... 650
    model.suite(asked)
    assert model.sampled()
    assert all(time in range(400, 700, 50) for time, _, _ in model.sampled())


def test_a_pitch_is_never_drawn_again_at_a_time_it_was_drawn_at_nor_a_rest_there():
    model = Recorder(favour=[400, LEAD + 72, amt.REST])  # AMT's degeneration: the same note at the same time
    model.suite(request())
    drawn = model.sampled()
    assert len(drawn) > 1
    pairs = [(time, note) for time, _, note in drawn]
    assert len(set(pairs)) == len(pairs)
    assert (400, amt.REST) not in pairs


def test_the_end_of_the_range_and_a_rest_are_never_drawn_before_a_first_note():
    model = Recorder(favour=[700, amt.REST])  # 700 hundredths: 14 beats, the end of the range
    assert model.suite(request())
    assert model.sampled()[0][2] != amt.REST


def test_a_control_goes_in_after_the_first_event_at_delta_or_less_before_its_time():
    events = [(0, 10, 60, False), (100, 10, 62, False), (600, 10, 64, False), (700, 10, 65, False)]
    controls = [(650, 20, 48, True), (1300, 20, 50, True)]
    tokens, pending = amt.interleave(events, controls)
    # 650 is due once an event is at 150 or later: the one at 600, so before the next.
    assert tokens == [*events[:3], controls[0], events[3]]
    assert pending == [controls[1]]


@pytest.mark.parametrize("mode", amt.MODES)
def test_in_anticipation_the_other_rows_are_controls_ahead_otherwise_notes_when_passed(mode):
    asked = request()
    asked["harmony"] = [{"pitch": 48, "velocity": 90, "startBeats": 12.0, "lengthBeats": 1.0}]  # at 600
    model = Recorder(favour=[600, 650], mode=mode)
    model.suite(asked)
    first, later = model.fed[0], [t for tokens in model.fed[1:] for t in tokens]
    control = tuple(amt.CONTROL_OFFSET + t for t in (600, amt.DUR_OFFSET + 50, amt.NOTE_OFFSET + 48))
    triplets = list(zip(first[1::3], first[2::3], first[3::3], strict=True))
    if mode == "anticipate":  # in the prompt: the row written at 0, 100, 200 and 325, 600 due from 100
        assert first[0] == amt.ANTICIPATE
        assert triplets.index(control) == 2
    else:
        assert first[0] == amt.AUTOREGRESS
        assert all(t < amt.CONTROL_OFFSET for t in first[1:] + later)
        assert amt.NOTE_OFFSET + 48 in later


def test_a_prompt_kept_from_after_the_suite_s_start_still_lets_the_suite_begin_at_it():
    asked = request()  # the row written up to 325 hundredths (a rest at 300), the suite from 400 to 700
    # Due after the row's last note (after 300 + DELTA, by 325 + DELTA): 10 controls from 802.
    due = [
        {"pitch": 48, "velocity": 90, "startBeats": 16.04 + 0.04 * i, "lengthBeats": 0.5} for i in range(10)
    ]
    ahead = [
        {"pitch": 50, "velocity": 90, "startBeats": 16.6 + 0.05 * i, "lengthBeats": 0.5} for i in range(131)
    ]
    asked["harmony"] = due + ahead  # 131 controls still to come leave the prompt 10 events: the 10 due
    model = Recorder(
        favour=[0], mode="anticipate"
    )  # time 0 from the offset: the suite's start, if it is there
    suite = model.suite(asked)
    assert suite and suite[0]["startBeats"] == 8.0


@pytest.fixture(scope="module")
def small():
    pytest.importorskip("onnxruntime")
    model = notes.load("amt-small")
    if model is None:
        pytest.skip("les poids d'AMT small ne sont pas sur la machine")
    return model


def test_amt_small_answers_in_the_range_in_the_key_and_the_same_twice(small):
    asked = request()
    first = small.suite(asked)
    assert first, "a suite of at least one note"
    assert all(asked["fromBeats"] <= n["startBeats"] < asked["toBeats"] for n in first)
    assert all(degree_index(n["pitch"], key_of(asked)) is not None for n in first)
    assert small.suite(asked) == first
    assert small.suite(request(1)) != first


@pytest.mark.parametrize("mode", amt.MODES)
def test_the_cache_left_on_a_device_gives_the_same_suite(small, monkeypatch, mode):
    """On a card the cache stays there (ONNX Runtime's I/O binding): bound here on the
    CPU, the same notes as the plain path, other rows' notes passed in included."""
    monkeypatch.setattr(small, "mode", mode)
    asked = request()
    asked["harmony"] = [
        {"pitch": 48 + i % 3, "velocity": 90, "startBeats": 8.0 + i, "lengthBeats": 1.0} for i in range(8)
    ]
    plain = small.suite(asked)
    monkeypatch.setattr(small, "device", "cpu")
    assert small.suite(asked) == plain


@pytest.mark.parametrize("mode, after", [("autoregress", 14.0), ("anticipate", 24.0)])
def test_a_long_pattern_s_other_rows_after_the_suite_change_nothing(small, monkeypatch, mode, after):
    """Notes never reached must not take the room of what is written: after the range, or in anticipation
    after it and the 5 s a control is put in ahead (24 beats at 120 bpm)."""
    monkeypatch.setattr(amt, "seed_of", lambda request: 15)  # the same draw for both requests
    monkeypatch.setattr(small, "mode", mode)
    asked = request()
    alone = small.suite(asked)
    # 25 bars of eighth notes in another row: more than the 1024 positions hold.
    asked["harmony"] = [
        {"pitch": 48, "velocity": 90, "startBeats": after + i / 2, "lengthBeats": 0.5} for i in range(200)
    ]
    asked["patternLength"] = 140.0
    assert small.suite(asked) == alone
