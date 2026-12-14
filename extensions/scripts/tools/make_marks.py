#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Write marks.inc: the combining marks (Mn, Mc, Me) of Python's Unicode
database as ranges, each first << 8 | count - 1."""

import sys
import unicodedata
from pathlib import Path

MARKS = {"Mn", "Mc", "Me"}


def ranges():
    out = []
    for cp in range(0x110000):
        if unicodedata.category(chr(cp)) not in MARKS:
            continue
        if out and out[-1][1] == cp - 1 and cp - out[-1][0] < 256:
            out[-1][1] = cp
        else:
            out.append([cp, cp])
    return out


def main(path):
    lines = [f"/* Unicode {unicodedata.unidata_version} combining marks, tools/make_marks.py. */"]
    words = [f"0x{first << 8 | last - first:08x}," for first, last in ranges()]
    for i in range(0, len(words), 6):
        lines.append(" ".join(words[i : i + 6]))
    Path(path).write_text("\n".join(lines) + "\n", encoding="ascii")


if __name__ == "__main__":
    main(sys.argv[1])
