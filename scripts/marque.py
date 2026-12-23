# SPDX-License-Identifier: AGPL-3.0-only
# Copyright (C) 2026 Samy B and contributors

"""The images of the Proof Studio brand, drawn from assets/marque.

Run by scripts/marque.cmd, which brings the two modules it needs. Replayable: the same SVG and the same font
give the same files.

- core/app/resources/proof.ico: every size Windows asks for (16, 20, 24, 32, 40, 48, 64, 256 px), each drawn
  from the SVG made for it: proof-icone-16.svg up to 20 px, proof-icone-32.svg from 24 to
  32 px, proof-icone.svg from 40 px.
- core/ui/marque/proof-icone-256.png: the logo, for the screens that show it.
- assets/marque/proof-mot.svg: the word « proof » in Instrument Sans SemiBold, as outlines (no live text), tracked
  -0.03 em, ink #1B2333.
- core/ui/marque/proof-mot.png: that word for the head of « À propos », 2x for sharp screens.
- scripts/installer/proof-accueil.bmp and proof-petit.bmp: the installer's welcome image and its small corner logo
  (BMP, which every Inno Setup 6 reads).
"""

import struct
import sys
from io import BytesIO
from pathlib import Path

import resvg_py
from fontTools.pens.boundsPen import BoundsPen
from fontTools.pens.svgPathPen import SVGPathPen
from fontTools.pens.transformPen import TransformPen
from fontTools.ttLib import TTFont
from PIL import Image

ROOT = Path(__file__).resolve().parent.parent
BRAND = ROOT / "assets" / "marque"
RESOURCES = ROOT / "core" / "app" / "resources"
UI = ROOT / "core" / "ui" / "marque"
INSTALLER = ROOT / "scripts" / "installer"
FONT = ROOT / "core" / "ui" / "fonts" / "InstrumentSans-SemiBold.ttf"

INK = "#1B2333"
PAPER = "#F7F5F0"
TRACKING_EM = -0.03
SIZES = (16, 20, 24, 32, 40, 48, 64, 256)


def source_for(size: int) -> Path:
    if size <= 20:
        return BRAND / "proof-icone-16.svg"
    if size <= 32:
        return BRAND / "proof-icone-32.svg"
    return BRAND / "proof-icone.svg"


def render(svg: Path | str, width: int, height: int) -> bytes:
    text = svg.read_text(encoding="utf-8") if isinstance(svg, Path) else svg
    return bytes(resvg_py.svg_to_bytes(svg_string=text, width=width, height=height))


def write_ico(path: Path) -> None:
    # An ICO of PNG entries, one per size, each its own drawing: Pillow would
    # resample one picture for all of them.
    images = [(size, render(source_for(size), size, size)) for size in SIZES]
    header = struct.pack("<HHH", 0, 1, len(images))
    directory = b""
    offset = len(header) + 16 * len(images)
    data = b""
    for size, png in images:
        side = 0 if size >= 256 else size
        directory += struct.pack("<BBBBHHII", side, side, 0, 0, 1, 32, len(png), offset)
        offset += len(png)
        data += png
    path.write_bytes(header + directory + data)


def word_svg() -> str:
    font = TTFont(FONT)
    glyphs = font.getGlyphSet()
    cmap = font.getBestCmap()
    units = font["head"].unitsPerEm
    tracking = TRACKING_EM * units

    paths = []
    x = 0.0
    bounds = BoundsPen(glyphs)
    for index, char in enumerate("proof"):
        name = cmap[ord(char)]
        pen = SVGPathPen(glyphs)
        # Font units grow upwards, SVG units downwards.
        glyphs[name].draw(TransformPen(pen, (1, 0, 0, -1, x, 0)))
        glyphs[name].draw(TransformPen(bounds, (1, 0, 0, -1, x, 0)))
        paths.append(pen.getCommands())
        x += glyphs[name].width + (tracking if index < 4 else 0)

    left, top, right, bottom = bounds.bounds
    width, height = right - left, bottom - top
    view = f"{left:.0f} {top:.0f} {width:.0f} {height:.0f}"
    joined = " ".join(paths)
    return (
        f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="{view}" width="{width / units * 104:.1f}" '
        f'height="{height / units * 104:.1f}" role="img" aria-label="proof">\n'
        "  <!-- Logo secondaire de Proof Studio : « proof », Instrument Sans SemiBold, approche -0,03 em, "
        "en contours. Tiré par scripts/marque.py. -->\n"
        f'  <path fill="{INK}" d="{joined}"/>\n'
        "</svg>\n"
    )


def word_png(svg: str, height: int) -> Image.Image:
    # The viewBox gives the ratio; the height the pixels.
    view = [float(v) for v in svg.split('viewBox="', 1)[1].split('"', 1)[0].split()]
    width = round(height * view[2] / view[3])
    return Image.open(BytesIO(render(svg, width, height))).convert("RGBA")


def on_paper(size: tuple[int, int], picture: Image.Image, at: tuple[int, int]) -> Image.Image:
    sheet = Image.new("RGBA", size, PAPER)
    sheet.alpha_composite(picture, at)
    return sheet.convert("RGB")


def main() -> int:
    RESOURCES.mkdir(parents=True, exist_ok=True)
    write_ico(RESOURCES / "proof.ico")
    UI.mkdir(parents=True, exist_ok=True)
    (UI / "proof-icone-256.png").write_bytes(render(source_for(256), 256, 256))

    svg = word_svg()
    (BRAND / "proof-mot.svg").write_text(svg, encoding="utf-8", newline="\n")
    word_png(svg, 96).save(UI / "proof-mot.png")

    # The installer's welcome page: 164 x 314 at 100 %, drawn at 200 % for
    # sharp screens (Inno Setup scales it down), the word low on the paper.
    word = word_png(svg, 68)
    welcome = (328, 628)
    on_paper(welcome, word, ((welcome[0] - word.width) // 2, welcome[1] - word.height - 96)).save(
        INSTALLER / "proof-accueil.bmp"
    )
    # Its small image, top right of the other pages: 55 x 55 at 100 %.
    icon = Image.open(BytesIO(render(source_for(256), 110, 110))).convert("RGBA")
    on_paper((110, 110), icon, (0, 0)).save(INSTALLER / "proof-petit.bmp")

    for path in (
        RESOURCES / "proof.ico",
        UI / "proof-icone-256.png",
        UI / "proof-mot.png",
        BRAND / "proof-mot.svg",
        INSTALLER / "proof-accueil.bmp",
        INSTALLER / "proof-petit.bmp",
    ):
        print(f"{path.relative_to(ROOT)}: {path.stat().st_size} octets")
    return 0


if __name__ == "__main__":
    sys.exit(main())
