# SPDX-License-Identifier: AGPL-3.0-only
# Copyright (C) 2026 Samy B and contributors

"""The service of sounds: its protocol, its files and its checks, with the fake model.

The real model is proven by hand on a machine that has it, never here: the CI has neither its
environment nor its weights.
"""

from __future__ import annotations

import hashlib
import json
import queue
import threading
from pathlib import Path

import numpy as np
import pytest

from daw_services import sons
from daw_services.sons import Refused, read_float_wav, sa3, write_float_wav
from daw_services.sons.fake import FakeModel


class Pipe:
    """Proof's end of the connection: lines sent when the test wants, events read as they come."""

    def __init__(self):
        self.lines: queue.Queue[str | None] = queue.Queue()
        self.events: queue.Queue[dict] = queue.Queue()

    def __iter__(self):
        while (line := self.lines.get()) is not None:
            yield line

    def write(self, text: str) -> None:
        for line in text.splitlines():
            self.events.put(json.loads(line))

    def flush(self) -> None:
        pass

    def send(self, **request) -> None:
        self.lines.put(json.dumps(request) + "\n")

    def next(self, timeout: float = 5.0, steps: bool = False) -> dict:
        """The next event; the steps of a render skipped unless asked."""
        while True:
            event = self.events.get(timeout=timeout)
            if steps or event.get("event") != "step":
                return event


def fake_load(delay: float = 0.0):
    def load(said):
        said({"event": "checked", "signature": FakeModel.signature})
        return FakeModel(delay)

    return load


@pytest.fixture
def service():
    started = []

    def start(load):
        pipe = Pipe()
        thread = threading.Thread(target=sons.run, args=(load, pipe, pipe), daemon=True)
        thread.start()
        started.append((pipe, thread))
        return pipe

    yield start
    for pipe, thread in started:
        pipe.lines.put(None)
        thread.join(timeout=5)


def length_seconds(samples: np.ndarray, rate: int) -> float:
    """Until it falls 60 dB under its peak for good, as kit::measure reads it (roughly)."""
    level = np.abs(samples[0])
    above = np.nonzero(level > level.max() * 1e-3)[0]
    return (above[-1] + 1) / rate


def test_load_says_checked_then_loaded(service) -> None:
    pipe = service(fake_load())
    pipe.send(id=0, method="load")
    assert pipe.next() == {"id": 0, "event": "checked", "signature": "fake-sons-1"}
    loaded = pipe.next()
    assert loaded["event"] == "loaded" and loaded["id"] == 0


def test_a_sound_is_a_32_bit_float_wav_and_the_same_seed_gives_the_same_bytes(service, tmp_path) -> None:
    pipe = service(fake_load())
    pipe.send(id=0, method="load")
    pipe.next(), pipe.next()
    for ident, (seed, name) in enumerate([(1, "a"), (1, "b"), (2, "c")], start=1):
        pipe.send(id=ident, method="sound", prompt="kick drum one shot", seconds=1, seed=seed,
                  output=str(tmp_path / f"{name}.wav"))  # fmt: skip
        answer = pipe.next()
        assert answer["event"] == "sound" and answer["id"] == ident
    samples, rate = read_float_wav(tmp_path / "a.wav")
    assert (rate, samples.shape) == (44100, (2, 44100))
    assert (tmp_path / "a.wav").read_bytes() == (tmp_path / "b.wav").read_bytes()
    assert (tmp_path / "a.wav").read_bytes() != (tmp_path / "c.wav").read_bytes()
    assert not list(tmp_path.glob("*.part"))


def test_a_sound_asked_first_loads_the_model_once(service, tmp_path) -> None:
    pipe = service(fake_load())
    pipe.send(
        id=4, method="sound", prompt="808 bass one shot", seconds=4, seed=1, output=str(tmp_path / "x.wav")
    )
    assert [pipe.next()["event"] for _ in range(3)] == ["checked", "loaded", "sound"]


