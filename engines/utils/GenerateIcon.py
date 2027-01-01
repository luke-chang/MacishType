#!/usr/bin/env python3
"""Generate an icon for an engine as a standalone symbolic SVG.

Usage:
    GenerateIcon.py [--font <file>] <glyph> <output.svg>

    glyph        one CJK character or up to two Latin letters or digits
                 (e.g. "例", "MT")
    output.svg   destination path; name it *-symbolic.svg so that hosts
                 recolor it to its surroundings
    --font       font file to draw with, for systems without fontconfig

The icon is a 16pt rounded rectangle (corner radius 3.5) with the glyph
knocked out to transparency. The glyph decides the font and its size relative
to the canvas:

    CJK character          Noto Sans CJK TC Medium, 0.73
    one letter or digit    Inter Medium, 0.73
    two                    Inter SemiBold, 0.53, 0.05 em apart

Only the font the glyph needs has to be installed. The glyph outline is baked
into the SVG as path geometry, so the icon renders identically regardless of
the fonts installed where it is displayed. The outline's ink box is centered
exactly; text-based SVGs sit visibly low under librsvg's baseline handling.

The whole icon is a single even-odd path — rectangle and glyph contours
together — so the knockout is a real hole in the geometry. Symbolic
recoloring (GTK/GNOME) works by overriding every fill in the document, which
destroys luminance masks; geometry survives it.

The output also follows KDE's recoloring convention (a stylesheet with
id="current-color-scheme" that KIconLoader rewrites, applied through
class="ColorScheme-Text" and fill="currentColor"). GNOME's fill override
outranks all of it, so one file serves both desktops; anything that
recolors through neither sees the stylesheet's near-black default.

Requires: fontTools, and the font above either installed (found through
fontconfig's fc-list) or passed with --font.
"""

import argparse
import shutil
import subprocess
import sys
import unicodedata
from typing import NamedTuple

try:
    from fontTools.pens.boundsPen import BoundsPen
    from fontTools.pens.svgPathPen import SVGPathPen
    from fontTools.pens.transformPen import TransformPen
    from fontTools.ttLib import TTFont, TTLibError
except ImportError:
    print("error: fontTools is required (Debian/Ubuntu: python3-fonttools, "
          "Fedora: python3-fonttools, pip: fonttools)", file=sys.stderr)
    sys.exit(1)

CANVAS = 16
CORNER_RADIUS = 3.5


class Style(NamedTuple):
    family: str
    weight: str
    scale: float     # font size relative to the canvas
    tracking: float  # space between two glyphs, in em
    packages: str


CJK_PACKAGES = ("Debian/Ubuntu: fonts-noto-cjk-extra, "
                "Fedora: google-noto-sans-cjk-fonts")
INTER_PACKAGES = "Debian/Ubuntu: fonts-inter, Fedora: rsms-inter-fonts"

CJK = Style("Noto Sans CJK TC", "Medium", 0.73, 0, CJK_PACKAGES)
LETTER = Style("Inter", "Medium", 0.73, 0, INTER_PACKAGES)
PAIR = Style("Inter", "SemiBold", 0.53, 0.05, INTER_PACKAGES)


def fail(message):
    print(f"error: {message}", file=sys.stderr)
    sys.exit(1)


def style_for(text):
    wide = [unicodedata.east_asian_width(character) in "WF"
            for character in text]
    if len(text) == 1:
        return CJK if wide[0] else LETTER
    if len(text) == 2 and not any(wide):
        return PAIR
    fail("glyph must be one CJK character or up to two Latin letters or "
         "digits (e.g. 例, MT)")


def find_font(style):
    if shutil.which("fc-list"):
        # fc-list, unlike fc-match, never substitutes another family or
        # weight.
        result = subprocess.run(
            ["fc-list", "-f", "%{file}\t%{index}\n",
             f"{style.family}:{style.weight.lower()}:slant=0:variable=false"],
            capture_output=True, text=True, check=True)
        for line in sorted(result.stdout.splitlines()):
            file, index = line.split("\t")
            # The high bits mark a named instance of a variable font.
            if int(index) < 0x10000:
                return file, int(index)
    fail(f"{style.family} {style.weight} not found; install it "
         f"({style.packages}) or pass its file with --font")


