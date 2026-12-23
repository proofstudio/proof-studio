# SPDX-License-Identifier: AGPL-3.0-only
# Copyright (C) 2026 Samy B and contributors

"""Why a local service failed, in the person's words.

A model that does not download and a full disk used to reach the screen as the exception's own text:
« La séparation a échoué : <urlopen error [Errno 11001] getaddrinfo failed> ».
"""

from __future__ import annotations

import errno
import urllib.error

from daw_services.langue import tr


def reason(failure: BaseException) -> str:
    """The end of the sentence « … a échoué : ». The exception itself still goes to the log."""
    if isinstance(failure, (urllib.error.URLError, TimeoutError, ConnectionError)):
        return tr(
            "son modèle ne se télécharge pas (pas de connexion à internet, ou son serveur ne répond pas). "
            "Reconnecte-toi, puis recommence ; le reste de Proof Studio marche sans.",
            "its model could not be downloaded (no internet connection, or its server does not answer). "
            "Reconnect, then try again; the rest of Proof Studio works without it.",
        )
    if isinstance(failure, OSError) and failure.errno == errno.ENOSPC:
        return tr(
            "le disque est plein. Libère de la place, puis recommence.",
            "the disk is full. Free some space, then try again.",
        )
    return str(failure)
