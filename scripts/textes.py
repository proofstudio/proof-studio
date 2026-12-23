# SPDX-License-Identifier: AGPL-3.0-only
# Copyright (C) 2026 Samy B and contributors

"""Rule 10 of check_hygiene.py: no text of Proof without its English.

A text of the screen is French in the code, inside tr("…") or trKey("…"); its English is one line of
core/domain/anglais.txt. This module reads both and says:
  - a key without a line, a line no key asks for;
  - an English that loses or invents a {1}, or that still holds French;
  - a literal that looks French outside tr(): a text somebody forgot, unless scripts/pas-des-textes.txt says why not.

`python scripts/textes.py` prints the French literals outside tr() that no exception covers, ready to be pasted there.
Standard library only.
"""

from __future__ import annotations

import json
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
CORE = ROOT / "core"
TABLE = CORE / "domain" / "anglais.txt"
EXCEPTIONS = ROOT / "scripts" / "pas-des-textes.txt"

TOKEN = re.compile(
    r"""(?P<skip>\s+|//[^\n]*|/\*.*?\*/|^[ \t]*\#(?:[^\n\\]|\\.|\\\n)*)
    |(?P<raw>(?:u8)?R"(?P<mark>\w*)\((?P<rawbody>.*?)\)(?P=mark)")
    |(?P<text>(?:u8|L)?"(?P<body>(?:[^"\\\n]|\\.)*)"(?:_s|sv|s)?)
    |(?P<number>\b\d[\w'.]*)
    |(?P<char>'(?:[^'\\\n]|\\.)+')
    |(?P<name>[A-Za-z_]\w*)
    |(?P<sign>.)""",
    re.X | re.S | re.M,
)
LINE = re.compile(r'^"((?:[^"\\]|\\.)*)" = "((?:[^"\\]|\\.)*)"$')
HOLE = re.compile(r"\{(\d+)(<2)?(\|)?")
BYTES = re.compile(r"(?:\\x[0-9A-Fa-f]{2})+")
# What the journal says stays French: nobody reads it on the screen.
JOURNAL = {"writeToLog", "logLine", "DBG", "jassert", "jassertfalse", "static_assert", "log", "note_log", "timing"}
# The services' own `say`, which only writes the journal.
JOURNAL_OF = {"SoundService.cpp": {"say"}, "NotesService.cpp": {"say"}, "TransportSync.cpp": {"remember"}}
FRENCH_LETTER = re.compile(r"[àâçèéêëîïôùûœÀÂÇÈÉÊÎÔÛŒ«»]")
FRENCH_WORD = re.compile(
    r"(?<!-)\b(?:le|les|une|des|du|dans|sur|avec|sans|pour|pas|est|sont|ton|tes|cette|qui|que|aux|ses|elle|rien|ligne|canal"
    r"|mesure|toile|morceau|piste)\b(?!-)|(?<![\w'])[dljcnmts]'[A-Za-zÀ-ÿ]",
    re.I,
)
WORD = re.compile(r"[a-zà-ÿœ]{4,}")
LIKE_A_TEXT = re.compile(r"\w \w|^\W*[A-ZÀ-Ý][a-zà-ÿ]")


def readable(literal: str) -> str:
    """The \\x.. escapes of a literal as the letters they are."""
    return BYTES.sub(lambda m: bytes(int(h, 16) for h in re.findall(r"\\x(..)", m.group(0))).decode("utf-8"), literal)


# The verifications, the benches, the developer's sheets and what only writes the journal: they speak to who
# builds Proof.
NOT_THE_SCREEN = re.compile(
    r"/(?:tests|tools)/|/(?:Verification\w*|AskOnce|BeatFile|MixFile|MixOnce|PlaybackProbe|AuditSheetView|GalleryView|NativeWindow|StallWatch)\.\w+$"
)


def shipped_files() -> list[Path]:
    return sorted(
        path for path in CORE.rglob("*")
        if path.suffix in {".h", ".cpp"} and not NOT_THE_SCREEN.search(path.as_posix())
    )


# The titles of the pages, in the workspace the program opens: read as keys, WorkspaceManifest gives them to tr().
PAGES = ROOT / "workspaces" / "beatmaker.json"


def page_titles() -> list[str]:
    return [page["title"] for page in json.loads(PAGES.read_text(encoding="utf-8"))["layout"]["pages"]]


def read_code(text: str, journal: frozenset[str] | set[str] = frozenset()) -> tuple[list[tuple[int, str]], list[tuple[int, str]]]:
    """(line, literal) of every key of tr()/trKey(), and of every literal outside them and outside the journal."""
    keys: list[tuple[int, str]] = []
    others: list[tuple[int, str]] = []
    # One per open bracket: the name before it, whether it is in the journal's, whether we are still in the
    # first argument of a tr(), and how many of its keys were found (dropped when a « ? » shows a condition).
    stack = [["", False, False, 0]]
    line, name, pending = 1, "", None  # pending: adjacent literals, joined as the compiler does

    def flush() -> None:
        nonlocal pending
        if pending is not None:
            top = stack[-1]
            in_key = any(level[2] for level in stack)
            if in_key:
                keys.append(pending)
                top[3] += 1
            elif not top[1]:
                others.append(pending)
            pending = None

    for match in TOKEN.finditer(text):
        kind = match.lastgroup
        if match.group("skip") is not None:
            line += match.group(0).count("\n")
            continue
        if match.group("text") is not None:
            pending = (line, match.group("body")) if pending is None else (pending[0], pending[1] + match.group("body"))
            continue
        flush()
        sign = match.group("sign")
        if sign in ("(", "[", "{"):
            call = name if sign == "(" else ""
            stack.append([call, stack[-1][1] or call in JOURNAL or call in journal, call in ("tr", "trKey"), 0])
        elif sign in (")", "]", "}"):
            if len(stack) > 1:
                inner = stack.pop()
                stack[-1][3] += inner[3] if inner[0] not in ("tr", "trKey") else 0
        elif sign == "," and stack[-1][2]:
            stack[-1][2] = False
        elif sign == ":" and stack[-1][2]:
            stack[-1][3] = 0  # a branch is said: the next « ? » is another condition's
        elif sign == "?" and stack[-1][2]:
            for found in keys[len(keys) - stack[-1][3]:] if stack[-1][3] else []:
                others.append(found)
            if stack[-1][3]:
                del keys[-stack[-1][3]:]
            stack[-1][3] = 0
        elif match.group("raw") is not None and not stack[-1][1]:
            others.append((line, match.group("rawbody")))
        name = match.group("name") or ""
        line += match.group(0).count("\n")
    flush()
    return [(n, readable(t)) for n, t in keys if t], [(n, readable(t)) for n, t in others]


