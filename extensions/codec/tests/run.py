#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Run codec startup, block and FIR tests: python3 tests/run.py SDK."""

import os
import shutil
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

root = Path(__file__).resolve().parent
ext = root.parent
sdk = Path(sys.argv[1]).resolve()
cc = os.environ.get("CC", "cc")
x17 = os.environ.get("X17") or shutil.which("x17")


def run(*args):
    subprocess.run(args, check=True)


def check_pcm(name, got_path, ref_path):
    got = got_path.read_bytes()
    ref = ref_path.read_bytes()
    assert len(got) == len(ref), (name, len(got), len(ref))
    g = struct.unpack(f"<{len(got) // 2}h", got)
    r = struct.unpack(f"<{len(ref) // 2}h", ref)
    diff = max((abs(a - b) for a, b in zip(g, r, strict=True)), default=0)
    assert diff <= 1, (name, diff)


with tempfile.TemporaryDirectory(prefix="codec-tests-") as name:
    work = Path(name)
    exe = work / "test_fir"
    flags = [
        cc,
        "-std=c11",
        "-O2",
        "-Wall",
        "-Wextra",
        "-Werror",
        "-fsanitize=address,undefined",
        "-fno-sanitize=alignment",
        "-Wno-pointer-to-int-cast",
        "-Wno-int-to-pointer-cast",
        f"-I{sdk}",
        f"-I{ext}",
    ]
    run(
        *flags,
        str(root / "test_block.c"),
        str(ext / "block.c"),
        "-o",
        str(work / "test_block"),
    )
    run(str(work / "test_block"))
    run(*flags, str(root / "test_startup.c"), "-o", str(work / "test_startup"))
    run(str(work / "test_startup"))
    run(
        *flags,
        str(root / "test_fir.c"),
        str(ext / "startup.c"),
        str(ext / "rate.c"),
        str(ext / "halve.c"),
        "-o",
        str(exe),
    )
    run(str(exe), str(work))
    if x17:
        image = work / "pcm24.x17i"
        run(x17, "image", str(ext / "sm1/pcm24.sm"), "-o", str(image))
        for case in ("raw_514", "raw_610", "trunc_1000"):
            pcm = work / f"{case}.pcm"
            run(
                x17, "play", str(image), "-p", str(work / f"{case}.pkt"), "-o", str(pcm)
            )
            check_pcm(case, pcm, work / f"{case}.ref")
print("Codec startup, block and FIR tests passed")
