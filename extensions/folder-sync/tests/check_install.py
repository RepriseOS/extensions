# SPDX-License-Identifier: GPL-3.0-only
"""Stops and fails every step of putting a new library in place: check_install.py SDK"""

import hashlib
import hmac
import os
import subprocess
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
ENGINE = HERE.parent / "engine"
SOURCES = ["install.c", "records.c", "../tests/test_install.c", "../tests/firmware.c"]


def main(root, sdk):
    exe = root / "install"
    (root / "composed.inc").write_text("{0x41, 0x300, 0xC0},\n")
    flags = ["-std=c11", "-Wall", "-Wextra", "-Werror", "-O1", "-g", "-I.", "-fsanitize=address,undefined"]
    include = [f"-I{root}", f"-I{Path(sdk).resolve()}"]
    command = [os.environ.get("CC", "cc"), *flags, "-fno-sanitize-recover=all", *include, *SOURCES, "-o", exe]
    subprocess.run(command, cwd=ENGINE, check=True)
    signature, runs = subprocess.run([exe], check=True, capture_output=True, text=True).stdout.splitlines()
    data = bytearray((i * 7 + i // 256) % 256 for i in range(5000))
    for at, size in ((0x18, 8), (0x32, 20), (0x58, 20)):
        data[at : at + size] = bytes(size)
    # The firmware derives the key from the ID with its most significant byte first.
    key = bytes((8 - i % 8) * 11 + i for i in range(20))
    assert signature == hmac.new(key, data, hashlib.sha1).hexdigest()
    print(f"Library install: {runs}")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as tmp:
        main(Path(tmp), sys.argv[1])
