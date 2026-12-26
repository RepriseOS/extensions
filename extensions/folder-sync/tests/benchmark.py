# SPDX-License-Identifier: GPL-3.0-only
"""Compare two Folder Sync builds on identical generated FLAC libraries."""

import json
import statistics
import struct
import subprocess
from pathlib import Path

from regressions import identities, tracks
from vm_driver import DATABASE, clone, fat, replay


def generate(folder, count):
    # Generate one valid one-second recording. Only fixed-width tag values vary.
    sample = folder.parent / "sample.flac"
    subprocess.run(
        [
            "ffmpeg",
            "-v",
            "error",
            "-f",
            "lavfi",
            "-i",
            "anullsrc=r=44100:cl=stereo",
            "-t",
            "1",
            "-metadata",
            "artist=Ensemble Number 0123",
            "-metadata",
            "album=Sample Collection Volume 01234",
            "-metadata",
            "album_artist=Ensemble Number 0123",
            "-metadata",
            "title=A Studio Recording Number 01234",
            "-metadata",
            "genre=Classical",
            "-metadata",
            "composer=Composer Number 0123",
            "-metadata_header_padding",
            "0",
            sample,
        ],
        check=True,
    )
    song = sample.read_bytes()
    assert song[:4] == b"fLaC" and song[4] == 0 and song[42] & 127 == 4
    jpg = Path(__file__).with_name("cover.jpg").read_bytes()
    pic = struct.pack(">II", 3, 10) + b"image/jpeg"
    pic += struct.pack(">6I", 0, 320, 320, 24, 0, len(jpg)) + jpg
    song = song[:42] + struct.pack(">I", (6 << 24) | len(pic)) + pic + song[42:]
    for index in range(count):
        artist, album = index // 1000, index // 50
        dest = folder / f"Artist {artist:02d}" / f"Volume {album:04d}"
        if index % 50 == 0:
            dest.mkdir(parents=True)
        title = f"Recording Number {index:05d}"
        data = song.replace(b"Recording Number 01234", title.encode())
        data = data.replace(b"Volume 01234", f"Volume {album:05d}".encode())
        data = data.replace(
            b"Ensemble Number 0123", f"Ensemble Number {artist:04d}".encode()
        )
        (dest / f"{title}.flac").write_bytes(data)


def benchmark(args, temp, output):
    image = clone(args.base, temp / "benchmark.img")
    assert not fat(image, "mdir", "-b", "::/Music", "::/Playlists")
    assert b"/itunes" not in fat(image, "mdir", "-b", "::/iPod_Control").lower()
    source = temp / "benchmark"
    generate(source, args.benchmark)
    fat(image, "mcopy", "-s", source, "::/Music/")
    times = {}
    for label, rvx in (("release", args.baseline), ("candidate", args.rvx)):
        if not rvx:
            continue
        result, log = replay(image, rvx, output, label, repeats=3)
        assert f"added={args.benchmark} " in log and "verified=1" in log
        assert "skipped=0" in log and "failed_request=0" in log
        db = fat(result, "mtype", DATABASE)
        assert len(identities(db)) == args.benchmark
        images = {row[0x160:0x164] for row in tracks(db)}
        assert bytes(4) not in images and len(images) == (args.benchmark + 49) // 50
        values = json.loads((output / label / "summary.json").read_text())["seconds"]
        times[label] = (values[0], statistics.mean(values[1:]))
        print(label, "initial / mean resync seconds", times[label], flush=True)
    if args.baseline:
        for old, new in zip(times["release"], times["candidate"], strict=True):
            if new > old * 1.25 + 2:
                raise RuntimeError(f"Check timing regression: {old:.1f}s -> {new:.1f}s")
