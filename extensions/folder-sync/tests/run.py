# SPDX-License-Identifier: GPL-3.0-only
"""All host checks of Folder Sync: run.py SDK"""

import os
import subprocess
import sys
import time
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

HERE = Path(__file__).resolve().parent


def check(script):
    start = time.monotonic()
    done = subprocess.run(
        [sys.executable, "-B", script, *map(os.path.abspath, sys.argv[1:2])],
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        text=True,
    )
    return script.stem, time.monotonic() - start, done


def main():
    failed = []
    with ThreadPoolExecutor(os.cpu_count()) as pool:
        for name, seconds, done in pool.map(check, sorted(HERE.glob("check_*.py"))):
            print(f"{name}: {seconds:.0f} s\n{done.stdout}", flush=True)
            if done.returncode:
                failed.append(name)
    if failed:
        raise SystemExit("Failed: " + ", ".join(failed))


if __name__ == "__main__":
    main()
