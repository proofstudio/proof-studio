# SPDX-License-Identifier: AGPL-3.0-only
# Copyright (C) 2026 Samy B and contributors

"""The push-to-talk's transcription, without weights: the words, the
project's names, the doubt, and the protocol replayed on the test set."""

from __future__ import annotations

import base64
import io
import json
from pathlib import Path

import numpy as np
import pytest

from daw_services.voice import RATE, Heard, Word, digest, words_of
from daw_services.voice.doubt import WORD_SURE, judge, speech_seconds
from daw_services.voice.names import find
from daw_services.voice.service import ReplayTranscriber, run

SET = Path(__file__).parent / "voix"
NAMES = [n for group in json.loads((SET / "noms.json").read_text(encoding="utf-8")).values() for n in group]


def speech(seconds: float = 2.0) -> np.ndarray:
    """A voiced-like signal: a tone that comes and goes, above a faint floor."""
    t = np.arange(int(seconds * RATE)) / RATE
    envelope = (np.sin(2 * np.pi * 3 * t) > -0.2).astype(np.float32)
    return (0.2 * np.sin(2 * np.pi * 180 * t) * envelope + 1e-4).astype(np.float32)


def sure(*words: str) -> Heard:
    return Heard(" ".join(words), [Word(w, 0.99, i * 0.3) for i, w in enumerate(words)])


def test_words_are_made_of_pieces_a_space_starts():
    tokens = [" M", "ets", " la", " ", "8", "0", "8", "."]
    logs = [-0.43, -0.02, 0.0, -0.01, 0.0, -0.01, 0.0, -2.0]
    words = words_of(tokens, logs, [0.0] * len(tokens))
    assert [w.text for w in words] == ["Mets", "la", "808."]
    # A word is as sure as its least sure piece, punctuation aside.
    assert words[0].confidence == pytest.approx(np.exp(-0.43), abs=1e-3)
    assert words[2].confidence > 0.98


def test_a_name_said_is_kept_a_name_misheard_is_proposed_a_rank_is_not_a_name():
    found = find("Mets Serum sur la piste Lead Pluck.".split(), NAMES)
    assert [(n.name, n.exact) for n in found] == [("Serum", True), ("Lead Pluck", True)]

    found = find("Mets Messerum sur la piste lead plaque.".split(), NAMES)
    assert [(n.heard, n.name, n.exact) for n in found][-1] == ("lead plaque", "Lead Pluck", False)

    assert find("Renomme la piste quatre en refrain.".split(), NAMES) == []
    assert find("Passant Fa dièse mineur à 140 BPM.".split(), NAMES) == []

    unknown = find("Mets un compresseur sur la piste Zorglub.".split(), NAMES)
    assert unknown and unknown[0].name is None


def test_a_clear_french_phrase_with_known_names_is_sure():
    verdict = judge(sure("Mets", "Serum", "sur", "la", "piste", "Lead", "Pluck."), speech(), NAMES)
    assert not verdict.doubtful, verdict.reasons


@pytest.mark.parametrize(
    ("heard", "samples", "reason"),
    [
        (Heard(""), np.zeros(RATE, np.float32), "rien entendu"),
        (sure("Euh."), speech(0.3), "trop peu de parole"),
        (sure("Euh."), speech(), "un seul mot"),
        (sure("Turn", "the", "bass", "up", "a", "little", "bit."), speech(), "pas du français"),
        (
            sure("Mets", "un", "compresseur", "sur", "la", "piste", "Zorglub."),
            speech(),
            "aucun nom du projet",
        ),
        (sure("Ajoute", "Valhalla", "Supermassif", "sur", "Pad", "Ambient."), speech(), "est-ce"),
    ],
)
def test_each_rule_makes_a_phrase_doubtful_and_says_why(heard, samples, reason):
    verdict = judge(heard, samples, NAMES)
    assert verdict.doubtful
    assert any(reason in r for r in verdict.reasons), verdict.reasons


def test_an_uncertain_word_is_marked():
    heard = Heard(
        "Ajoute du reverb",
        [Word("Ajoute", 0.99), Word("du", 0.99, 0.4), Word("reverb", WORD_SURE - 0.2, 0.6)],
    )
    verdict = judge(heard, speech(), NAMES)
    assert verdict.doubtful and verdict.uncertain == [2]
    assert verdict.reasons == ["des mots incertains"]


