# SPDX-License-Identifier: GPL-3.0-only
"""Compare the FAT32 folder reader with volumes that mtools wrote."""

import calendar
import os
import random
import subprocess
import tempfile
import time
import unicodedata
from pathlib import Path

HERE = Path(__file__).parent
ENGINE = HERE.parent / "engine"
STEPS = int(os.getenv("STEPS", "40"))
NAMES = [
    "Player\u2019s Ball.flac",
    "Beyonc\u00e9.mp3",
    "\u65e5\u672c\u8a9e \u66f2.m4a",
    "lower.mp3",
    "UPPER.MP3",
    "Mixed Case.Mp3",
    "a.b.c.d.flac",
    "x" * 200 + ".mp3",
    "thirteen char",
    "twenty six characters long",
    "\u0416\u0437\u043a.ogg",
    "no extension",
]


def fat(image, command, *args):
    return subprocess.run(
        [command, "-i", image, *args], check=True, capture_output=True, env={**os.environ, "LC_ALL": "en_US.UTF-8"}
    ).stdout


def scan(exe, image):
    result = subprocess.run([exe, image], capture_output=True)
    assert result.returncode == 0, result.stderr
    entries, extents = {}, {}
    for line in result.stdout.decode().splitlines():
        kind, path, *numbers = line.split("\t")
        if kind == "x":
            extents.setdefault(path, []).append(tuple(map(int, numbers)))
        else:
            assert kind in "df" and path not in entries, line
            entries[path] = (kind, *map(int, numbers))
    return entries, extents


def folder(entries, path):
    return {k: v for k, v in entries.items() if k.rpartition("/")[0] == path}


def tree(root):
    found = {}
    for path in root.rglob("*"):
        name = unicodedata.normalize("NFC", "/" + str(path.relative_to(root)))
        found[name] = "d" if path.is_dir() else path.stat().st_size
    return found


def create(root, image, cluster, sector=512):
    size = max(66000 * cluster, 70000)
    with open(image, "wb") as f:
        f.truncate(size * sector)
    code = str((sector // 128).bit_length() - 1)
    fat(image, "mformat", "-F", "-T", str(size), "-S", code, "-c", str(cluster), "::")
    source = root / f"source-{sector}-{cluster}"
    for path in ("Music", "Music/Artist \u00d6", "Music/Artist \u00d6/Deep/Deeper", "Music/Empty", "Music/Many"):
        (source / path).mkdir(parents=True, exist_ok=True)
    for i, name in enumerate(NAMES):
        (source / "Music/Artist \u00d6" / name).write_bytes(bytes(i * 700))
    for i in range(600):
        (source / "Music/Many" / f"Recording with a long name {i:04}.mp3").write_bytes(b"x" * (i % 5))
    (source / "Music/Artist \u00d6/Deep/Deeper/song.mp3").write_bytes(b"abc")
    before = time.time()
    fat(image, "mcopy", "-s", source / "Music", "::/")
    return source, before


def change(image, work, step, entries):
    """Make one random change below Music, as a computer would."""
    folders = [path for path, value in entries.items() if value[0] == "d" and path.startswith("/Music")]
    files = [path for path, value in entries.items() if value[0] == "f" and path.startswith("/Music")]
    target = random.choice(folders)
    action = random.choice(["add", "add", "many", "delete", "rename", "folder", "rewrite", "move"])
    item = work / "item"
    item.write_bytes(bytes(random.randrange(9000)))
    if action == "add":
        fat(image, "mcopy", item, f"::{target}/New song number {step}.mp3")
    elif action == "many":
        for i in range(60):
            fat(image, "mcopy", item, f"::{target}/Batch {step} of a longer name {i}.mp3")
    elif action == "delete":
        fat(image, "mdel", f"::{random.choice(files)}")
    elif action == "rename":
        path = random.choice(files)
        fat(image, "mren", f"::{path}", f"::{path.rpartition('/')[0]}/Renamed {step}.mp3")
    elif action == "folder":
        fat(image, "mmd", f"::{target}/Folder {step}")
    elif action == "rewrite":
        fat(image, "mcopy", "-o", item, f"::{random.choice(files)}")
    else:
        fat(image, "mmove", f"::{random.choice(files)}", f"::{target}/Moved {step}.mp3")
    return action


def changes(exe, image, work, seed):
    """Every folder that lists differently has to own a sector that changed."""
    random.seed(seed)
    grown = 0
    for step in range(STEPS):
        old, extents = scan(exe, image)
        before = image.read_bytes()
        action = change(image, work, step, old)
        after = image.read_bytes()
        changed = {
            i
            for base in range(0, len(after), 1 << 20)
            if before[base : base + (1 << 20)] != after[base : base + (1 << 20)]
            for i in range(base // 512, min(len(after), base + (1 << 20)) // 512)
            if before[i * 512 : i * 512 + 512] != after[i * 512 : i * 512 + 512]
        }
        new, now = scan(exe, image)
        assert new != old or action == "rewrite"
        for path, runs in extents.items():
            touched = any(s in changed for first, n in runs for s in range(first, first + n))
            if folder(old, path) != folder(new, path):
                assert touched, (action, path, runs)
            if path in now and now[path] != runs:
                grown += 1
                assert touched, (action, path, runs, now[path])
    return grown


def main(root):
    exe = root / "fat"
    subprocess.run(
        [os.environ.get("CC", "cc"), "-std=c11", "-Wall", "-Wextra", "-Werror", "-O1", "-g", "-I."]
        + ["-fsanitize=address,undefined", "-fno-sanitize-recover=all", "fat.c", "../tests/test_fat.c", "-o", exe],
        cwd=ENGINE,
        check=True,
    )
    for sector, cluster in ((512, 1), (512, 8), (4096, 1)):
        image = root / f"volume-{sector}-{cluster}.img"
        source, before = create(root, image, cluster, sector)
        entries, extents = scan(exe, image)
        expected = tree(source)
        found = {
            unicodedata.normalize("NFC", path): "d" if value[0] == "d" else value[1]
            for path, value in entries.items()
        }
        assert found == expected, set(found.items()) ^ set(expected.items())
        local = calendar.timegm(time.localtime(before))
        assert all(local - 4 <= value[2] <= local + 120 for value in entries.values())
        assert set(extents) == {"", *(path for path, value in entries.items() if value[0] == "d")}
        grown = changes(exe, image, root, cluster)
        assert grown
        print(f"{sector}-byte sectors, {cluster} per cluster: {len(entries)} entries, {STEPS} changes, {grown} grown folders")
        print(subprocess.check_output([exe, image, "1"], text=True).strip())


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as tmp:
        main(Path(tmp))
