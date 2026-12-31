# SPDX-License-Identifier: GPL-3.0-only
"""Compares the sorted lists of random songs with Python's sort."""

import os
import random
import struct
import subprocess
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
ENGINE = HERE.parent / "engine"
TITLE, ALBUM, ARTIST, SHOW = 1, 3, 4, 19
TEXTS = (TITLE, ALBUM, ARTIST, 22, 5, 12, SHOW)
LISTS = (3, 5, 4, 7, 18, 35, 36, 29, 30, 31)
WORDS = ["", "a", "ab", "abc", "abcd", "abcde", "abcdefgh", "abcdefghi", "B", "\u00c4", "1"]
WORDS += ["\u65e5\u672c\u8a9e", "x" * 300, "x" * 300 + "y", "\U0001f354"]


def lists(exe, songs, *room):
    data = struct.pack("<I", len(songs))
    for song in songs:
        data += struct.pack("<4I", *song["numbers"])
        for text in TEXTS:
            value = song[text].encode("utf-16le")
            data += struct.pack("<I", len(value)) + value
    output = subprocess.run([exe, *room], input=data, check=True, capture_output=True).stdout
    n = len(songs)
    values = struct.unpack(f"<{len(output) // 4}i", output)
    return {kind: list(values[2 * n * i : 2 * n * i + n]) for i, kind in enumerate(LISTS)}


def main(root):
    exe = root / "order"
    flags = ["-std=c11", "-Wall", "-Wextra", "-Werror", "-O1", "-g", "-I.", "-fsanitize=address,undefined"]
    sources = ["order.c", "records.c", "../tests/test_order.c"]
    command = [os.environ.get("CC", "cc"), *flags, "-fno-sanitize-recover=all", *sources, "-o", exe]
    subprocess.run(command, cwd=ENGINE, check=True)
    random.seed(9)
    for count in (0, 1, 2, 13, 500, 4000):
        songs = []
        for _ in range(count):
            song = {text: random.choice(WORDS) + random.choice(WORDS) for text in TEXTS}
            songs.append({**song, "numbers": [random.randrange(3) for _ in range(4)]})

        def key(i, text, songs=songs):
            return songs[i][text].lower().encode()[:120]

        def album(i, songs=songs):
            return key(i, ARTIST), key(i, ALBUM), *songs[i]["numbers"][:2], key(i, TITLE)

        def episode(i, songs=songs):
            return key(i, SHOW), *songs[i]["numbers"][2:]

        result = lists(exe, songs)
        assert result[3] == sorted(range(count), key=lambda i: key(i, TITLE))
        assert result[5] == sorted(range(count), key=album)
        assert result[29] == sorted(range(count), key=episode)
        # With 64 bytes for texts the order is rough, but no song is lost.
        for each in (result, lists(exe, songs, "64")):
            assert all(sorted(order) == list(range(count)) for order in each.values())
    print("Sorted lists: up to 4000 random songs")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as tmp:
        main(Path(tmp))
