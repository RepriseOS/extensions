#!/usr/bin/env python3
"""Generate the extension's Hebrew grayscale glyphs from an OFL TrueType font."""

import argparse
from pathlib import Path

from fontTools.ttLib import TTFont
from PIL import ImageFont


HEBREW_REPERTOIRE = {
    *range(0x0591, 0x05C8), *range(0x05D0, 0x05EB), *range(0x05F0, 0x05F5)
}


def make_glyphs(font_path, weight):
    with TTFont(font_path) as font_info:
        available = set(font_info.getBestCmap())
        axes = font_info["fvar"].axes if "fvar" in font_info else []
        if not axes and font_info["OS/2"].usWeightClass != weight:
            raise ValueError(f"Supply a font with weight {weight}")
    if not HEBREW_REPERTOIRE <= available:
        raise ValueError("The font must cover the extension's Hebrew repertoire")
    font = ImageFont.truetype(
        font_path, 18, layout_engine=ImageFont.Layout.BASIC
    )
    if axes:
        font.set_variation_by_axes([
            weight if axis.axisTag == "wght" else axis.defaultValue for axis in axes
        ])
    glyphs, pixels = [], bytearray()
    for cp in sorted(HEBREW_REPERTOIRE):
        char = chr(cp)
        mask, (left, top) = font.getmask2(char, "L", anchor="ls")
        width, height = mask.size
        glyphs.append((cp, left, top, width, height, round(font.getlength(char)), len(pixels)))
        pixels.extend((pixel + 8) // 17 for pixel in mask)

    prefix = "bold_" if weight == 700 else ""
    face = "Noto Sans Hebrew Bold" if weight == 700 else "Noto Sans Hebrew"
    yield f"/* Generated Hebrew glyph coverage from {face} (OFL-1.1). */"
    yield f"static const struct glyph {prefix}glyphs[] = {{"
    for cp, *metrics in glyphs:
        yield "    {" + f"0x{cp:04x}, " + ", ".join(map(str, metrics)) + "},"
    yield "};"
    yield ""
    yield f"static const uint8_t {prefix}glyph_pixels[] = {{"
    for offset in range(0, len(pixels), 32):
        yield "    " + ", ".join(map(str, pixels[offset:offset + 32])) + ","
    yield "};"


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("font", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--weight", type=int, choices=(400, 700), default=400)
    args = parser.parse_args()
    args.output.write_text("\n".join(make_glyphs(args.font, args.weight)) + "\n", encoding="ascii")