def test_a_queued_sound_cancelled_is_never_rendered(service, tmp_path) -> None:
    pipe = service(fake_load(delay=0.5))
    pipe.send(id=0, method="load")
    pipe.next(), pipe.next()
    pipe.send(
        id=1, method="sound", prompt="kick drum one shot", seconds=1, seed=1, output=str(tmp_path / "1.wav")
    )
    pipe.send(
        id=2, method="sound", prompt="kick drum one shot", seconds=1, seed=2, output=str(tmp_path / "2.wav")
    )
    pipe.send(id=2, method="cancel")
    answers = {(e["id"], e["event"]) for e in (pipe.next(), pipe.next())}
    assert answers == {(1, "sound"), (2, "cancelled")}
    assert not (tmp_path / "2.wav").exists()


def test_a_render_in_flight_stops_between_two_steps(service, tmp_path) -> None:
    pipe = service(fake_load(delay=3.0))
    pipe.send(id=0, method="load")
    pipe.next(), pipe.next()
    pipe.send(
        id=1, method="sound", prompt="kick drum one shot", seconds=1, seed=1, output=str(tmp_path / "1.wav")
    )
    threading.Timer(0.3, lambda: pipe.send(id=1, method="cancel")).start()
    answer = pipe.next(timeout=2.0)  # long before the 3 s of the render
    assert answer == {"id": 1, "event": "cancelled"}
    assert not list(tmp_path.iterdir())
    pipe.send(
        id=2, method="sound", prompt="kick drum one shot", seconds=1, seed=1, output=str(tmp_path / "2.wav")
    )
    assert pipe.next(timeout=6.0)["event"] == "sound"  # a cancel is for its request only


def test_a_render_says_each_of_its_eight_steps_before_its_sound(service, tmp_path) -> None:
    pipe = service(fake_load(delay=0.3))
    pipe.send(id=0, method="load")
    pipe.next(), pipe.next()
    pipe.send(
        id=1, method="sound", prompt="kick drum one shot", seconds=1, seed=1, output=str(tmp_path / "1.wav")
    )
    events = []
    while not events or events[-1]["event"] != "sound":
        events.append(pipe.next(steps=True))
    steps = [(e["done"], e["of"]) for e in events if e["event"] == "step"]
    assert steps == [(done, 8) for done in range(1, 9)]
    assert all(e["id"] == 1 for e in events)


def test_a_refused_model_is_said_each_time_and_never_loaded_again(service) -> None:
    calls = []

    def load(said):
        calls.append(1)
        raise Refused("absent", "Il manque la LoRA de la batterie : D:/x.ckpt.")

    pipe = service(load)
    pipe.send(id=0, method="load")
    pipe.send(id=1, method="sound", prompt="kick drum one shot", seconds=1, seed=1, output="x.wav")
    first, second = pipe.next(), pipe.next()
    assert first == {"id": 0, "event": "error", "code": "absent",
                     "message": "Il manque la LoRA de la batterie : D:/x.ckpt."}  # fmt: skip
    assert second["id"] == 1 and second["code"] == "absent"
    assert calls == [1]


def render(prompt: str, seed: int, seconds: int = 1) -> np.ndarray:
    return FakeModel().render(prompt, seconds, seed, lambda: False)


def test_the_fake_follows_short_on_most_seeds_not_all() -> None:
    followed = [
        length_seconds(render("kick drum one shot, short", seed), 44100)
        < 0.7 * length_seconds(render("kick drum one shot", seed), 44100)
        for seed in range(1, 9)
    ]
    assert followed == [True, True, False, True, True, False, True, True]


def test_four_seeds_in_turn_are_a_step_apart_in_length() -> None:
    lengths = sorted(length_seconds(render("kick drum one shot", seed), 44100) for seed in (1, 2, 3, 4))
    assert all(longer > 1.15 * shorter for shorter, longer in zip(lengths, lengths[1:], strict=False))


def test_the_fake_808_is_tuned_to_the_note_asked() -> None:
    sound = render("808 bass one shot, tuned to F", 1, seconds=4)[0]
    spectrum = np.abs(np.fft.rfft(sound))
    peak = np.fft.rfftfreq(sound.size, 1 / 44100)[np.argmax(spectrum)]
    assert peak == pytest.approx(65.406 * 2 ** (5 / 12), abs=0.5)  # F2


