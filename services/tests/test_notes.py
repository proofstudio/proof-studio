# SPDX-License-Identifier: AGPL-3.0-only
# Copyright (C) 2026 Samy B and contributors

"""The service of notes: the fake model and the protocol Proof speaks."""

from __future__ import annotations

import io
import json
import time

import pytest

from daw_services import notes
from daw_services.notes import service


def note(pitch, start, length=0.5, velocity=100):
    return {"pitch": pitch, "velocity": velocity, "startBeats": start, "lengthBeats": length}


def request(variant=0, role="melody"):
    """A unit of two bars written in C major, the suite asked over the next six beats."""
    return {
        "beatsPerBar": 4.0,
        "patternLength": 16.0,
        "bpm": 120.0,
        "unitFromBeats": 0.0,
        "fromBeats": 8.0,
        "toBeats": 14.0,
        "unitBars": 2,
        "unitsWritten": 1,
        "row": [note(60, 0.0), note(64, 2.0), note(67, 4.0), note(71, 6.5)],
        "harmony": [],
        "trackName": "Lead",
        "sampleChannel": role == "rhythm",
        "channelPitch": 60,
        "constraints": {
            "key": {"tonic": "C", "mode": "major"},
            "resolution": "1/16",
            "density": "medium",
            "register": "mid",
            "role": role,
            "form": "aa'",
        },
        "variant": variant,
    }


def test_the_fake_model_gives_the_unit_again_cut_where_the_suite_ends():
    suite = notes.FakeModel().suite(request())
    assert suite == [note(60, 8.0), note(64, 10.0), note(67, 12.0)]  # 71 at 14.5 is past the range


def test_every_variant_after_raises_the_unit_a_degree_of_the_scale_but_not_a_drum():
    assert [n["pitch"] for n in notes.FakeModel().suite(request(1))] == [62, 65, 69]
    assert [n["pitch"] for n in notes.FakeModel().suite(request(2))] == [64, 67, 71]
    assert [n["pitch"] for n in notes.FakeModel().suite(request(1, "rhythm"))] == [60, 64, 67]


def test_the_slow_fake_waits_before_it_answers():
    started = time.perf_counter()
    notes.load("fake-lent", delay=0.2).suite(request())
    assert time.perf_counter() - started >= 0.2


def exchange(lines, name="fake", models=None):
    out = io.StringIO()
    service.run(name, models, 0.0, io.StringIO("".join(json.dumps(x) + "\n" for x in lines)), out)
    return [json.loads(line) for line in out.getvalue().splitlines()]


def test_the_service_loads_then_answers_a_suite_by_its_id():
    answers = exchange([{"id": 0, "method": "load"}, {"id": 7, "method": "suite", "request": request()}])
    assert answers[0] == {"id": 0, "event": "loaded", "model": "fake", "seconds": answers[0]["seconds"]}
    assert answers[1]["id"] == 7 and answers[1]["event"] == "notes"
    assert answers[1]["notes"] == notes.FakeModel().suite(request())


def test_the_service_says_a_failure_in_french_and_goes_on():
    broken = dict(request())
    del broken["row"]
    answers = exchange(
        [
            {"id": 1, "method": "suite", "request": broken},
            {"id": 2, "method": "danser"},
            {"id": 3, "method": "suite", "request": request()},
        ]
    )
    assert [a["event"] for a in answers] == ["error", "error", "notes"]
    assert answers[0]["code"] == "failed" and answers[0]["message"].startswith("La suite a échoué")


def test_a_model_whose_weights_are_absent_says_so(tmp_path):
    answers = exchange([{"id": 0, "method": "load"}], "amt-small", tmp_path)
    assert answers == [
        {
            "id": 0,
            "event": "error",
            "code": "absent",
            "message": "Les poids de amt-small ne sont pas sur la machine.",
        }
    ]


def test_amt_large_is_a_model_of_the_bench_absent_until_its_weights_are_there(tmp_path):
    from daw_services.notes import amt

    assert notes.load("amt-large", tmp_path) is None
    assert amt.folder_of("amt-large") not in (amt.folder_of("amt-small"), amt.folder_of("amt-medium"))
    with pytest.raises(ValueError):
        notes.load("amt-enorme", tmp_path)


def test_amt_runs_on_a_graphics_card_when_onnx_runtime_has_one_and_on_the_cpu_otherwise():
    from daw_services.notes import amt

    assert amt.providers_of(["CPUExecutionProvider"]) == ["CPUExecutionProvider"]  # this PC, as before
    assert amt.providers_of(["TensorrtExecutionProvider", amt.CUDA, amt.CPU]) == [amt.CUDA, amt.CPU]
    assert amt.providers_of(["AzureExecutionProvider", amt.CPU]) == [amt.CPU]


def test_a_line_that_is_not_a_request_is_answered_and_the_service_goes_on():
    out = io.StringIO()
    suite = json.dumps({"id": 4, "method": "suite", "request": request()})
    lines = "[]\n" + '{"id": 3, "method": \n' + suite + "\n"
    service.run("fake", None, 0.0, io.StringIO(lines), out)
    answers = [json.loads(line) for line in out.getvalue().splitlines()]
    assert [a["event"] for a in answers] == ["error", "error", "notes"]
    assert answers[2]["id"] == 4
