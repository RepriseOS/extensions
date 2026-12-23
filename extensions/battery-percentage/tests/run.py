#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Run battery percentage tests: python3 tests/run.py SDK."""

import subprocess
import sys
import tempfile
from pathlib import Path

root = Path(__file__).resolve().parent
sdk = Path(sys.argv[1]).resolve()
with tempfile.TemporaryDirectory(prefix="battery-percentage-tests-") as name:
    executable = Path(name) / "contracts"
    subprocess.run(
        [
            "cc",
            "-std=c11",
            "-Wall",
            "-Wextra",
            "-Werror",
            "-g",
            f"-I{sdk}",
            "-fsanitize=address,undefined",
            str(root / "contracts.c"),
            "-o",
            str(executable),
        ],
        check=True,
    )
    subprocess.run([str(executable)], check=True)
print("Battery Percentage contracts passed")
