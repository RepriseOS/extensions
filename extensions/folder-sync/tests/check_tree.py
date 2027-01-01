# SPDX-License-Identifier: GPL-3.0-only
"""Update the folder tree across random changes that mtools makes.

The path of the RVX SDK as an argument adds the checks of the device code.
"""

import os
import random
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

from check_fat import ENGINE, STEPS, change, create, fat, scan


def compile(root, name, *sources):
    flags = ["-std=c11", "-Wall", "-Wextra", "-Werror", "-O1", "-g", "-I."]
    flags += ["-fsanitize=address,undefined", "-fno-sanitize-recover=all"]
    subprocess.run([os.environ.get("CC", "cc"), *flags, *sources, "-o", root / name], cwd=ENGINE, check=True)
    return root / name


def main(root):
    device = None
    if len(sys.argv) > 1:
        sources = ("folders.c", "tree.c", "fat.c", "hfs.c", "writes.c", "../tests/test_folders.c")
        device = compile(root, "folders", f"-I{Path(sys.argv[1]).resolve()}", *sources)
    lister = compile(root, "fat", "fat.c", "../tests/test_fat.c")
    subprocess.run([compile(root, "writes", "writes.c", "../tests/test_writes.c")], check=True)
    exe = compile(root, "tree", "tree.c", "fat.c", "writes.c", "../tests/test_tree.c")
    random.seed(1)
    image, old = root / "volume-8.img", root / "old.img"
    create(root, image, 8)
    for path in ("iPod_Control", "iPod_Control/iTunes", "iPod_Control/Music", "TV Shows", "Playlists", "Notes"):
        fat(image, "mmd", f"::/{path}")
    database = root / "iTunesDB"
    database.write_bytes(bytes(5000))
    fat(image, "mcopy", database, "::/iPod_Control/iTunes/iTunesDB")

    def update():
        output = subprocess.run([exe, old, image], check=True, stdout=subprocess.PIPE, text=True).stdout
        return {k: v for k, v in (field.split("=") for field in output.split())}, output.strip()

    def unchanged(*command):
        shutil.copyfile(image, old)
        fat(image, *command)
        assert update()[0]["changed"] == "0", command

    unchanged("mmd", "::/Notes/More")
    unchanged("mcopy", database, "::/Music/._Song.mp3")
    unchanged("mcopy", database, "::/iPod_Control/iTunes/Play Counts")
    unchanged("mcopy", database, "::/Readme.txt")
    shutil.copyfile(image, old)
    database.write_bytes(bytes(5001))
    fat(image, "mcopy", "-o", database, "::/iPod_Control/iTunes/iTunesDB")
    assert update()[0]["changed"] == "1"
    shutil.copyfile(image, old)
    fat(image, "mren", "::/Music/Artist \u00d6", "::/Music/Renamed")
    assert update()[0]["changed"] == "4"
    for step in range(STEPS):
        shutil.copyfile(image, old)
        change(image, root, step, scan(lister, image)[0])
        last = update()[1]
        if device and step == 0:
            subprocess.run([device, old, image], check=True)
    print(f"{STEPS} changes: the updated tree matched a new one. Last: {last}")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as tmp:
        main(Path(tmp))
