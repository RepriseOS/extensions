# SPDX-License-Identifier: GPL-3.0-only
"""Times Folder Sync in the emulator at iPod speed, see README.md."""

import argparse
import json
import os
import re
import subprocess
import sys
import tempfile
from pathlib import Path

NAME = "folder-sync-test"
RUNS = Path("/tmp/ipodvm")
VOLUME = 95768576  # where the FAT32 volume starts in the image
TICKS = "0x2200adbc"  # milliseconds since the start
LOGS = "::/Reprise/Logs/folder-sync/"


def vm(*args, check=True):
    done = subprocess.run(
        [sys.executable, os.environ["IPODVM"], "--json", *map(str, args)], capture_output=True, text=True
    )
    if check and done.returncode:
        raise SystemExit(f"{args}: {done.stdout[-600:]}{done.stderr[-600:]}")
    try:
        return json.loads(done.stdout)
    except ValueError:
        return {}


def fat(image, tool, *args):
    return subprocess.run([tool, "-i", f"{image}@@{VOLUME}", *args], capture_output=True, check=True).stdout


def ticks():
    return int.from_bytes(bytes.fromhex(vm("peek", "-n", NAME, TICKS, 4)["hex"].replace(" ", "")), "little")


def read_bytes():
    stats = json.dumps(vm("hmp", "-n", NAME, "info blockstats"))
    return max(map(int, re.findall(r"rd_bytes=(\d+)", stats)), default=0)


def selected():
    rows = vm("screen", "-n", NAME, check=False).get("rows", [])
    return "".join(str(row["label"]) for row in rows if row.get("selected"))


def sync(label):
    vm("goto", "-n", NAME, "Settings")
    for _ in range(40):
        if "Folder Sync" in selected():
            break
        vm("key", "-n", NAME, "e")
    else:
        raise SystemExit("Settings has no Folder Sync")
    vm("pause", "-n", NAME)
    start, before, seen = ticks(), read_bytes(), False
    vm("select", "-n", NAME, check=False)
    while True:
        vm("run", "-n", NAME, 1.5)
        screen = vm("screen", "-n", NAME, check=False)
        if "panic" in json.dumps(screen):
            raise SystemExit(f"{label}: {screen}")
        seen |= screen.get("title") == "Folder Sync"
        if seen and screen.get("title") in ("iPod", "Settings") and screen.get("rows"):
            break
    print(f"  {label}: {(ticks() - start) / 1000:.1f} s, {(read_bytes() - before) / 1e6:.0f} MB read", flush=True)


def boot(args, image):
    launch = ["launch", "-n", NAME, "--firmware", args.firmware, "--layout", args.layout, "--disk", image]
    vm(*launch, "--persist", "--cpu", "ipod", "--drive", "hdd", "--title", "Folder Sync test")


def measure(args, rvx, folder):
    print(rvx, flush=True)
    image = folder / "disk.img"
    copy = ["cp", "-c"] if sys.platform == "darwin" else ["cp", "--reflink=auto"]
    subprocess.run([*copy, args.image, image], check=True)
    fat(image, "mcopy", "-o", args.firmware, "::/Reprise/Firmware/reprise.bin")
    fat(image, "mcopy", "-o", rvx, "::/Reprise/Extensions/folder-sync.rvx")
    try:
        boot(args, image)
        sync("First import")
        sync("No changes")
        disk = RUNS / NAME / "disk.img"
        vm("quit", "-n", NAME)
        subprocess.run([*copy, disk, image], check=True)
        song = next(x for x in fat(image, "mdir", "-/", "-b", "::/Music").decode().splitlines() if x[-4:-3] == ".")
        fat(image, "mmd", "::/Music/Folder Sync test")
        fat(image, "mcopy", "-o", song, folder / "song")
        for name in ("One", "Two", "Three"):
            fat(image, "mcopy", folder / "song", f"::/Music/Folder Sync test/{name}{song[-4:]}")
        fat(image, "mdel", song)
        boot(args, image)
        sync("Small edit")
        for log in fat(disk, "mdir", "-b", LOGS).decode().splitlines():
            lines = fat(disk, "mtype", log).decode(errors="replace").splitlines()
            result = [line for line in lines if " peak=" in line or "result=" in line]
            print(*(f"  {line}" for line in result), sep="\n")
            if result and "wrote=1" not in result[-1]:
                raise SystemExit("The library was not saved")
    finally:
        vm("quit", "-n", NAME, check=False)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("image", "firmware", "layout", "rvx"):
        parser.add_argument("--" + name, type=Path, required=True)
    parser.add_argument("--baseline", type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as folder:
        for rvx in filter(None, (args.baseline, args.rvx)):
            measure(args, rvx, Path(folder))


if __name__ == "__main__":
    main()