def open_font(file, index):
    try:
        font = TTFont(file, fontNumber=index, lazy=True)
    except (OSError, TTLibError) as error:
        fail(f"cannot read {file} as a single font: {error}")
    # fontTools would read its glyphs at the default weight, and their
    # overlapping contours would turn into holes under the even-odd fill.
    if "fvar" in font:
        fail(f"{file} is a variable font; a static one is required")
    return font


def main():
    parser = argparse.ArgumentParser(
        description=__doc__.partition("\n")[0],
        epilog="See the top of this file for the fonts each glyph needs.")
    parser.add_argument("--font", metavar="FILE",
                        help="static font file to draw with")
    parser.add_argument("glyph", help="one CJK character or up to two Latin "
                                      "letters or digits")
    parser.add_argument("output", metavar="output.svg",
                        help="destination path, named *-symbolic.svg")
    arguments = parser.parse_args()

    style = style_for(arguments.glyph)
    font_size = CANVAS * style.scale
    font_file, font_index = (
        (arguments.font, -1) if arguments.font else find_font(style))
    font = open_font(font_file, font_index)
    units_per_em = font["head"].unitsPerEm
    cmap = font.getBestCmap()
    glyph_set = font.getGlyphSet()
    tracking = style.tracking * units_per_em

    # Measure the ink bounds first: glyphs laid out along the advance axis
    # in font units.
    bounds_pen = BoundsPen(glyph_set)
    placed_glyphs = []
    advance = 0
    for character in arguments.glyph:
        glyph_name = cmap.get(ord(character))
        if glyph_name is None:
            fail(f"{font_file} has no glyph for U+{ord(character):04X}")
        if placed_glyphs:
            advance += tracking
        placed_glyphs.append((glyph_set[glyph_name], advance))
        glyph_set[glyph_name].draw(
            TransformPen(bounds_pen, (1, 0, 0, 1, advance, 0)))
        advance += glyph_set[glyph_name].width
    if bounds_pen.bounds is None:
        fail("glyph has an empty outline")
    ink_y_center = (bounds_pen.bounds[1] + bounds_pen.bounds[3]) / 2

    # Bake the full font-to-canvas transform into the glyph coordinates:
    # advance-centered horizontally (as macOS does), ink-centered
    # vertically, y axis flipped.
    scale = font_size / units_per_em
    translate_x = CANVAS / 2 - advance * scale / 2
    translate_y = CANVAS / 2 + ink_y_center * scale
    svg_pen = SVGPathPen(glyph_set, ntos=lambda value: f"{value:.3f}")
    for glyph, offset in placed_glyphs:
        transform = (scale, 0, 0, -scale,
                     translate_x + offset * scale, translate_y)
        glyph.draw(TransformPen(svg_pen, transform))

    inset = CANVAS - CORNER_RADIUS
    rounded_rect = (
        f"M {CORNER_RADIUS} 0 H {inset} "
        f"A {CORNER_RADIUS} {CORNER_RADIUS} 0 0 1 {CANVAS} {CORNER_RADIUS} "
        f"V {inset} "
        f"A {CORNER_RADIUS} {CORNER_RADIUS} 0 0 1 {inset} {CANVAS} "
        f"H {CORNER_RADIUS} "
        f"A {CORNER_RADIUS} {CORNER_RADIUS} 0 0 1 0 {inset} "
        f"V {CORNER_RADIUS} "
        f"A {CORNER_RADIUS} {CORNER_RADIUS} 0 0 1 {CORNER_RADIUS} 0 Z")

    svg = f"""<svg xmlns="http://www.w3.org/2000/svg" width="{CANVAS}" height="{CANVAS}" viewBox="0 0 {CANVAS} {CANVAS}">
  <defs>
    <style type="text/css" id="current-color-scheme">.ColorScheme-Text{{color:#232629;}}</style>
  </defs>
  <path class="ColorScheme-Text" fill="currentColor" fill-rule="evenodd"
        d="{rounded_rect} {svg_pen.getCommands()}"/>
</svg>
"""
    with open(arguments.output, "w", encoding="utf-8", newline="\n") as output:
        output.write(svg)
    print(f"wrote {arguments.output} ({font_file})", file=sys.stderr)


if __name__ == "__main__":
    main()
