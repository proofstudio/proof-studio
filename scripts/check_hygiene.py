#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-only
# Copyright (C) 2026 Samy B and contributors

"""Static checks for the three hygiene rules on core/ C++ sources.

Rule 1: no hard-coded visual values. Colours, sizes and font sizes come from
        core/ui/tokens/tokens.json through daw::ui::Tokens, and so do the
        durations and rates of what moves on screen (motion.*): a
        literal handed to a timer, a fade or an animation is refused.
Rule 2: a panel never knows where it is. It arranges the children it owns,
        from token metrics, and that is all: reading its parent's geometry or
        the screen's is refused everywhere but in a layout host (files named
        *View.cpp, *Layout*.cpp, *Window.cpp).
        Placing a component is refused outside those hosts and the panels
        themselves (core/ui/panels/, or a *Panel file).
Rule 3: core/domain includes nothing from JUCE, Tracktion or ui.
Rule 7: no « vous » in a literal of core/ui or core/app: Proof says « tu » ; no « OK » button.
Rule 8: every Internet host the shipped code reaches has its row in docs/reseau.md, and every row its place.
Rule 10: every text of the screen is inside tr() and has its English (scripts/textes.py).
Rule 9: font.size.micro (12 px) only for a legend in capitals, never for a word or a number read as text.
Rule 11: every source file opens with its licence and its copyright. `--headers` writes the missing ones.

Standard library only. Exit code 1 on any violation.
"""

from __future__ import annotations

import re
import sys
from pathlib import Path

import textes

ROOT = Path(__file__).resolve().parent.parent
CORE = ROOT / "core"
CPP_SUFFIXES = {".h", ".hpp", ".cpp"}

# Rule 1: literal visual values.
VISUAL_PATTERNS = [
    (re.compile(r"\bColours::\w+"), "named JUCE colour"),
    (re.compile(r"\bColour\s*\(\s*0x[0-9a-fA-F]+"), "hex colour literal"),
    (re.compile(r"\bColour\s*\(\s*\d+\s*,"), "RGB colour literal"),
    (re.compile(r"\bColour::from(RGB|RGBA|HSV|FloatRGBA)\s*\(\s*[\d.]"), "colour literal"),
    (re.compile(r"\bColour::fromString\s*\(\s*\""), "colour string literal"),
    (re.compile(r"\b(FontOptions|Font|withHeight|setFont)\s*\(\s*\d"), "font size literal"),
    (re.compile(r"\b(setSize|centreWithSize|setResizeLimits)\s*\(\s*\d"), "size literal"),
    (re.compile(r"\b(reduced|expanded|withTrimmed\w+|removeFrom\w+)\s*\(\s*\d"), "spacing literal"),
    (re.compile(r"\b(fillRoundedRectangle|drawRoundedRectangle)\s*\([^;]*,\s*\d+(\.\d+)?f?\s*\)"),
     "radius literal"),
    # Motion: how long a movement lasts, how often the screen is redrawn.
    (re.compile(r"\b(startTimer|startTimerHz|withDurationMs|setDurationMs)\s*\(\s*\d"), "duration literal"),
    (re.compile(r"\b(fadeIn|fadeOut)\s*\([^,;]+,\s*\d"), "duration literal"),
    (re.compile(r"\banimateComponent\s*\((?:[^,;]+,){3}\s*\d"), "duration literal"),
]

# Rule 2, first half: placing a component is for a layout host, or for a panel
# arranging the children it owns.
GEOMETRY_CALL = re.compile(r"\b(setBounds|setTopLeftPosition|setCentrePosition|setBoundsRelative)\s*\(")

# Rule 2, second half: asking where you are, or how big the thing around you is.
# That is the question a panel must never be able to answer, and no amount of
# FlexBox hides it.
CONTEXT_CALL = re.compile(
    r"\b(getParentComponent|getParentWidth|getParentHeight|getParentMonitorArea"
    r"|getTopLevelComponent|getScreenBounds|getScreenPosition|getScreenX|getScreenY)\s*\("
)

# Rule 3: forbidden includes in the domain.
DOMAIN_FORBIDDEN_INCLUDE = re.compile(r'#\s*include\s*[<"](juce_|tracktion_|daw/ui/|clap/|pluginterfaces/)')

# The token loader is the one place allowed to build colours from strings.
TOKEN_LOADER = CORE / "ui" / "src" / "Tokens.cpp"

LINE_COMMENT = re.compile(r"//.*$")

# ctest takes a test's name as a list: a semicolon cuts it, the filter then
# matches no test case, doctest runs none and the test "passes". Four tests
# never ran in the CI that way.
TEST_NAME_WITH_SEMICOLON = re.compile(r'\bTEST_CASE\s*\(\s*"[^"]*;')


