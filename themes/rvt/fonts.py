# SPDX-License-Identifier: GPL-3.0-only
"""A theme's fonts: the checks a TrueType or CFF-based OpenType file passes
before it goes into the .rvt, and the characters of Apple's languages it
covers. The iPod opens the file with the firmware's FreeType 2.2.1, which
reads glyf and CFF outlines; characters the font lacks draw in Helvetica."""

import re
import struct
from collections import Counter

from rvt import rvtfile
from rvt.errors import fail

TRUETYPE = (b"\x00\x01\x00\x00", b"true")
CFF = b"OTTO"
REFUSED = {
    b"ttcf": "a font collection; ship one font per file",
    b"wOFF": "WOFF; ship the TrueType or OpenType file",
    b"wOF2": "WOFF2; ship the TrueType or OpenType file",
}
REQUIRED = ("cmap", "head", "hhea", "hmtx", "maxp", "name")
# Bitmap glyphs, which FreeType prefers over the outlines at their sizes.
BITMAPS = ("EBDT", "EBLC", "bdat", "bloc")
HEAD_MAGIC = 0x5F0F3CF5
# Glyph indices from the font's count up reach Helvetica's glyphs for the
# characters it lacks, and the Scripts extension's start at 0x6000.
GLYPHS_MAX = 16384
# The units per em the OpenType specification allows.
UNITS = range(16, 16385)
# The ids of the fonts that ship with the appearance extension.
BUNDLED = tuple(re.findall(r"\bFONT\((\w+)\)", rvtfile.HEADER_FILE.read_text()))


def _span(first: int, last: int, *missing: int) -> tuple[int, ...]:
    return tuple(c for c in range(first, last + 1) if c not in missing)


# The characters of Apple's languages outside Chinese, Japanese and Korean,
# by script, in report order. Basic Latin draws nearly every menu.
BASIC_LATIN = "Basic Latin"
REPERTOIRE = {
    BASIC_LATIN: _span(0x20, 0x7E),
    "Latin-1": _span(0xA0, 0xFF, 0xAD),
    "Latin Extended-A": _span(0x100, 0x17F),
    "Greek": _span(0x386, 0x3CE, 0x387, 0x38B, 0x38D, 0x3A2),
    "Cyrillic": _span(0x400, 0x45F),
    "Punctuation": (
        *_span(0x2013, 0x2014),
        *_span(0x2018, 0x201E, 0x201B),
        *(0x2022, 0x2026, 0x20AC, 0x2122),
    ),
}


def _tables(data: bytes, where: str) -> dict[str, bytes]:
    tag = data[:4]
    if tag in REFUSED:
        fail(where, f"is {REFUSED[tag]}")
    if tag not in (*TRUETYPE, CFF) or len(data) < 12:
        fail(where, "is not a TrueType or OpenType font")
    (count,) = struct.unpack_from(">H", data, 4)
    if len(data) < 12 + 16 * count:
        fail(where, "has a truncated table directory")
    tables = {}
    for index in range(count):
        name, _, offset, length = struct.unpack_from(">4sIII", data, 12 + 16 * index)
        if offset + length > len(data):
            fail(where, f"table {name.decode('latin-1')!r} runs past the end")
        tables[name.decode("latin-1")] = data[offset : offset + length]
    return tables


def _cmap_4(table: bytes, at: int) -> set[int]:
    (segments,) = struct.unpack_from(">H", table, at + 6)
    segments //= 2
    ends = at + 14
    starts = ends + 2 * segments + 2
    deltas = starts + 2 * segments
    ranges = deltas + 2 * segments
    covered = set()
    for i in range(segments):
        (end,) = struct.unpack_from(">H", table, ends + 2 * i)
        (start,) = struct.unpack_from(">H", table, starts + 2 * i)
        (delta,) = struct.unpack_from(">h", table, deltas + 2 * i)
        (offset,) = struct.unpack_from(">H", table, ranges + 2 * i)
        if start > end:
            raise ValueError(f"has a cmap segment {start:#x} to {end:#x}")
        for c in range(start, end + 1):
            if c == 0xFFFF:
                continue
            if offset:
                at_glyph = ranges + 2 * i + offset + 2 * (c - start)
                (glyph,) = struct.unpack_from(">H", table, at_glyph)
                glyph = (glyph + delta) & 0xFFFF if glyph else 0
            else:
                glyph = (c + delta) & 0xFFFF
            if glyph:
                covered.add(c)
    return covered


def _cmap_12(table: bytes, at: int) -> set[int]:
    (groups,) = struct.unpack_from(">I", table, at + 12)
    covered = set()
    last = -1
    for i in range(groups):
        start, end, glyph = struct.unpack_from(">III", table, at + 16 + 12 * i)
        if start <= last or start > end or end > 0x10FFFF:
            raise ValueError(f"has a cmap group {start:#x} to {end:#x}")
        last = end
        covered.update(c for c in range(start, end + 1) if glyph + c - start)
    return covered


