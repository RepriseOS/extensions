#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Run the host tests of Scripts: bidirectional order, its loads, the outlines
asset and the glyphs drawn from it."""

import os
import subprocess
import sys
import tempfile
from pathlib import Path

root = Path(__file__).resolve().parents[1]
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
bidi = [
    "-I",
    str(vendor / "Headers"),
    str(root / "bidi_vendor.c"),
    str(root / "bidi.c"),
    str(root / "rtl.c"),
]
tests = {
    "test_marquee": [],
    "test_emoji": [*bidi, str(root / "script_table.c")],
    "test_bidi": [*bidi, str(root / "script_table.c")],
    "test_bidi_tables": ["-I", str(vendor / "Headers")],
    "test_rtl": bidi,
    "test_wrapped": [*bidi, str(root / "script_table.c")],
    "test_load": [
        str(root / "rtl.c"),
        str(root / "script_table.c"),
        str(root / "tests" / "load_stubs.c"),
    ],
    "test_outlines": [str(root / "script_table.c")],
    "test_font_glyphs": [str(root / "script_table.c")],
}
with tempfile.TemporaryDirectory() as work:
    for name, sources in tests.items():
        executable = Path(work) / name
        subprocess.run(
            cc + sources + [str(root / "tests" / f"{name}.c"), "-o", str(executable)],
            check=True,
        )
        arguments = [str(root / "glyphs")] if name == "test_emoji" else []
        if name in ("test_outlines", "test_font_glyphs"):
            arguments.append(str(root / "glyphs" / "hebr.outlines"))
        subprocess.run([str(executable), *arguments], check=True)