# Rule 5: F1 shows what docs/gestes.md says, page by page,
# line by line. The document is the reference; the table in Gestures.cpp
# follows it.
GESTURES_SOURCE = CORE / "ui" / "src" / "model" / "Gestures.cpp"
GESTURES_DOC = ROOT / "docs" / "gestes.md"
_LITERAL = r'"(?:[^"\\]|\\.)*"'
_PAGE = re.compile(r'\{\s*"(\w+)",\s*\{')
_MARKED = r"(?:trKey\(\s*)?((?:" + _LITERAL + r"\s*)+)\)?"  # trKey("…"): its English is in anglais.txt (rule 10)
_PAIR = re.compile(r"\{\s*" + _MARKED + r",\s*" + _MARKED + r"\s*\}")
_DOC_PAGE = re.compile(r"^## .*\(`(\w+)`\)\s*$")
_DOC_ROW = re.compile(r"^\| (.+?) \| (.+?) \|\s*$")


def _joined(literals: str) -> str:
    return "".join(part[1:-1] for part in re.findall(_LITERAL, literals))


def gestures_in_source() -> list[tuple[str, str, str]]:
    text = GESTURES_SOURCE.read_text(encoding="utf-8")
    pages = [(match.start(), match.group(1)) for match in _PAGE.finditer(text)]
    found = []
    for match in _PAIR.finditer(text):
        page = [name for start, name in pages if start < match.start()]
        if page:
            found.append((page[-1], _joined(match.group(1)), _joined(match.group(2))))
    return found


def gestures_in_doc() -> list[tuple[str, str, str]]:
    found = []
    page = None
    for line in GESTURES_DOC.read_text(encoding="utf-8").splitlines():
        if heading := _DOC_PAGE.match(line):
            page = heading.group(1)
        elif (row := _DOC_ROW.match(line)) and page and row.group(1) not in ("Geste", "---"):
            found.append((page, row.group(1).replace("\\|", "|"), row.group(2).replace("\\|", "|")))
    return found


# The same page in English, what F1 shows on an English screen: written from the table of
# rule 10, never by hand. `python scripts/check_hygiene.py --gestures` writes it again.
GESTURES_ENGLISH = ROOT / "docs" / "gestures.md"
ENGLISH_PAGES = {
    "canvas": "The Canvas (F5)",
    "channel_rack": "The channel rack (F6)",
    "transport": "The transport",
    "browser": "The browser",
    "mixer": "The Mixer (F10)",
    "flux": "The signal flow, the “Flow” view of the Mixer (F3)",
    "copilot": "Proof, your cards and your AI",
    "history": "The history",
    "direction": "The Direction (F11)",
    "kit": "The Kit",
    "audio": "Audio (F12)",
    "sample": "The sample page, a window of its own",
    "roll": "The large piano roll window (F7)",
}


def gestures_in_english() -> str:
    table, _ = textes.read_table()
    lines = [
        "# Proof Studio, every gesture",
        "",
        "Page by page, exactly what F1 shows on the page under the pointer. Written from the French page",
        "([gestes.md](gestes.md)) and `core/domain/anglais.txt` by `python scripts/check_hygiene.py --gestures`:",
        "change those, not this file.",
    ]
    page = None
    for name, gesture, effect in gestures_in_source():
        if name != page:
            page = name
            lines += ["", f"## {ENGLISH_PAGES[name]} (`{name}`)", "", "| Gesture | What it does |", "|---|---|"]
        cells = [table.get(cell, (0, cell))[1].replace("|", "\\|") for cell in (gesture, effect)]
        lines.append(f"| {cells[0]} | {cells[1]} |")
    return "\n".join(lines) + "\n"


# Rule 6: a narrow literal with a letter beyond ASCII, given to juce::Logger::writeToLog on its
# own or added to a juce::String, is read byte by byte (CharPointer_ASCII): « é » comes out « Ã© » in daw.log.
# It goes through juce::String::fromUTF8, or a helper that does (fromUtf8, toJuce, u8, utf8), at any depth.
LOG_CALL = re.compile(r"\bwriteToLog\s*\(")
LOG_TOKEN = re.compile(
    r'(\b(?:u8|L|u|U))?"((?:[^"\\\n]|\\.)*)"'  # a literal, and its prefix
    r"|(\b(?:fromUTF8|fromUtf8|toJuce|u8|utf8)\s*)?\(|\)"  # a parenthesis, a UTF-8 helper's or not
)


