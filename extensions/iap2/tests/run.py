#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Run the host tests with a staged SDK: python3 tests/run.py SDK."""

import subprocess
import sys
import tempfile
from pathlib import Path

root = Path(__file__).resolve().parent
ext = root.parent

# Each test with the extension sources it links.
TESTS = {
    "protocol": ["protocol.c"],
    "link": ["link.c", "protocol.c"],
    "control": ["control.c", "protocol.c"],
    "rates": ["rates.c"],
    "session": ["session.c", "rates.c", "control.c", "link.c", "protocol.c"],
    "artwork": ["artwork.c"],
    "jpeg": ["jpeg.c"],
    "route": ["route.c"],
    "audi": ["session.c", "rates.c", "control.c", "link.c", "protocol.c"],
    "requests": ["requests.c", "$SDK/rv_libc.c"],
    "trace": ["trace.c", "route.c", "$SDK/rv_libc.c"],
}


def main():
    sdk = Path(sys.argv[1]).resolve()
    flags = ["-std=c11", "-Wall", "-Wextra", "-Werror", "-g"]
    flags += ["-fsanitize=address,undefined", "-I", str(ext), "-I", str(sdk)]
    with tempfile.TemporaryDirectory(prefix="iap2-tests-") as tmp:
        for name, sources in TESTS.items():
            exe = Path(tmp) / name
            files = [str(root / f"{name}.c")]
            files += [
                s.replace("$SDK", str(sdk)) if s.startswith("$SDK") else str(ext / s)
                for s in sources
            ]
            subprocess.run(["cc", *flags, *files, "-o", str(exe)], check=True)
            subprocess.run([str(exe)], check=True)


if __name__ == "__main__":
    main()