def test_the_float_wav_keeps_every_bit(tmp_path) -> None:
    samples = np.array([[0.1, -0.25, 1e-7], [0.5, 0.0, -1.0]], dtype=np.float32)
    write_float_wav(tmp_path / "x.wav", samples, 48000)
    read, rate = read_float_wav(tmp_path / "x.wav")
    assert rate == 48000
    assert np.array_equal(read, samples)


# --- the real model's checks, on small files ---------------------------------------------------------------


def folder_with(tmp_path: Path, contents: dict[str, bytes]) -> tuple[Path, dict]:
    for name, data in contents.items():
        (tmp_path / name).parent.mkdir(parents=True, exist_ok=True)
        (tmp_path / name).write_bytes(data)
    (tmp_path / "sons.json").write_text(
        json.dumps({"python": "env/python.exe", "modele": "m", "encodeur": "e", "lora": "l/b.ckpt"}),
        encoding="utf-8",
    )
    expected = {
        "modele": {"model.safetensors": hashlib.sha256(b"model").hexdigest()},
        "encodeur": {"tokenizer.json": hashlib.sha256(b"words").hexdigest()},
        "lora": hashlib.sha256(b"lora").hexdigest(),
    }
    return tmp_path, expected


def test_the_weights_as_written_are_checked_once_then_remembered(tmp_path, monkeypatch) -> None:
    folder, expected = folder_with(
        tmp_path, {"m/model.safetensors": b"model", "e/tokenizer.json": b"words", "l/b.ckpt": b"lora"}
    )
    said: list[dict] = []
    memo = tmp_path / "cache" / "empreintes.json"
    signature = sa3.check(folder, memo, said.append, expected)
    assert [e["event"] for e in said] == ["checking", "checked"]
    assert signature.startswith("sa3-sfx-") and said[-1]["signature"] == signature

    read = []
    monkeypatch.setattr(sa3, "_digest", lambda path: read.append(path) or "")
    said.clear()
    assert sa3.check(folder, memo, said.append, expected) == signature
    assert read == [] and [e["event"] for e in said] == ["checked"]
    assert sa3.python_of(folder) == (folder / "env" / "python.exe").resolve()


def test_a_weight_changed_is_refused_by_name(tmp_path) -> None:
    folder, expected = folder_with(
        tmp_path, {"m/model.safetensors": b"model", "e/tokenizer.json": b"words", "l/b.ckpt": b"LORA"}
    )
    with pytest.raises(Refused) as refused:
        sa3.check(folder, None, lambda _: None, expected)
    assert refused.value.code == "wrong"
    assert "La LoRA de la batterie n'est pas celle que Proof connaît" in str(refused.value)


def test_a_weight_missing_is_refused_before_anything_is_read(tmp_path) -> None:
    folder, expected = folder_with(tmp_path, {"m/model.safetensors": b"model", "l/b.ckpt": b"lora"})
    said: list[dict] = []
    with pytest.raises(Refused) as refused:
        sa3.check(folder, None, said.append, expected)
    assert refused.value.code == "absent"
    assert "Il manque l'encodeur de texte" in str(refused.value)
    assert said == []


def test_a_folder_without_its_description_is_refused(tmp_path) -> None:
    with pytest.raises(Refused, match="n'a pas de sons.json"):
        sa3.check(tmp_path, None, lambda _: None)


def test_the_signature_names_each_weight(tmp_path) -> None:
    folder, expected = folder_with(
        tmp_path, {"m/model.safetensors": b"model", "e/tokenizer.json": b"words", "l/b.ckpt": b"lora"}
    )
    first = sa3.check(folder, None, lambda _: None, expected)
    (tmp_path / "l/b.ckpt").write_bytes(b"other")
    expected["lora"] = hashlib.sha256(b"other").hexdigest()
    assert sa3.check(folder, None, lambda _: None, expected) != first
