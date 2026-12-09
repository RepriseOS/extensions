#!/usr/bin/env python3
"""Check packed HGL2 coverage against every source glyph sample."""
import struct
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "scripts"))
from pack_glyphs import arrays, pack_asset

root = Path(__file__).resolve().parents[1]
regular, regular_pixels = arrays(root / "hebrew_glyphs.inc", "")
bold, bold_pixels = arrays(root / "hebrew_bold_glyphs.inc", "bold_")
packed = pack_asset(regular, regular_pixels, bold, bold_pixels)
assert packed[:4] == b"HGL2"
offset = 4
for expected_records, expected_pixels in ((regular, regular_pixels), (bold, bold_pixels)):
    count, pixel_count = struct.unpack_from("<H2xI", packed, offset)
    offset += 8
    assert count == 87 == len(expected_records)
    records = []
    for _ in range(count):
        cp, left, top, width, height, advance, pixels = struct.unpack_from("<HbbBBB x H", packed, offset)
        records.append((cp, left, top, width, height, advance, pixels))
        offset += 10
    assert records == expected_records
    packed_bytes = packed[offset:offset + (pixel_count + 1) // 2]
    decoded = bytes((packed_bytes[i // 2] >> (4 if i & 1 else 0)) & 0x0f for i in range(pixel_count))
    assert decoded == expected_pixels
    offset += len(packed_bytes)
    if expected_records is regular and offset & 1:
        assert packed[offset] == 0
        offset += 1
assert offset == len(packed)
