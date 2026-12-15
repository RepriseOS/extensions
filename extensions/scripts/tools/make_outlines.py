#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Write a script's glyph outlines from a TrueType font into glyphs/<script>.outlines.

Layout, little-endian: b"SOL1", u16 units per em, u16 glyph count, u16
character count, then character count {u16 codepoint, u16 glyph} sorted by
codepoint, then glyph count + 1 u16 offsets into the glyph data, then the
glyph data. A glyph is a u16 advance in font units and a u8 contour count.
A count of 0xff is a composite: a u8 component count, then per component a
u8 glyph and its x and y offsets, rounded to whole pixels once scaled.
Otherwise the u8 last point of each contour follows, then a bit per point,
low bit first, set for a point on the curve, then each point's x and y as
the difference from the previous point (the first from 0, 0). A number is
zigzag coded, one byte below 0x80, else two: 0x80 | value >> 8, value & 0xff.
"""

import argparse
import struct
from pathlib import Path

from fontTools.ttLib import TTFont

# The characters of each script of script_table.c.
REPERTOIRES = {
    "hebr": {*range(0x0591, 0x05C8), *range(0x05D0, 0x05EB), *range(0x05F0, 0x05F5)},
}

COMPOSITE = 0xFF
ROUND_XY_TO_GRID = 0x4


def number(value):
    zigzag = value * 2 if value >= 0 else -value * 2 - 1
    if zigzag < 0x80:
        return bytes([zigzag])
    if zigzag >= 0x8000:
        raise ValueError(f"offset {value} out of range")
    return bytes([0x80 | zigzag >> 8, zigzag & 0xFF])


def encode_simple(glyph, glyf):
    coordinates, ends, flags = glyph.getCoordinates(glyf)
    if len(coordinates) > 0xFF or len(ends) >= COMPOSITE:
        raise ValueError("glyph too large")
    out = bytearray([len(ends)])
    out.extend(ends)
    on = bytearray((len(coordinates) + 7) // 8)
    for i, flag in enumerate(flags):
        if flag & 1:
            on[i // 8] |= 1 << (i % 8)
    out.extend(on)
    x = y = 0
    for px, py in coordinates:
        out.extend(number(px - x) + number(py - y))
        x, y = px, py
    return out


def make_outlines(font_path, repertoire):
    font = TTFont(font_path)
    if font["head"].flags & 0x8 or not font["head"].flags & 0x2:
        raise ValueError(
            "Scripts scales fractional sizes from a left side bearing origin"
        )
    cmap = font.getBestCmap()
    if not repertoire <= set(cmap):
        raise ValueError("The font must cover the script's repertoire")
    glyf, hmtx = font["glyf"], font["hmtx"]

    names = sorted({cmap[cp] for cp in repertoire})
    for name in list(names):
        glyph = glyf[name]
        if glyph.isComposite():
            names.extend(
                c.glyphName for c in glyph.components if c.glyphName not in names
            )
    if len(names) > 0xFF:
        raise ValueError("too many glyphs")
    ids = {name: i for i, name in enumerate(names)}

    data, offsets = bytearray(), []
    for name in names:
        glyph = glyf[name]
        if glyph.isComposite() and any(
            glyf[c.glyphName].isComposite() for c in glyph.components
        ):
            raise ValueError(f"{name}: nested component")
        # Match the expanded outline buffer in outlines.h.
        points, ends, _ = glyph.getCoordinates(glyf)
        if len(points) > 64 or len(ends) > 8:
            raise ValueError(f"{name}: exceeds outline buffer")
        offsets.append(len(data))
        data.extend(struct.pack("<H", hmtx[name][0]))
        if glyph.isComposite():
            data.extend((COMPOSITE, len(glyph.components)))
            for c in glyph.components:
                if hasattr(c, "transform") or not c.flags & ROUND_XY_TO_GRID:
                    raise ValueError(f"{name}: unsupported component")
                data.append(ids[c.glyphName])
                data.extend(number(c.x) + number(c.y))
        else:
            data.extend(encode_simple(glyph, glyf))
    offsets.append(len(data))
    if len(data) > 0xFFFF:
        raise ValueError("glyph data too large")

    characters = sorted(repertoire)
    out = bytearray(b"SOL1")
    out.extend(
        struct.pack("<HHH", font["head"].unitsPerEm, len(names), len(characters))
    )
    for cp in characters:
        out.extend(struct.pack("<HH", cp, ids[cmap[cp]]))
    for offset in offsets:
        out.extend(struct.pack("<H", offset))
    out.extend(data)
    return bytes(out)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("font", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--script", choices=sorted(REPERTOIRES), default="hebr")
    args = parser.parse_args()
    args.output.write_bytes(make_outlines(args.font, REPERTOIRES[args.script]))
