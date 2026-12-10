#!/usr/bin/env python3
"""Pack generated Hebrew glyph include files into the runtime asset format."""
import re
import struct
import sys
from pathlib import Path

GLYPH_COUNT = 87


def arrays(path, prefix):
    text = Path(path).read_text(encoding="ascii")
    record_name, pixel_name = prefix + "glyphs", prefix + "glyph_pixels"
    records_text = re.search(rf"static const struct glyph {record_name}\[\] = \{{(.*?)\n\}};", text, re.S).group(1)
    records = [tuple(int(v.strip(), 0) for v in row.split(",")) for row in re.findall(r"\{([^}]+)\}", records_text)]
    pixels_text = re.search(rf"static const uint8_t {pixel_name}\[\] = \{{(.*?)\n\}};", text, re.S).group(1)
    pixels = bytes(int(v) for v in re.findall(r"\d+", pixels_text))
    if len(records) != GLYPH_COUNT or any(value > 15 for value in pixels):
        raise ValueError("unexpected glyph count or non-4-bit coverage")
    return records, pixels


def pack_face(records, pixels):
    packed = bytearray((len(pixels) + 1) // 2)
    for i, value in enumerate(pixels):
        packed[i // 2] |= value << (4 if i & 1 else 0)
    out = bytearray(struct.pack("<H2xI", len(records), len(pixels)))
    for cp, left, top, width, height, advance, offset in records:
        out.extend(struct.pack("<HbbBBB x H", cp, left, top, width, height, advance, offset))
    out.extend(packed)
    return out


def pack_asset(regular, regular_pixels, bold, bold_pixels):
    out = bytearray(b"HGL2")
    out.extend(pack_face(regular, regular_pixels))
    if len(out) % 2:
        out.append(0)
    out.extend(pack_face(bold, bold_pixels))
    return bytes(out)


if __name__ == "__main__":
    regular, regular_pixels = arrays(sys.argv[1], "")
    bold, bold_pixels = arrays(sys.argv[2], "bold_")
    output = Path(sys.argv[3])
    output.parent.mkdir(parents=True, exist_ok=True)
    output.write_bytes(pack_asset(regular, regular_pixels, bold, bold_pixels))
