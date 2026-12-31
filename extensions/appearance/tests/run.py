#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Run the appearance contracts with a staged SDK: python3 tests/run.py SDK.

contracts.c builds the extension's logic natively, both modules in one program,
over a bitmap bank and a firmware file in host memory. font_files.c builds the
font file code over a FreeType of two faces, font_folder.c the list of the font
folder over font files it makes, playback_bar.c the ends of Now Playing's bar over
a bitmap, cover_lines.c the edges of its cover over a picture, glass.c the glass
over pictures. Hook handlers carry pointers in uint32_t by the ARM convention, so
the host build allows the narrowing casts and reads Apple's struct fields unaligned."""

import subprocess
import sys
import tempfile
from pathlib import Path

root = Path(__file__).resolve().parent
sdk = Path(sys.argv[1]).resolve()
with tempfile.TemporaryDirectory(prefix="appearance-tests-") as name:
    work = Path(name)
    headers = (
        "rv_api.h",
        "rv_libc.h",
        "rv_ui.h",
        "rv_theme.h",
        "rv_sites.h",
        "rv_system.h",
        "rv_media.h",
        "osos-2.0.5.h",
    )
    for header in headers:
        (work / header).write_text((sdk / header).read_text())
    sys.path.insert(0, str(root.parents[1] / "shared"))
    import testtext

    inc = root.parent / "tools" / "glass_inc.py"
    subprocess.run([sys.executable, inc, work / "glass_defaults.inc"], check=True)
    text_flags = testtext.flags(sdk, root.parent, work)
    classic = root.parent / "build" / "classic.rvt"
    if not classic.is_file():
        sys.exit(f"{classic} is missing: build the extension first")
    for test in (
        "contracts",
        "font_files",
        "font_folder",
        "playback_bar",
        "cover_lines",
        "glass",
    ):
        executable = work / test
        subprocess.run(
            [
                "cc",
                "-std=c11",
                "-Wall",
                "-Wextra",
                "-Werror",
                "-Wno-int-to-pointer-cast",
                "-Wno-pointer-to-int-cast",
                "-g",
                "-fsanitize=address,undefined",
                "-fno-sanitize=alignment",
                "-fno-sanitize-recover=undefined",
                "-I",
                str(root),
                "-I",
                str(work),
                "-I",
                str(root.parent),
                "-I",
                str(root.parents[1] / "shared"),
                "-I",
                str(root.parents[2] / "themes" / "rvt" / "data"),
                f'-DCLASSIC_RVT="{classic}"',
                *text_flags,
                str(root / f"{test}.c"),
                "-o",
                str(executable),
                "-lm",
            ],
            check=True,
        )
        subprocess.run([str(executable)], check=True)
print("Appearance contracts passed")