def log_literals_outside_utf8(text: str) -> list[tuple[int, str]]:
    """(line, literal) of each narrow non-ASCII literal in a writeToLog call that no UTF-8 helper takes."""
    found = []
    for call in LOG_CALL.finditer(text):
        # To the call's own closing parenthesis: a « ; » inside a literal does not end it.
        helpers = [False]  # one per open parenthesis: is it a UTF-8 helper's
        for token in LOG_TOKEN.finditer(text, call.end()):
            if token.group(0) == ")":
                if len(helpers) == 1:
                    break
                helpers.pop()
            elif token.group(0).endswith("(") and not token.group(0).startswith('"'):
                helpers.append(token.group(3) is not None)
            elif not token.group(1) and not token.group(2).isascii() and not any(helpers):
                found.append((text.count("\n", 0, token.start()) + 1, token.group(0)))
    return found


# Rule 7: Proof says « tu » (the audit): no « vous » in a
# literal of the screen's code, comments aside.
VOUS = re.compile(r'"(?:[^"\\\n]|\\.)*\b[Vv]ous\b(?:[^"\\\n]|\\.)*"')
# And no button says « OK »: it says what it does.
OK_BUTTON = re.compile(r'"OK"')
# Rule 9: the smallest size, font.size.micro, is for the
# legends in capitals only (caps()); a word or a number read as text is at font.size.caption at least.
SMALL_TEXT = re.compile(r'\b(?:sans|mono)\(\s*"font\.size\.micro"')
# Its one exception: a name drawn inside a row of the grid (a block, a note, a key, a tempo), whose row is 11 to
# 12 px high and cannot hold 14; the line above says so with this marker.
GRID_ROW = "// rule 9: inside a grid row"


# Rule 8: every place the shipped code talks to the Internet has its row in docs/reseau.md, and every row
# its place: an address in a string literal of core/ (tests aside) or services/src, and "--no-offline" given to uv,
# which reaches PyPI. Read both ways, like rule 5.
NETWORK_DOC = ROOT / "docs" / "reseau.md"
NETWORK_HOST = re.compile(r"""["']https?://([A-Za-z0-9.-]+)""")
NETWORK_UV_ONLINE = re.compile(r'"--no-offline"')
NETWORK_ROW = re.compile(r"^\| `([^`]+)` \| `([^`]+)` \|")


def network_in_source() -> set[tuple[str, str]]:
    found = set()
    services = ROOT / "services" / "src"
    paths = [p for p in cpp_files(CORE) if "/tests/" not in p.as_posix()]
    paths += sorted(services.rglob("*.py")) if services.exists() else []
    for path in paths:
        rel = path.relative_to(ROOT).as_posix()
        # Raw lines: LINE_COMMENT would cut "https://" itself.
        for line in path.read_text(encoding="utf-8").splitlines():
            # This machine's own sockets are not the network (docs/reseau.md): a check's fake endpoint.
            found.update((rel, host) for host in NETWORK_HOST.findall(line) if host != "127.0.0.1")
            if NETWORK_UV_ONLINE.search(line):
                found.add((rel, "pypi.org"))
    return found


def network_in_doc() -> set[tuple[str, str]]:
    rows = (NETWORK_ROW.match(line) for line in NETWORK_DOC.read_text(encoding="utf-8").splitlines())
    return {(row.group(1), row.group(2)) for row in rows if row}


# Rule 11. The two lines and what opens a comment, by suffix.
HEADER = ("SPDX-License-Identifier: AGPL-3.0-only", "Copyright (C) 2026 Samy B and contributors")
COMMENT = {".h": "//", ".cpp": "//", ".rc": "//", ".cmd": "rem"} | dict.fromkeys(
    (".py", ".ps1", ".sh", ".cmake", ".txt"), "#"
)
SOURCES = ("core", "cmake", "scripts", "services/src", "services/tests", "services/tools", "tools")


def without_header() -> list[Path]:
    files = [ROOT / "CMakeLists.txt"]
    for folder in SOURCES:
        files += [p for p in (ROOT / folder).rglob("*") if p.suffix in COMMENT and "__pycache__" not in p.parts]
    return [
        path
        for path in sorted(files)
        if (path.suffix != ".txt" or path.name == "CMakeLists.txt")
        and not all(line in path.read_text(encoding="utf-8-sig")[:300] for line in HEADER)
    ]


def write_header(path: Path) -> None:
    """At the top, under what must stay first: a shebang, a byte order mark, @echo off."""
    data = path.read_bytes()
    end = b"\r\n" if b"\r\n" in data else b"\n"
    first = b"\xef\xbb\xbf" if data.startswith(b"\xef\xbb\xbf") else b""
    if data.startswith((b"#!", b"@echo off")):
        first = data[: data.index(b"\n") + 1]
    lines = [f"{COMMENT[path.suffix]} {line}".encode() for line in HEADER]
    rest = data[len(first) :]
    path.write_bytes(first + end.join(lines) + end + (end if rest.strip() else b"") + rest)


def cpp_files(base: Path) -> list[Path]:
    if not base.exists():
        return []
    return sorted(p for p in base.rglob("*") if p.suffix in CPP_SUFFIXES)


