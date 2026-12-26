# SPDX-License-Identifier: GPL-3.0-only
"""Replay production reports on a clean, synthetic Classic FAT32 test image."""

import argparse
import tempfile
import wave
from pathlib import Path

from benchmark import benchmark
from eject import check_audio, tone
from regressions import identities
from rescans import locations, playlists
from vm_driver import DATABASE, WORKSPACE, clone, fat, replay


def insert(image, path, data):
    source = image.parent / "insert"
    source.write_bytes(data)
    fat(image, "mcopy", "-o", source, path)


def seed_image(image):
    assert not fat(image, "mdir", "-b", "::/Music", "::/Playlists")
    assert b"/itunes" not in fat(image, "mdir", "-b", "::/iPod_Control").lower()
    album = "::/Music/1. Reference Library"
    fat(image, "mmd", album)
    for index in (1, 2):
        sample = image.parent / f"Song {index}.wav"
        with wave.open(str(sample), "wb") as stream:
            stream.setparams((2, 2, 44100, 0, "NONE", ""))
            stream.writeframes(bytes(44100 * 4 * index))
        fat(image, "mcopy", sample, album + "/")
    insert(
        image, "::/Playlists/Original.m3u", b"/Music/1. Reference Library/Song 1.wav\n"
    )
    insert(image, album + "/Disc.m3u", b"Song 2.wav\n")
    insert(image, album + "/Disc.cue", b"ignored")


def fixtures(args, temp, output):
    image = clone(args.base, temp / "base.img")
    seed_image(image)
    seed, log = replay(image, args.baseline or args.rvx, output, "seed")
    assert "tracks=2 playlists=2" in log and "verified=1" in log
    original = fat(seed, "mtype", DATABASE)
    assert original.count(b"RFS1") == 2

    moved = clone(seed, temp / "moved.img")
    fat(moved, "mren", "::/Playlists", "::/Offline")
    fat(moved, "mmd", "::/Music/Playlists")
    fat(moved, "mren", "::/Music/1. Reference Library", "::/Music/Playlists/Chill Rap")
    fat(moved, "mdel", "::/Music/Playlists/Chill Rap/Disc.m3u")
    if args.baseline:
        # 0.1.12 used only the M3U timestamp. The first upgrade also records its size.
        upgraded, report = replay(seed, args.rvx, output, "upgrade")
        assert "to_parse=0 " in report and "kept=2 added=0" in report
        updated = fat(upgraded, "mtype", DATABASE)
        assert identities(updated) == identities(original)
        assert locations(updated) == locations(original)
        assert list(playlists(updated, locations(updated))) == list(playlists(original, locations(original)))
        previous, report = replay(moved, args.baseline, output, "blocked", 1)
        assert "cannot open /Playlists" in report and "wrote=0" in report
        assert fat(previous, "mtype", DATABASE) == original
    nested, report = replay(moved, args.rvx, output, "nested")
    assert (
        "folder_playlists=1" in report
        and "moved=2" in report
        and "deferred_playlists=1" in report
    )
    assert identities(fat(nested, "mtype", DATABASE)) == identities(original)
    root = clone(nested, temp / "root.img")
    fat(root, "mren", "::/Music/Playlists", "::/Playlists")
    # Simulate power loss between renaming the old database and installing the new one.
    fat(root, "mdel", DATABASE + ".rfs-old")
    fat(root, "mren", DATABASE, DATABASE + ".rfs-old")
    insert(root, DATABASE + ".rfs-new", b"interrupted")
    final, report = replay(root, args.rvx, output, "restored")
    assert "tracks=2 playlists=1" in report and "moved=2" in report
    data = fat(final, "mtype", DATABASE)
    assert identities(data) == identities(original)
    songs = [f"/Playlists/Chill Rap/Song {i}.wav" for i in (1, 2)]
    assert list(playlists(data, locations(data))) == [("Chill Rap", songs)]
    assert "folder playlist /Playlists/Chill Rap tracks=2/2" in report

    lost = clone(seed, temp / "missing-markers.img")
    fat(lost, "mren", "::/Music/1. Reference Library", "::/Music/Reference Library")
    insert(lost, DATABASE + ".rfs-old", original)
    # This fixture uses RepriseVM's unsigned database mode after editing the marker.
    changed = bytearray(original.replace(b"RFS1", bytes(4)))
    changed[88:108] = bytes(20)
    insert(lost, DATABASE, changed)
    if args.baseline:
        _, report = replay(lost, args.baseline, output, "duplicated", 1, unsigned=True)
        assert "tracks=4" in report and "unmarked_absent=2" in report
    repaired, report = replay(lost, args.rvx, output, "relinked", unsigned=True)
    assert "unmarked_absent=0" in report and "moved=2" in report
    fixed = fat(repaired, "mtype", DATABASE)
    assert identities(fixed) == identities(original)
    before = locations(original)
    after = locations(fixed)
    assert {
        key: path.replace("1. Reference Library", "Reference Library")
        for key, path in before.items()
    } == after
    assert dict(playlists(fixed, after)) == {
        "Disc": ["/Music/Reference Library/Song 2.wav"],
        "Original": ["/Music/Reference Library/Song 1.wav"],
    }


def playback(args, temp, output):
    image = clone(args.base, temp / "tone.img")
    fat(image, "mrd", "::/Music")
    fat(image, "mmd", "::/Playlists/Chill Rap")
    for title, frequency in (("Zen", 330), ("Alpha", 440)):
        song = temp / (title + ".wav")
        tone(song, frequency)
        fat(image, "mcopy", song, "::/Playlists/Chill Rap/")
    _, report = replay(image, args.rvx, output, "tone", playback=True)
    assert "tracks=2 playlists=1" in report
    check_audio(output / "tone/audio.wav")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--base", required=True, type=Path, help="Clean FAT32 test image"
    )
    parser.add_argument("--rvx", type=Path, required=True)
    parser.add_argument("--baseline", type=Path, help="Optional 0.1.12 release RVX")
    parser.add_argument("--out", type=Path, default=WORKSPACE / "output/folder-sync")
    parser.add_argument(
        "--playback", action="store_true", help="Run just the eject and playback case"
    )
    parser.add_argument(
        "--benchmark",
        type=int,
        help="Run the FLAC timing comparison instead, e.g. 15000",
    )
    args = parser.parse_args()
    if args.benchmark is not None and not 1 <= args.benchmark <= 32768:
        parser.error("Use 1 to 32768 tracks")
    args.out.mkdir(exist_ok=True, parents=True)
    output = Path(tempfile.mkdtemp(prefix="replay-", dir=args.out))
    print("Evidence", output, flush=True)
    with tempfile.TemporaryDirectory(prefix="fs-", dir="/tmp") as tmp:
        if args.benchmark:
            benchmark(args, Path(tmp), output)
        else:
            if not args.playback:
                fixtures(args, Path(tmp), output)
            playback(args, Path(tmp), output)
    print("Folder Sync VM checks passed", output)


if __name__ == "__main__":
    main()
