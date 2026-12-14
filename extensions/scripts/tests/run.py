#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Run the host tests of Scripts: bidirectional order, glyph pack decoding and
the scaled glyph rasterizer."""

import os
import subprocess
import sys
import tempfile
from pathlib import Path

root = Path(__file__).resolve().parents[1]
subprocess.run([sys.executable, str(root / "tests" / "glyph_pack.py")], check=True)
sdk = Path(sys.argv[1]).resolve()
vendor = root / "vendor" / "SheenBidi"
cc = [
    os.environ.get("HOST_CC", "cc"),
    "-std=c11",
    "-g",
    "-fsanitize=address,undefined",
    "-I",
    str(root),
    "-I",
    str(sdk),
]
tests = {
    "test_bidi": [
        "-DSB_CONFIG_UNITY",
        "-I",
        str(vendor / "Headers"),
        str(vendor / "Source" / "SheenBidi.c"),
        str(root / "bidi.c"),
        str(root / "script_table.c"),
    ],
    "test_glyph_pack": [str(root / "script_table.c")],
    "test_font_glyphs": [str(root / "script_table.c")],
}
with tempfile.TemporaryDirectory() as work:
    for name, sources in tests.items():
        executable = Path(work) / name
        subprocess.run(
            cc + sources + [str(root / "tests" / f"{name}.c"), "-o", str(executable)],
            check=True,
        )
        subprocess.run([str(executable)], check=True)
