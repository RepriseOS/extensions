# SPDX-License-Identifier: GPL-3.0-only
"""Read the tags of the importer's own test files, then of damaged ones."""

import os
import random
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).parent
sys.path.insert(0, str(HERE.parent / "tests"))
import gapless  # noqa: E402
import sound_check  # noqa: E402

FORMATS = {".mp3": "0", ".m4a": "1", ".m4b": "1", ".m4v": "1", ".mp4": "1", ".wav": "2", ".aiff": "3"}
FORMATS |= {".flac": "4", ".ogg": "4", ".opus": "4", ".wv": "4", ".ape": "4"}
SOURCES = ("tags.c", "id3.c", "comments.c", "genres.c", "mp3.c", "mp4.c", "pcm.c", "test_tags.c")
TEXTS = ("title", "artist", "album", "album_artist", "genre", "composer")
TEXTS += tuple(f"sort_{name}" for name in ("title", "artist", "album", "album_artist", "composer"))
TEXTS += ("show", "episode")
NUMBERS = ("track", "disc", "year", "rate", "channels", "bitrate", "duration", "samples")
NUMBERS += ("start", "end", "gapless", "sound", "compilation", "cover", "tv", "why")


def build(root):
    exe = root / "tags"
    flags = ["-std=c11", "-Wall", "-Wextra", "-Werror", "-O1", "-g"]
    flags += ["-fsanitize=address,undefined", "-fno-sanitize-recover=all"]
    subprocess.run([os.environ.get("CC", "cc"), *flags, *SOURCES, "-o", exe], cwd=HERE, check=True)
    return exe


def read(exe, paths):
    """The fields of each file. test_tags also fails every read of it once."""
    found = {}
    for kind in set(FORMATS.values()):
        some = [path for path in paths if FORMATS[path.suffix] == kind]
        if some:
            output = subprocess.run([exe, kind, *some], check=True, stdout=subprocess.PIPE).stdout
            for path, line in zip(some, output.decode().splitlines(), strict=True):
                values = line.split("\t")
                found[path.name] = dict(zip(("result", "reads", "bytes", *TEXTS, *NUMBERS), values, strict=True))
    return found


def cases(root, exe, files):
    paths = []
    for name, data in files.items():
        path = root / name
        if path.suffix in FORMATS:
            path.write_bytes(data)
            paths.append(path)
    found = read(exe, paths)
    assert all(tags["result"] == "0" for tags in found.values())
    return found


def damage(root, exe, files):
    random.seed(3)
    paths = []
    for name, data in files.items():
        for number in range(12):
            broken = bytearray(data[:200000])
            for _ in range(random.randrange(1, 12)):
                broken[random.randrange(min(len(broken), 600))] = random.choice((0, 127, 128, 255, random.randrange(256)))
            if number % 4 == 0:
                del broken[random.randrange(len(broken)) :]
            path = root / f"{number} {name}"
            path.write_bytes(broken)
            paths.append(path)
    read(exe, paths)
    return len(paths)


def pictures(root, exe):
    """Each form of cover leads back to its image."""
    image = b"\xff\xd8\xff\0" * 5000
    block = struct.pack(">II", 3, 10) + b"image/jpeg" + struct.pack(">I", 0) + bytes(16)
    block += struct.pack(">I", len(image)) + image
    info = sound_check.flac()[:42]
    flac = info + b"\x86" + len(block).to_bytes(3, "big") + block
    frame = b"APIC" + struct.pack(">IH", len(image) + 14, 0) + b"\0image/jpeg\0\3\0" + image
    text = b"\2" + "\u65e5\u672c".encode("utf-16be")
    title = b"TIT2" + struct.pack(">IH", len(text), 0) + text
    found = cases(root, exe, {"Cover.flac": flac, "Cover.mp3": sound_check.song(frame, title)})
    for name, tags in found.items():
        form, at, size, _ = map(int, tags["cover"].split(":"))
        assert form == 1 and (root / name).read_bytes()[at : at + size] == image, (name, tags)
    assert found["Cover.mp3"]["title"] == "\u65e5\u672c"


def main(root):
    exe = build(root)
    padding, level = gapless.cases(), sound_check.cases()
    found = cases(root, exe, {name: data for name, (data, _) in padding.items()})
    for name, tags in found.items():
        got = tuple(int(tags[field]) for field in ("start", "samples", "end", "gapless"))
        assert got == padding[name][1], (name, got, padding[name][1])
    count = len(found)
    found = cases(root, exe, {name: data for name, (data, _) in level.items()})
    for name, tags in found.items():
        assert int(tags["sound"]) == level[name][1], (name, tags["sound"], level[name][1])
    count += len(found)
    items = ("TITLE=Real title", "ALBUM=Real album", "TRACKNUMBER=3/12", "R128_TRACK_GAIN=-512")
    sizes = (0, 253, 4090, *range(16376, 16392), 65000, 200000)
    found = cases(root, exe, {f"{size}.opus": sound_check.opus("X=" + "p" * size, *items) for size in sizes})
    for tags in found.values():
        assert (tags["title"], tags["album"], tags["track"]) == ("Real title", "Real album", "3/12")
        assert int(tags["sound"]) == sound_check.level(3)
    pictures(root, exe)
    # A format nobody listed, with the tags of another one.
    tag = sound_check.wavpack(("Title", "Song"), ("Album Artist", "Band"), ("Track", "4/9"))
    found = cases(root, exe, {"New.ape": tag})["New.ape"]
    assert (found["title"], found["album_artist"], found["track"]) == ("Song", "Band", "4/9")
    files = {name: data for name, (data, _) in (padding | level).items() if Path(name).suffix in FORMATS}
    broken = damage(root, exe, files)
    print(f"Tags of {count + len(sizes) + 2} files matched, {broken} damaged files were read safely")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as tmp:
        main(Path(tmp))