def _characters(cmap: bytes, where: str) -> set[int]:
    """The characters a Unicode subtable maps to a glyph, the subtable as
    FreeType picks it: format 12 first, then format 4."""
    found = {}
    try:
        (count,) = struct.unpack_from(">H", cmap, 2)
        for index in range(count):
            platform, encoding, offset = struct.unpack_from(">HHI", cmap, 4 + 8 * index)
            unicode = platform == 0 or (platform == 3 and encoding in (1, 10))
            if unicode and offset + 2 <= len(cmap):
                (format_,) = struct.unpack_from(">H", cmap, offset)
                found.setdefault(format_, offset)
        if 12 in found:
            return _cmap_12(cmap, found[12])
        if 4 in found:
            return _cmap_4(cmap, found[4])
    except struct.error:
        fail(where, "has a truncated cmap subtable")
    except ValueError as error:
        fail(where, str(error))
    fail(where, "has no Unicode cmap subtable of format 4 or 12")


def _family(name: bytes) -> str | None:
    """The typographic family, else the family, from the Windows English
    records."""
    try:
        _, count, strings = struct.unpack_from(">HHH", name)
        records = {}
        for index in range(count):
            platform, encoding, language, name_id, length, offset = struct.unpack_from(
                ">HHHHHH", name, 6 + 12 * index
            )
            if platform == 3 and encoding in (0, 1) and language == 0x409:
                raw = name[strings + offset : strings + offset + length]
                records[name_id] = raw.decode("utf-16-be")
    except (struct.error, UnicodeDecodeError):
        return None
    return records.get(16) or records.get(1)


def _fixed_width(tables: dict[str, bytes], glyphs: int) -> tuple[int, int] | None:
    """For a fixed-width TrueType font the advance FreeType 2.2.1 gives every glyph,
    hhea's widest, and the one most glyphs have; None for other fonts."""
    try:
        fixed = struct.unpack_from(">I", tables.get("post", bytes(16)), 12)[0]
        if not fixed or "glyf" not in tables:
            return None
        (widest,) = struct.unpack_from(">H", tables["hhea"], 10)
        (count,) = struct.unpack_from(">H", tables["hhea"], 34)
        advances = Counter(
            struct.unpack_from(">H", tables["hmtx"], 4 * min(i, count - 1))[0]
            for i in range(glyphs)
        )
    except struct.error:
        return None
    return (widest, advances.most_common(1)[0][0]) if advances else None


def check(data: bytes, where: str) -> dict:
    """The font's family, outline kind, the bytes of its hdmx table (device
    widths, which FreeType keeps loaded), its fixed width and the repertoire characters it
    lacks by script; fails for a file the iPod cannot open."""
    if not data:
        fail(where, "is empty")
    if len(data) > rvtfile.FONT_MAX:
        fail(
            where,
            f"has {len(data):,} bytes, more than {rvtfile.FONT_MAX:,}; subset it to "
            "the characters it needs, see Preparing a font in docs/authoring.md",
        )
    tables = _tables(data, where)
    if "CFF2" in tables:
        fail(where, "has CFF2 outlines, which the iPod's FreeType cannot read")
    if any(tag in tables for tag in BITMAPS):
        fail(where, "has embedded bitmaps; drop them, as pyftsubset does")
    missing = [tag for tag in REQUIRED if tag not in tables]
    outlines = "cff" if "CFF " in tables else "glyf" if "glyf" in tables else None
    if outlines == "glyf" and "loca" not in tables:
        missing.append("loca")
    if outlines is None:
        missing.append("glyf or CFF")
    if missing:
        fail(where, f"lacks the tables {', '.join(missing)}")
    head = tables["head"]
    if len(head) < 54 or struct.unpack_from(">I", head, 12)[0] != HEAD_MAGIC:
        fail(where, "has a damaged head table")
    (units,) = struct.unpack_from(">H", head, 18)
    if units not in UNITS:
        fail(where, f"has {units:,} units per em; expected {UNITS[0]} to {UNITS[-1]:,}")
    if len(tables["maxp"]) < 6:
        fail(where, "has a damaged maxp table")
    (glyphs,) = struct.unpack_from(">H", tables["maxp"], 4)
    if glyphs > GLYPHS_MAX:
        fail(where, f"has {glyphs:,} glyphs; subset it to at most {GLYPHS_MAX:,}")
    covered = _characters(tables["cmap"], where)
    return {
        "family": _family(tables["name"]),
        "outlines": outlines,
        "variable": "fvar" in tables,
        "bytes": len(data),
        "hdmx": len(tables.get("hdmx", b"")),
        "fixed_width": _fixed_width(tables, glyphs),
        "missing": {
            script: len([c for c in characters if c not in covered])
            for script, characters in REPERTOIRE.items()
            if any(c not in covered for c in characters)
        },
    }
