#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Run the contracts of Song Covers: python3 tests/run.py SDK."""

import re
import subprocess
import sys
import tempfile
from pathlib import Path

root = Path(__file__).resolve().parent
sdk = Path(sys.argv[1]).resolve()
with tempfile.TemporaryDirectory(prefix="song-covers-tests-") as name:
    work = Path(name)
    for file in ("osos-2.0.5.h", "rv_libc.h", "rv_sites.h", "rv_text.h", "rv_ui.h"):
        (work / file).write_text((sdk / file).read_text())
    # Arguments hold pointers, which are wider on the host.
    api = (sdk / "rv_api.h").read_text()
    api = re.sub(r"uint32_t ([abcdef])([,)])", r"uintptr_t \1\2", api)
    (work / "rv_api.h").write_text(api)
    # The contracts bring the model, whose method table has 32-bit pointers.
    (work / "rv_media.h").write_text(
        "static inline struct MediaItem *rv_media_item(struct rv_media_item *item)\n"
        "{ return (struct MediaItem *)item; }\n"
        "void rv_media_model_item(void *, int32_t, struct rv_media_item *);\n"
    )
    (work / "service.h").write_text((root.parent / "service.h").read_text())
    source = (root.parent / "main.c").read_text()
    pointers = "selection|controller|provider|list|data|metadata|out|a|b|c|d"
    source = re.sub(rf"uint32_t ({pointers})([,)])", r"uintptr_t \1\2", source)
    source = source.replace("(uint32_t)Media", "(uintptr_t)Media")
    (work / "main.c").write_text(source)
    executable = work / "contracts"
    command = ["cc", "-std=c11", "-Wall", "-Wextra", "-Werror", "-g"]
    command += ["-fsanitize=address,undefined", "-I", str(work)]
    command += [str(root / "contracts.c"), "-o", str(executable)]
    subprocess.run(command, check=True)
    subprocess.run([str(executable)], check=True)
print("Song Covers contracts passed")
