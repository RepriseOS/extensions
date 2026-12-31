# SPDX-License-Identifier: GPL-3.0-only
"""Replay failures seen on mixed desktop and Folder Sync libraries."""

import os
import struct


class SyncLog:
    """The numbered sync logs the core keeps in Reprise/Logs/folder-sync."""

    def __init__(self, root):
        self.folder = root / "Reprise/Logs/folder-sync"
        self.parent = root / "Reprise"

    def numbers(self):
        return sorted(int(path.stem) for path in self.folder.glob("*.log"))

    def read_text(self, back=0):
        return (self.folder / f"{self.numbers()[-1 - back]}.log").read_text()


def tracks(data):
    pos = data.index(b"mhlt")
    count = struct.unpack_from("<I", data, pos + 8)[0]
    pos += struct.unpack_from("<I", data, pos + 4)[0]
    for _ in range(count):
        assert data[pos : pos + 4] == b"mhit"
        size = struct.unpack_from("<I", data, pos + 8)[0]
        yield data[pos : pos + size]
        pos += size


def identities(data):
    rows = list(tracks(data))
    result = {(row[16:20], row[112:120]) for row in rows}
    assert len(rows) == len(result)
    return result


def playlist_tree(root, run, wav):
    """Move the reported 105 mixes between roots, including sidecars and album M3Us."""
    album = root / "Music/1. Reference Library/Artist/Disc 1"
    album.mkdir(parents=True)
    (root / "Reprise").mkdir()
    wav(album / "Single.wav")
    (album / "Album.m3u").write_text("Single.wav\n")
    lists = root / "Playlists"
    lists.mkdir()
    (lists / "Outside.m3u8").write_text(
        "../Music/1. Reference Library/Artist/Disc 1/Single.wav\n"
    )
    db = root / "iPod_Control/iTunes/iTunesDB"
    log = SyncLog(root)
    run("added=1", "playlists=2", "verified=1")
    lists.rename(root / "Offline")
    nested = root / "Music/Playlists"
    for index in range(105):
        folder = nested / f"Group {index // 10}" / f"Mix {index}"
        folder.mkdir(parents=True)
        wav(folder / f"Song {index}.wav")
    for ext in ("cue", "log", "wma", "lrc"):
        (folder / f"Sidecar.{ext}").write_bytes(b"ignored")
    run("tracks=106", "added=105", "playlists=107", "verified=1")
    report = log.read_text()
    assert "folder_playlists=105" in report and "deferred_playlists=1" in report
    assert "ignored file type" in report and "Sidecar.wma" in report
    before = db.read_bytes()
    run("tracks=106", "wrote=0")
    assert before == db.read_bytes()
    nested.rename(lists)
    run("tracks=106", "moved=105", "removed=0", "playlists=106", "verified=1")
    assert identities(before) == identities(db.read_bytes())
    run("tracks=106", "wrote=0")
    print("105 mixes, missing playlist root, sidecars and cross-root moves passed")


def lost_marker(root, run, library, wav):
    (root / "Reprise").mkdir(parents=True)
    db = root / "iPod_Control/iTunes/iTunesDB"
    db.parent.mkdir(parents=True)
    log = SyncLog(root)
    db.write_bytes(library())
    old = root / "Music/1. Reference Library"
    old.mkdir(parents=True)
    for name in ("One.wav", "Two.wav"):
        wav(old / name)
    run("added=2", "verified=1")
    original = db.read_bytes()
    assert original.count(b"RFS1") == 2
    unmarked = original.replace(b"RFS1", bytes(4))
    db.write_bytes(unmarked)
    upper = root / "Music/1. REFERENCE LIBRARY"
    old.rename(upper)
    run("tracks=2", "wrote=0", FAT_NAMES="1")
    assert db.read_bytes() == unmarked
    upper.rename(root / "Music/Reference Library")
    backup = db.with_suffix(".rfs-old")
    # Without evidence, the unmarked records could belong to a desktop app.
    other = bytearray(original)
    other[0x18] ^= 1
    mismatched = bytearray(original)
    for row in tracks(original):
        mismatched[original.index(row) + 0x70] ^= 1
    for image in (b"partial", unmarked, other, mismatched):
        backup.write_bytes(image)
        run("tracks=4", "added=2", "removed=0")
        assert "unmarked_absent=2" in log.read_text()
        assert list(tracks(db.read_bytes()))[:2] == list(tracks(unmarked))
        run("tracks=4", "wrote=0")
        db.write_bytes(unmarked)
    backup.write_bytes(original)
    renamed = root / "Music/Reference Library"
    # Two indistinguishable destinations are unsafe even with a marked backup.
    duplicate = root / "Music/Copy"
    duplicate.mkdir()
    for song in renamed.iterdir():
        os.link(song, duplicate / song.name)
    run("tracks=6", "added=4", "moved=0")
    assert list(tracks(db.read_bytes()))[:2] == list(tracks(unmarked))
    for song in duplicate.iterdir():
        song.unlink()
    db.write_bytes(unmarked)
    backup.write_bytes(original)
    run("wrote=0", fail=True, FAIL_OPEN="1. Reference Library")
    assert db.read_bytes() == unmarked
    run("wrote=0", fail=True, FAIL_SWAP="1")
    assert db.read_bytes() == unmarked
    backup.write_bytes(original)
    run("tracks=2", "moved=2", "verified=1")
    assert identities(original) == identities(db.read_bytes())
    assert "unmarked_absent=0" in log.read_text()
    run("tracks=2", "wrote=0")
    renamed.rename(root / "Music/REFERENCE LIBRARY")
    run("tracks=2", "moved=2", "verified=1", FAT_NAMES="1")
    assert identities(original) == identities(db.read_bytes())
    assert ":Music:REFERENCE LIBRARY:".encode("utf-16le") in db.read_bytes()
    print("Lost markers, ambiguous copies, FAT case changes and rollback passed")