def read_table() -> tuple[dict[str, tuple[int, str]], list[str]]:
    table: dict[str, tuple[int, str]] = {}
    wrong = []
    for number, line in enumerate(TABLE.read_text(encoding="utf-8").splitlines(), start=1):
        if not line or line.startswith("#"):
            continue
        if (row := LINE.match(line)) is None:
            wrong.append(f"core/domain/anglais.txt:{number}: rule 10 (not a line of the table): {line[:80]}")
        elif row.group(1) in table:
            wrong.append(f"core/domain/anglais.txt:{number}: rule 10 (said twice): {row.group(1)[:80]}")
        else:
            table[row.group(1)] = (number, row.group(2))
    return table, wrong


def holes(text: str) -> tuple[set[str], set[str]]:
    """The numbers a text shows, and those it only counts with."""
    shown, counted = set(), set()
    for number, below_two, bar in HOLE.findall(text):
        (counted if below_two or bar else shown).add(number)
    return shown, counted


def words_of(text: str) -> set[str]:
    return set(WORD.findall(text.replace("\\n", " ").lower()))


def french_only(table: dict[str, tuple[int, str]]) -> set[str]:
    """The words the French column holds and the English one never does."""
    french, english = set(), set()
    for key, (_, said) in table.items():
        french |= words_of(key)
        english |= words_of(said)
    return french - english


def looks_french(text: str, table: dict[str, tuple[int, str]], lexicon: set[str]) -> bool:
    if text in table:
        return table[text][1] != text
    if FRENCH_LETTER.search(text) or (" " in text and FRENCH_WORD.search(text)):
        return True
    # A word alone in small letters is a name of the code's (« suite.on », « --verify-flux »): not judged.
    return bool(LIKE_A_TEXT.search(text) and words_of(text) & lexicon)


def exceptions() -> set[tuple[str, str]]:
    """« file: text » lines, or « file: * » for a file whose texts are all something else than the screen's."""
    found = set()
    for line in EXCEPTIONS.read_text(encoding="utf-8").splitlines():
        if line and not line.startswith("#"):
            where, _, text = line.partition(": ")
            found.add((where, text))
    return found


def forgotten(others: dict[str, list[tuple[int, str]]], table) -> list[tuple[str, int, str]]:
    lexicon = french_only(table)
    return [(rel, number, text) for rel, literals in others.items() for number, text in literals
            if looks_french(text, table, lexicon)]


def violations() -> list[str]:
    table, found = read_table()
    keys: dict[str, tuple[str, int]] = {}
    others: dict[str, list[tuple[int, str]]] = {}
    for path in shipped_files():
        rel = path.relative_to(ROOT).as_posix()
        mine, others[rel] = read_code(path.read_text(encoding="utf-8"), JOURNAL_OF.get(path.name, set()))
        for number, key in mine:
            keys.setdefault(key, (rel, number))

    for title in page_titles():
        keys.setdefault(title, ("workspaces/beatmaker.json", 1))

    for key, (rel, number) in keys.items():
        if key not in table:
            found.append(f"{rel}:{number}: rule 10 (no English in core/domain/anglais.txt): {key[:100]}")
    for key, (number, english) in table.items():
        where = f"core/domain/anglais.txt:{number}"
        if key not in keys:
            found.append(f"{where}: rule 10 (no code says it any more): {key[:100]}")
        shown, counted = holes(key)
        shown_there, counted_there = holes(english)
        if shown != shown_there or not counted_there <= shown | counted:
            found.append(f"{where}: rule 10 (the {{n}} are not the same): {key[:60]} / {english[:60]}")
        if FRENCH_LETTER.search(english) or FRENCH_WORD.search(english):
            found.append(f"{where}: rule 10 (French in the English): {english[:100]}")

    allowed = exceptions()
    used = set()
    for rel, number, text in forgotten(others, table):
        for entry in ((rel, text), (rel, "*")):
            if entry in allowed:
                used.add(entry)
                break
        else:
            found.append(f"{rel}:{number}: rule 10 (French outside tr(), see scripts/pas-des-textes.txt): {text[:100]}")
    for rel, text in sorted(allowed - used):
        found.append(f"scripts/pas-des-textes.txt: rule 10 (an exception nothing needs any more): {rel}: {text[:80]}")
    return found


if __name__ == "__main__":
    sys.stdout.reconfigure(encoding="utf-8")
    words, _ = read_table()
    known = exceptions() if EXCEPTIONS.exists() else set()
    literals = {
        p.relative_to(ROOT).as_posix(): read_code(p.read_text(encoding="utf-8"), JOURNAL_OF.get(p.name, set()))[1]
        for p in shipped_files()
    }
    for rel, _, text in forgotten(literals, words):
        if (rel, text) not in known and (rel, "*") not in known:
            print(f"{rel}: {text}")
