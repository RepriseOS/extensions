# SPDX-License-Identifier: GPL-3.0-only
"""Exercise the stand-alone catalog reader with synthetic, unsigned records."""

import os
import statistics
import struct
import subprocess
import sys
import tempfile
import time
from pathlib import Path


def chunk(name, header, payload, *fields):
    prefix = struct.pack(
        "<4sII" + "I" * len(fields), name, header, header + len(payload), *fields
    )
    return prefix.ljust(header, b"\0") + payload


def track(number, path, padding=0):
    raw = path.encode("utf-16le", "surrogatepass")
    location = chunk(b"mhod", 24, struct.pack("<4I", 1, len(raw), 1, 0) + raw, 2)
    extra = chunk(b"mhod", 24, bytes(padding), 8)
    return chunk(b"mhit", 624, extra + location, 2, number, 1, 0, 0, 123, 5)


def library(rows, count):
    listing = struct.pack("<4sII", b"mhlt", 92, count).ljust(92, b"\0")
    section = chunk(b"mhsd", 96, listing + rows, 1)
    return chunk(b"mhbd", 244, section + chunk(b"mhsd", 96, b"", 4), 0, 25, 2)


def main(root):
    db = root / "iTunesDB"
    cache = root / "catalog.fsi"
    exe = root / "inspect"
    flags = (
        ["-O2"]
        if os.getenv("BENCH")
        else ["-O1", "-g", "-fsanitize=address,undefined", "-fno-sanitize-recover=all"]
    )
    subprocess.run(
        [
            os.environ.get("CC", "cc"),
            "-std=c11",
            "-Wall",
            "-Wextra",
            "-Werror",
            *flags,
            "catalog.c",
            "records.c",
            "inspect.c",
            "-o",
            exe,
        ],
        cwd=Path(__file__).parent,
        check=True,
    )

    def run(*extra, directory=root, fail=False):
        result = subprocess.run(
            [exe, db, directory, *extra], capture_output=True, text=True
        )
        assert result.returncode == int(fail), result
        assert not result.stderr or result.stderr == "database read failed (1)\n", (
            result
        )
        return dict(field.split("=") for field in result.stdout.split())

    music = root / "Music"
    music.mkdir()
    song = music / "🎼 café.m4a"
    song.write_bytes(b"hello")
    good = library(
        track(1, ":Music:" + song.name, 15270) + track(2, ":Music:two.mp3"), 2
    )
    db.write_bytes(good)
    if len(sys.argv) > 1:
        sdk = Path(sys.argv[1]).resolve()
        device = root / "device"
        subprocess.run(
            [
                os.environ.get("CC", "cc"),
                "-std=c11",
                "-Wall",
                "-Wextra",
                "-Werror",
                *flags,
                f"-I{sdk}",
                "catalog.c",
                "records.c",
                "device.c",
                "test_device.c",
                "-o",
                device,
            ],
            cwd=Path(__file__).parent,
            check=True,
        )
        subprocess.run([device, db], check=True)
    first = run(root)
    assert (
        first["cache"] == "built"
        and first["missing"] == "1"
        and first["resized"] == "0"
    ), first
    song.write_bytes(b"hi")
    again = run(root)
    assert (
        again["cache"] == "hit" and again["resized"] == "1" and again["db_bytes"] == "0"
    ), again
    # A cached location must never follow a link outside the media root.
    other = root / "elsewhere"
    music.rename(other)
    music.symlink_to(other, target_is_directory=True)
    assert run(root)["unreadable"] == "2"
    music.unlink()
    other.rename(music)
    original = cache.read_bytes()
    for broken in (
        b"",
        original[:-1],
        original + b"!",
        original[:42] + b"\xff" + original[43:],
        original[:-4] + bytes(4),
        original[:8] + bytes(32) + original[40:],
    ):
        cache.write_bytes(broken)
        assert run()["cache"] == "built"
        assert cache.read_bytes() == original
    assert run(directory=root / "absent")["cache"] == "off"
    # The inspection tool must refuse to replace a hard link to its input.
    alias = root / "alias"
    alias.mkdir()
    (alias / "catalog.fsi").hardlink_to(db)
    rejected = subprocess.run([exe, db, alias], capture_output=True, text=True)
    assert rejected.returncode == 2 and "alias" in rejected.stderr
    assert db.read_bytes() == good
    db.write_bytes(good.replace(b"t\0w\0o\0", b"o\0n\0e\0"))
    assert run()["cache"] == "built"
    previous = cache.read_bytes()
    for path in (
        ":..:test",
        ":Music:.",
        ":Music::x",
        ":Music:../x",
        ":Music:\0",
        ":Music:\udc00",
        ":Music:\ud800",
        ":Music:" + "x" * 4096,
    ):
        db.write_bytes(library(track(1, path), 1))
        run(fail=True)
    for pos in (4, 8, 20, 248, 252, 344, 348, 436, 440, 444, 1060, 1064):
        broken = bytearray(good)
        struct.pack_into("<I", broken, pos, 0xFFFFFFFF)
        db.write_bytes(broken)
        run(fail=True)
    assert cache.read_bytes() == previous
    db.write_bytes(library(b"", 0))
    assert run()["rows"] == "0" and run()["cache"] == "hit"
    print(
        "Unicode, media changes, cache fallback, structural bounds and empty library passed"
    )
    for count in (15000, 30000):
        db.write_bytes(
            library(
                b"".join(
                    track(
                        i + 1,
                        f":Music:Artist {i // 500}:Album {i // 10}:Song {i:05}.flac",
                        256,
                    )
                    for i in range(count)
                ),
                count,
            )
        )
        build = run()
        assert build["cache"] == "built" and int(build["located"]) == count
        for directory in (root / "absent", root):
            timings = []
            for _ in range(9 if os.getenv("BENCH") else 1):
                start = time.perf_counter()
                result = run(directory=directory)
                timings.append(time.perf_counter() - start)
                assert int(result["rows"]) == count and result["cache"] == (
                    "hit" if directory == root else "off"
                )
            print(result, round(statistics.median(timings) * 1000, 2), "ms")


def writes(root):
    exe = root / "writes"
    flags = ["-O1", "-g", "-fsanitize=address,undefined", "-fno-sanitize-recover=all"]
    subprocess.run(
        [os.environ.get("CC", "cc"), "-std=c11", "-Wall", "-Wextra", "-Werror", *flags]
        + ["writes.c", "test_writes.c", "-o", exe],
        cwd=Path(__file__).parent,
        check=True,
    )
    subprocess.run([exe], check=True)


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as tmp:
        writes(Path(tmp))
        main(Path(tmp))