def is_layout_host(path: Path) -> bool:
    return (
        path.stem.endswith("View")
        or "Layout" in path.stem
        or path.stem.endswith("Window")
    )


def is_panel(path: Path) -> bool:
    rel = path.relative_to(CORE).as_posix()
    return rel.startswith("ui/panels/") or "ui/include/daw/ui/panels/" in rel or path.stem.endswith("Panel")


def code_lines(path: Path):
    for number, raw in enumerate(path.read_text(encoding="utf-8").splitlines(), start=1):
        yield number, LINE_COMMENT.sub("", raw)


def main() -> int:
    if "--headers" in sys.argv[1:]:
        for path in without_header():
            write_header(path)

    violations = [f"{p.relative_to(ROOT).as_posix()}: rule 11 (no licence header)" for p in without_header()]

    for path in cpp_files(CORE / "ui") + cpp_files(CORE / "app"):
        rel = path.relative_to(ROOT).as_posix()
        for number, line in code_lines(path):
            for pattern, label in VISUAL_PATTERNS:
                if path != TOKEN_LOADER and pattern.search(line):
                    violations.append(f"{rel}:{number}: rule 1 ({label}): {line.strip()}")
            if GEOMETRY_CALL.search(line) and not (is_layout_host(path) or is_panel(path)):
                violations.append(f"{rel}:{number}: rule 2 (geometry outside layout host): {line.strip()}")
            if CONTEXT_CALL.search(line) and not is_layout_host(path):
                violations.append(f"{rel}:{number}: rule 2 (a panel asks where it is): {line.strip()}")

    for path in cpp_files(CORE / "domain"):
        rel = path.relative_to(ROOT).as_posix()
        for number, line in code_lines(path):
            if DOMAIN_FORBIDDEN_INCLUDE.search(line):
                violations.append(f"{rel}:{number}: rule 3 (domain includes UI/framework): {line.strip()}")

    for path in sorted(p for p in CORE.rglob("*Tests.cpp")):
        rel = path.relative_to(ROOT).as_posix()
        for number, line in code_lines(path):
            if TEST_NAME_WITH_SEMICOLON.search(line):
                violations.append(f"{rel}:{number}: rule 4 (a semicolon in a test name): {line.strip()}")

    for path in cpp_files(CORE / "ui") + cpp_files(CORE / "app"):
        rel = path.relative_to(ROOT).as_posix()
        raw = path.read_text(encoding="utf-8").splitlines()
        for number, line in code_lines(path):
            if VOUS.search(line):
                violations.append(f"{rel}:{number}: rule 7 (« vous », Proof says « tu »): {line.strip()}")
            if OK_BUTTON.search(line):
                violations.append(f"{rel}:{number}: rule 7 (« OK », a button says what it does): {line.strip()}")
            if SMALL_TEXT.search(line) and GRID_ROW not in raw[number - 2]:
                violations.append(f"{rel}:{number}: rule 9 (12 px is for a legend in capitals): {line.strip()}")

    for path in cpp_files(CORE):
        rel = path.relative_to(ROOT).as_posix()
        for number, literal in log_literals_outside_utf8(path.read_text(encoding="utf-8")):
            violations.append(f"{rel}:{number}: rule 6 (a log line in Latin-1, not UTF-8): {literal}")

    source, doc = gestures_in_source(), gestures_in_doc()
    if source != doc:
        missing = [g for g in source if g not in doc]
        extra = [g for g in doc if g not in source]
        violations.append(
            f"docs/gestes.md: rule 5 (F1 and the document differ): only in F1 {missing[:3]}, only in the doc {extra[:3]}"
            + ("" if missing or extra else " (the same lines, not in the same order)")
        )

    if not GESTURES_ENGLISH.exists() or GESTURES_ENGLISH.read_text(encoding="utf-8") != gestures_in_english():
        violations.append(
            "docs/gestures.md: rule 5 (not what F1 says in English): python scripts/check_hygiene.py --gestures"
        )

    source_network, doc_network = network_in_source(), network_in_doc()
    for rel, host in sorted(source_network - doc_network):
        violations.append(f"{rel}: rule 8 (talks to {host}, not in docs/reseau.md)")
    for rel, host in sorted(doc_network - source_network):
        violations.append(f"docs/reseau.md: rule 8 (a row for {rel} and {host}, which the code no longer reaches)")

    violations += textes.violations()

    if violations:
        print("Hygiene violations:")
        print("\n".join(violations))
        return 1

    print("Hygiene checks passed.")
    return 0


if __name__ == "__main__":
    if sys.argv[1:] == ["--gestures"]:
        GESTURES_ENGLISH.write_text(gestures_in_english(), encoding="utf-8", newline="\n")
        sys.exit(0)
    sys.exit(main())
