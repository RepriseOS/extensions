#!/usr/bin/env python3
"""Run host-side tests of RTL conversion, native drawing bounds, and glyph coverage."""

import os
from pathlib import Path
import subprocess
import sys
import tempfile


root = Path(__file__).resolve().parents[1]
subprocess.run([sys.executable, str(root / "tests" / "glyph_pack.py")], check=True)
sdk = Path(sys.argv[1]).resolve()
vendor = root / "vendor" / "SheenBidi"
with tempfile.TemporaryDirectory() as work:
    cc = [
        os.environ.get("HOST_CC", "cc"),
        "-std=c99",
        "-g",
        "-fsanitize=address,undefined",
        "-I",
        str(root),
        "-I",
        str(sdk),
    ]
    executable = Path(work) / "display-test"
    subprocess.run(
        cc + [
            "-DSB_CONFIG_UNITY",
            "-I",
            str(vendor / "Headers"),
            str(vendor / "Source" / "SheenBidi.c"),
            str(root / "hebrew_visual.c"),
            str(root / "tests" / "display.c"),
            "-o",
            str(executable),
        ],
        check=True,
    )
    subprocess.run([str(executable)], check=True)

    executable = Path(work) / "glyph-asset-bounds-test"
    subprocess.run(
        cc + [str(root / "tests" / "glyph_asset_bounds.c"), "-o", str(executable)],
        check=True,
    )
    subprocess.run([str(executable)], check=True)

    executable = Path(work) / "native-glyph-test"
    subprocess.run(
        cc + [str(root / "tests" / "native_glyph_render.c"), "-o", str(executable)],
        check=True,
    )
    subprocess.run([str(executable)], check=True)
