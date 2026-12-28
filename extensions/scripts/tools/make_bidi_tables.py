#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Write bidi_tables.inc from SheenBidi's generated lookup tables.

Run it from the extension's folder: python3 tools/make_bidi_tables.py
bidi_lookup.h reads the result. tests/test_bidi_tables.c compares both for every
codepoint. The values are the ones in SheenBidi's BidiTypeLookup.c and
PairingLookup.c, in blocks of eight that share equal content.
"""

from __future__ import annotations

import re
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SOURCE = ROOT / "vendor" / "SheenBidi" / "Source"
TYPES = {
    name: int(value, 0)
    for name, value in re.findall(
        r"SBBidiType(\w+)\s*=\s*(0x[0-9A-Fa-f]+)",
        (ROOT / "vendor/SheenBidi/Headers/SheenBidi/SBBidiType.h").read_text(),
    )
}
TYPE_LIMIT = 0x20000
PAIR_LIMIT = 0x10000


def table(text: str, name: str, names: dict[str, int] | None = None) -> list[int]:
    body = re.search(rf"\b{name}\[\d+\] = \{{(.*?)\}};", text, re.S).group(1)
    body = re.sub(r"/\*.*?\*/", "", body, flags=re.S)
    tokens = [token.strip() for token in body.split(",") if token.strip()]
    return [names[t] if names and t in names else int(t, 0) for t in tokens]


def types() -> list[int]:
    text = (SOURCE / "BidiTypeLookup.c").read_text()
    data = table(text, "PrimaryBidiTypeData", TYPES)
    main = table(text, "MainBidiTypeIndexes")
    branch = table(text, "BranchBidiTypeIndexes")
    return [
        data[main[branch[cp // 1024] + cp % 1024 // 16] + cp % 16]
        for cp in range(TYPE_LIMIT)
    ]


def pairs() -> tuple[list[int], list[int]]:
    text = (SOURCE / "PairingLookup.c").read_text()
    data, indexes = table(text, "PairData"), table(text, "PairIndexes")
    last = int(re.search(r"codepoint <= (0x[0-9A-Fa-f]+)", text).group(1), 0)
    size = int(re.search(r"codepoint / (0x[0-9A-Fa-f]+)", text).group(1), 0)
    values = [
        data[indexes[cp // size] + cp % size] if cp <= last else 0
        for cp in range(PAIR_LIMIT)
    ]
    return values, table(text, "PairDifferences")


def blocks(values: list[int], shift: int) -> tuple[list[int], list[int]]:
    """The index of each block of 1 << shift values, and the different blocks."""
    size, found, indexes = 1 << shift, {}, []
    for at in range(0, len(values), size):
        block = tuple(values[at : at + size])
        indexes.append(found.setdefault(block, len(found)))
    assert len(found) <= 256
    return indexes, [value for block in found for value in block]


def write(out: list[str], name: str, values: list[int], kind: str = "uint8_t") -> None:
    out.append(f"static const {kind} {name}[{len(values)}] = {{")
    line = "   "
    for value in values:
        if len(line) + len(str(value)) + 2 > 100:
            out.append(line)
            line = "   "
        line += f" {value},"
    out += [line, "};"]


def main() -> None:
    out = ["/* Made by tools/make_bidi_tables.py from SheenBidi's tables. */"]
    indexes, data = blocks(types(), 3)
    rows, middle = blocks(indexes, 4)
    write(out, "type_rows", rows)
    write(out, "type_blocks", middle)
    write(out, "type_data", data)
    values, differences = pairs()
    indexes, data = blocks(values, 3)
    rows, middle = blocks(indexes, 5)
    write(out, "pair_rows", rows)
    write(out, "pair_blocks", middle)
    write(out, "pair_data", data)
    write(out, "pair_differences", differences, "int16_t")
    (ROOT / "bidi_tables.inc").write_text("\n".join(out) + "\n")


if __name__ == "__main__":
    main()
