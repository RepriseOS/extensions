#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Run the Album Glow tests: python3 tests/run.py SDK. They use nothing of the SDK."""

import subprocess
import tempfile
from pathlib import Path

root = Path(__file__).resolve().parent
with tempfile.TemporaryDirectory(prefix="album-glow-tests-") as name:
    executable = Path(name) / "contracts"
    subprocess.run(
        [
            "cc",
            "-std=c11",
            "-Wall",
            "-Wextra",
            "-Werror",
            "-Wno-attributes",
            "-Wno-unknown-attributes",
            "-g",
            "-fsanitize=address,undefined",
            "-fno-sanitize-recover=undefined",
            f"-I{root.parent}",
            str(root / "contracts.c"),
            str(root.parent / "glow.c"),
            str(root.parent.parent / "shared/cover_color.c"),
            "-lm",
            "-o",
            str(executable),
        ],
        check=True,
    )
    subprocess.run([str(executable)], check=True)
print("Album Glow contracts passed")
