# SPDX-License-Identifier: AGPL-3.0-only
# Copyright (C) 2026 Samy B and contributors

"""The language of what the services say: the one of the screen, handed by Proof in the
environment, French without it. Each text is written twice, side by side. The prompts stay in French, the
words their benches judged; only the language of the answer changes."""

from __future__ import annotations

import os

LANGUAGE_VARIABLE = "DAW_IA_LANGUE"


def english() -> bool:
    return os.environ.get(LANGUAGE_VARIABLE) == "en"


def tr(french: str, in_english: str) -> str:
    return in_english if english() else french
