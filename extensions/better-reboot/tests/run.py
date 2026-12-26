#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Run the Better Reboot contracts: python3 tests/run.py SDK.

The extension is built natively over a small iPod, shared/test_ipod.h, as a
library of its own: loading it again is a restart that leaves only the files."""

import os
import subprocess
import sys
import tempfile
from pathlib import Path

SHARED = ("queue.c", "fade.c", "home_icon.c", "home_caption.c")
root = Path(__file__).resolve().parent
shared = root.parents[1] / "shared"
sdk = Path(sys.argv[1]).resolve()
with tempfile.TemporaryDirectory(prefix="better-reboot-tests-") as name:
    work = Path(name)
    sys.path.insert(0, str(shared))
    import testtext

    flags = [
        "cc",
        "-std=gnu11",
        "-Wall",
        "-Wextra",
        "-Werror",
        "-Wno-int-to-pointer-cast",
        "-Wno-pointer-to-int-cast",
        "-Wno-missing-field-initializers",
        "-g",
        "-fsanitize=address,undefined",
        "-fno-sanitize=alignment",
        "-fno-sanitize-recover=undefined",
        f"-I{sdk}",
        *testtext.flags(sdk, root.parent, work),
    ]
    extension = work / "extension.so"
    sources = [root.parent / name for name in ("main.c", "state.c", "veil.c", "quiet.c")]
    sources += [shared / name for name in SHARED]
    subprocess.run(
        [*flags, "-shared", "-fPIC", *map(str, sources), "-o", str(extension)],
        check=True,
    )
    contracts = work / "contracts"
    subprocess.run(
        [*flags, "-rdynamic", str(root / "contracts.c"), "-o", str(contracts), "-ldl"],
        check=True,
    )
    # A restart in the middle of the work leaves its memory behind.
    subprocess.run(
        [str(contracts), str(extension)],
        env={**os.environ, "ASAN_OPTIONS": "detect_leaks=0"},
        check=True,
    )
print("Better Reboot contracts passed")
