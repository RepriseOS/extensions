#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Run the WAV/AIFF conversion and framing tests with make check."""

import os
import subprocess
import sys
import tempfile
from pathlib import Path

ext = Path(__file__).resolve().parents[1]
with tempfile.TemporaryDirectory(prefix="wav-tests-") as work:
    exe = Path(work) / "test_wav"
    subprocess.run(
        [
            os.environ.get("CC", "cc"),
            "-std=c11",
            "-O2",
            "-Wall",
            "-Wextra",
            "-Werror",
            "-Wno-int-to-pointer-cast",
            "-Wno-pointer-to-int-cast",
            "-fsanitize=address,undefined",
            f"-I{sys.argv[1]}",
            f"-I{ext.parent / 'codec'}",
            f"-I{ext}",
            ext / "tests/test_wav.c",
            ext / "wav.c",
            "-o",
            exe,
        ],
        check=True,
    )
    subprocess.run([exe], check=True)
