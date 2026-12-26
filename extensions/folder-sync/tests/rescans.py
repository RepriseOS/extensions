# SPDX-License-Identifier: GPL-3.0-only
"""Deterministic library edits followed by an unchanged eject after every sync."""

import os
import random
import shutil
import struct
import unicodedata

from regressions import tracks


def u32(data, pos):
    return struct.unpack_from("<I", data, pos)[0]


def fields(data, start, count):
    pos = start
    for _ in range(count):
        assert data[pos : pos + 4] == b"mhod"
        yield u32(data, pos + 12), pos
        pos += u32(data, pos + 8)


def string(data, pos):
    return data[pos + 40 : pos + 40 + u32(data, pos + 28)].decode("utf-16le")


def locations(data):
    result = {}
    dbids = set()
    for row in tracks(data):
        track_id = u32(row, 16)
        assert track_id not in result and row[112:120] not in dbids
        dbids.add(row[112:120])
        metadata = dict(fields(row, u32(row, 4), u32(row, 12)))
        result[track_id] = string(row, metadata[2]).replace(":", "/")
    return result


def playlists(data, paths):
    pos = u32(data, 4)
    while pos < len(data):
        assert data[pos : pos + 4] == b"mhsd" and u32(data, pos + 8) > 0
        if u32(data, pos + 12) == 3:
            break
        pos += u32(data, pos + 8)
    pos += u32(data, pos + 4)
    assert data[pos : pos + 4] == b"mhlp"
    count = u32(data, pos + 8)
    pos += u32(data, pos + 4)
    for index in range(count):
        assert data[pos : pos + 4] == b"mhyp"
        child = pos + u32(data, pos + 4)
        name = None
        for kind, offset in fields(data, child, u32(data, pos + 12)):
            if kind == 1:
                name = string(data, offset)
            child = offset + u32(data, offset + 8)
        members = []
        for _ in range(u32(data, pos + 16)):
            assert data[child : child + 4] == b"mhip"
            members.append(paths[u32(data, child + 24)])
            child += u32(data, child + 8)
        if index:
            yield name, members
        pos += u32(data, pos + 8)


def cycles(root, run, wav, scenario, count):
    rng = random.Random(25166 + scenario)
    music = root / "Music"
    lists = root / "Playlists"
    mixes = [
        music / "Playlists" / name
        for name in (
            "Drive",
            "1. Exercise",
            "Привет",
            "Different/Drive",
            "Evening",
            "Deep/Mix 2",
        )
    ]
    if scenario % 2:
        mixes += [lists / "Workout", lists / "Travel/Drive"]
    folders = mixes + [music / "Albums" / f"Artist {i}/Album" for i in range(4)]
    for folder in folders + [root / "Reprise", lists]:
        folder.mkdir(parents=True, exist_ok=True)
    number = 0

    def next_name():
        nonlocal number
        number += 1
        return f"File {number:04d}.wav"

    def path(song):
        return unicodedata.normalize("NFC", "/" + song.relative_to(root).as_posix())

    def songs():
        return sorted(song for parent in folders for song in parent.glob("*.wav"))

    for _ in range(40):
        wav(rng.choice(folders) / next_name())
    for cycle in range(count):
        for _ in range(5):
            audio = songs()
            track = rng.choice(audio)
            action = rng.choice(
                (
                    "add",
                    "remove",
                    "move",
                    "rename",
                    "copy",
                    "edit",
                    "move",
                    "remove",
                    "move",
                )
            )
            if action == "add" or len(audio) <= 12:
                wav(rng.choice(folders) / next_name())
            elif action == "remove":
                track.unlink()
            elif action == "move":
                track.rename(rng.choice(folders) / track.name)
            elif action == "copy":
                shutil.copyfile(track, rng.choice(folders) / next_name())
            elif action == "rename":
                track.rename(track.with_name(next_name()))
            else:
                os.utime(track, (1650000000 + cycle,) * 2)
        paths = sorted(map(path, songs()))
        entries = rng.choices(paths, k=10)
        explicit = lists / "Control.m3u8"
        explicit.write_text("\n".join(entries))
        os.utime(explicit, (1730000000 + cycle * 4,) * 2)
        expected = [("Control", entries)]
        for folder in mixes:
            members = sorted(map(path, folder.glob("*.wav")))
            if members:
                expected.append((folder.name, members))
        db = root / "iPod_Control/iTunes/iTunesDB"
        run("verified=1", f"tracks={len(paths)}", MB="8")
        data = db.read_bytes()
        rows = locations(data)
        assert sorted(rows.values()) == paths, (scenario, cycle)
        actual = list(playlists(data, rows))
        assert sorted(actual) == sorted(expected), (scenario, cycle, actual, expected)
        run("wrote=0", MB="8", EJECT="1")
        assert db.read_bytes() == data, (scenario, cycle)
    print(
        f"Library edits and ejects passed for seed {25166 + scenario}, {count} cycles"
    )
