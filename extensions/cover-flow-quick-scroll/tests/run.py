#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Run the Cover Flow Quick Scroll tests with a staged SDK: python3 tests/run.py SDK."""

import re
import subprocess
import sys
import tempfile
from pathlib import Path

root = Path(__file__).resolve().parent
sdk = Path(sys.argv[1]).resolve()
WIDE = (
    "View_",
    "TextView_",
    "LayoutManager_",
    "MediaBrowser_",
    "MediaList_",
    "MediaEntry_",
    "MediaOrder_",
    "TrackData_",
)
with tempfile.TemporaryDirectory(prefix="cover-flow-quick-scroll-tests-") as name:
    work = Path(name)
    # Widen the layouts that hold pointers for the host. The offsets of records stay.
    header = (sdk / "osos-2.0.5.h").read_text()
    (work / "osos-2.0.5.h").write_text(
        re.sub(
            r"#define (\w+) (0x[0-9a-f]+)",
            lambda m: f"#define {m[1]} {int(m[2], 16) * 2:#x}"
            if m[1].startswith(WIDE)
            else m[0],
            header,
        )
    )
    for header in ("rv_api.h", "rv_text.h", "rv_libc.h", "rv_ui.h", "rv_sites.h"):
        (work / header).write_text((sdk / header).read_text())
    for test in ("box", "labels", "wheel"):
        executable = work / test
        subprocess.run(
            [
                "cc",
                "-std=c11",
                "-Wall",
                "-Wextra",
                "-Werror",
                "-Wno-missing-field-initializers",
                "-g",
                "-fsanitize=address,undefined",
                "-fno-sanitize-recover=undefined",
                "-I",
                str(work),
                str(root / f"{test}.c"),
                "-o",
                str(executable),
            ],
            check=True,
        )
        subprocess.run([str(executable)], check=True)
print("Cover Flow Quick Scroll tests passed")