def test_silence_has_no_speech_and_a_voice_has_some():
    assert speech_seconds(np.zeros(RATE * 2, np.float32)) == 0.0
    assert speech_seconds(speech()) > 1.0


def ask(table: Path, requests: list[dict]) -> list[dict]:
    out = io.StringIO()
    run(None, table, io.StringIO("\n".join(json.dumps(r) for r in requests) + "\n"), out)
    return [json.loads(line) for line in out.getvalue().splitlines()]


def pcm(samples: np.ndarray) -> str:
    return base64.b64encode(
        np.clip(np.round(samples * 32768), -32768, 32767).astype("<i2").tobytes()
    ).decode()


def test_the_replay_hears_the_phrase_it_was_given_and_nothing_else(tmp_path):
    said, muttered = speech(), speech(1.5)
    phrase = "Mets un compresseur sur la 808."
    table = tmp_path / "heard.json"
    table.write_text(
        json.dumps(
            {
                "heard": {
                    digest(said): {
                        "text": phrase,
                        "words": [[w, 0.99, i * 0.3] for i, w in enumerate(phrase.split())],
                    }
                }
            }
        ),
        encoding="utf-8",
    )
    replay = ReplayTranscriber(table)
    assert replay.transcribe(said).text == phrase
    assert replay.transcribe(said * 0.5).text == ""

    loaded, sure_one, unknown = ask(
        table,
        [{"id": 0, "method": "load"}]
        + [
            {"id": n + 1, "method": "transcribe", "samples": pcm(samples), "names": NAMES}
            for n, samples in enumerate((said, muttered))
        ],
    )
    assert loaded["event"] == "loaded" and loaded["transcriber"] == "replay"
    assert sure_one["event"] == "heard" and sure_one["text"] == phrase and not sure_one["doubtful"]
    assert unknown["event"] == "heard" and unknown["doubtful"]


def test_the_download_verifies_through_windows_and_its_failure_reaches_the_daw_in_ascii(
    monkeypatch, tmp_path
):
    """In Windows Sandbox, Python's own roots did not hold GitHub's, and the
    sentence reached Proof with its accents broken (a piped stdout writes the ANSI code page)."""
    import ssl
    import urllib.error

    import truststore

    from daw_services.voice import parakeet
    from daw_services.voice.service import install

    seen = {}

    def refused(url, timeout, context=None):
        seen["context"] = context
        raise urllib.error.URLError("CERTIFICATE_VERIFY_FAILED")

    monkeypatch.setattr(parakeet.urllib.request, "urlopen", refused)
    out = io.StringIO()
    assert install(tmp_path, out) == 1
    assert isinstance(seen["context"], truststore.SSLContext)
    assert isinstance(seen["context"], ssl.SSLContext)
    line = out.getvalue().strip()
    assert line.isascii()
    assert "téléchargement" in json.loads(line)["message"]


def test_the_weights_come_from_a_fixed_commit_and_a_changed_file_is_refused(tmp_path, monkeypatch):
    """The GitHub archive was replaced by another export, and
    every first install refused its encoder. The four files come one by one from a commit that cannot move."""
    import hashlib

    from daw_services.voice import parakeet

    served = {name: name.encode() * 3 for name in parakeet.FILES}
    monkeypatch.setattr(
        parakeet,
        "FILES",
        {name: (hashlib.sha256(data).hexdigest(), len(data)) for name, data in served.items()},
    )
    asked = []

    def answer(url, timeout, context=None):
        asked.append(url)
        return io.BytesIO(served[url.rsplit("/", 1)[1]])

    monkeypatch.setattr(parakeet.urllib.request, "urlopen", answer)
    seen = []
    parakeet.install(tmp_path, seen.append)
    assert parakeet.installed(tmp_path)
    assert all(f"/resolve/{parakeet.COMMIT}/" in url for url in asked) and len(asked) == 4
    assert seen[-1] == 1.0 and seen == sorted(seen)

    served["encoder.int8.onnx"] = b"another export"
    with pytest.raises(RuntimeError, match="encoder.int8.onnx ne correspond pas"):
        parakeet.install(tmp_path / "again", seen.append)
    assert not parakeet.installed(tmp_path / "again")
