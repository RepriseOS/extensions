#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
import subprocess
import sys
import tempfile
from pathlib import Path

tests = Path(__file__).resolve().parent
root = tests.parent
sdk = Path(sys.argv[1]).resolve()
flags = [
    "cc",
    "-std=c11",
    "-O2",
    "-Wall",
    "-Wextra",
    "-Werror",
    "-fno-builtin",
    "-fsanitize=address,undefined",
    "-I",
    root,
    "-I",
    sdk,
]
with tempfile.TemporaryDirectory(prefix="music-recap-") as directory:
    frames = Path(directory) / "frames"
    scan = Path(directory) / "scan"
    subprocess.run(
        [*flags, tests / "test.c", root / "lights.c", "-o", frames], check=True
    )
    subprocess.run([frames], check=True)
    subprocess.run(
        [
            *flags,
            tests / "check.c",
            root / "recap.c",
            root / "scan.c",
            root / "reader.c",
            sdk / "rv_libc.c",
            "-o",
            scan,
        ],
        check=True,
    )
    subprocess.run([sys.executable, tests / "test_recap.py", scan], check=True)
