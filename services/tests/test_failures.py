# SPDX-License-Identifier: AGPL-3.0-only
# Copyright (C) 2026 Samy B and contributors

"""What a failed download or a full disk says to the person."""

from __future__ import annotations

import errno
import urllib.error

from daw_services.failures import reason


def test_a_network_gone_is_said_without_the_words_of_urllib() -> None:
    said = reason(urllib.error.URLError(OSError(11001, "getaddrinfo failed")))

    assert "connexion à internet" in said and "marche sans" in said
    assert "urlopen" not in said and "getaddrinfo" not in said


def test_a_download_that_stalls_is_the_network_too() -> None:
    assert "connexion à internet" in reason(TimeoutError("The read operation timed out"))


def test_a_full_disk_is_said_as_a_full_disk() -> None:
    said = reason(OSError(errno.ENOSPC, "No space left on device"))

    assert "disque est plein" in said and "Errno" not in said


def test_any_other_failure_keeps_its_own_sentence() -> None:
    assert reason(ValueError("les poids ne sont pas ceux de Meta")) == "les poids ne sont pas ceux de Meta"