def limits(root, run, wav):
    sample = root / "Sample.wav"
    root.mkdir()
    wav(sample)
    db = root / "iPod_Control/iTunes/iTunesDB"
    for i in range(32769):
        directory = root / "Music" / str(i // 1000)
        if i % 1000 == 0:
            directory.mkdir(parents=True)
        song = directory / f"{i}.wav"
        os.link(sample, song)
        if i == 0:
            run("tracks=1")
            original = db.read_bytes()
    run("too", "many", "files", "wrote=0", fail=True)
    assert db.read_bytes() == original
    song.unlink()
    run("tracks=32768", "verified=1", MB="34")
    run("tracks=32768", "wrote=0", MB="34")
    original = db.read_bytes()
    for i in range(16352):
        name = f"{i}.wav"
        (root / "Music" / str(i // 1000) / name).rename(directory / name)
    run("too", "many", "entries", "wrote=0", fail=True)
    assert db.read_bytes() == original
    print("32,768-file boundary and wide directory rollback passed")


def playlist_limit(root, run, wav):
    sample = root / "Sample.wav"
    (root / "Reprise").mkdir(parents=True)
    wav(sample)
    for i in range(4097):
        directory = root / "Music/Playlists" / f"Mix {i:04d}"
        directory.mkdir(parents=True)
        os.link(sample, directory / "Clip.wav")
    run("tracks=4097", "playlists=4096", "verified=1")
    assert "playlist limit 4096" in SyncLog(root).read_text()
    run("tracks=4097", "playlists=4096", "wrote=0")
    (directory / "Clip.wav").unlink()
    run("tracks=4096", "playlists=4096", "removed=1", "verified=1")
    print("4,096-playlist boundary and recovery passed")


def production_counts(root, run, library, wav, episode):
    """Match the two reports' counts without assuming the absent rows are duplicates."""
    (root / "Reprise").mkdir(parents=True)
    db = root / "iPod_Control/iTunes/iTunesDB"
    db.parent.mkdir(parents=True)
    db.write_bytes(library())
    sample = root / "Sample.wav"
    wav(sample)
    album = root / "Music/1. Reference Library"
    for index in range(8415):
        folder = album / f"Disc {index // 50}"
        folder.mkdir(parents=True, exist_ok=True)
        os.link(sample, folder / f"Song {index}.wav")
    tv = root / "TV Shows/Example/Season 1"
    tv.mkdir(parents=True)
    for index in range(243):
        (tv / f"S01E{index + 1:02d} Episode.m4v").write_bytes(episode(66))
    run("tracks=8658", "verified=1", MB="16")
    original = db.read_bytes()
    assert original.count(b"RFS1") == 8658
    album.rename(root / "Music/Reference Library")
    for index in range(8377, 8415):
        (root / f"Music/Reference Library/Disc {index // 50}/Song {index}.wav").unlink()
    for index in range(59):
        (root / f"Music/Reference Library/Disc {index}/Disc.m3u").write_text(
            f"Song {index * 50}.wav\n"
        )
    unmarked = original.replace(b"RFS1", bytes(4))
    db.write_bytes(unmarked)
    backup = db.with_suffix(".rfs-old")
    backup.unlink()
    run("tracks=17035", "added=8377", "verified=1", "playlists=59", MB="16")
    log = SyncLog(root)
    assert "unmarked_absent=8415" in log.read_text()
    run("tracks=17035", "wrote=0", MB="16")
    assert "music=8377 videos=243" in log.read_text()
    db.write_bytes(unmarked)
    backup.write_bytes(original)
    run("tracks=8658", "moved=8377", "verified=1", "playlists=59", MB="16")
    assert "unmarked_absent=38 " in log.read_text()
    assert identities(db.read_bytes()) == identities(original)
    run("tracks=8658", "wrote=0", MB="16")
    print("8,415 absent rows, 8,377 songs, 243 videos and 59 playlists passed")
