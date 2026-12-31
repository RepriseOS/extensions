# SPDX-License-Identifier: GPL-3.0-only
"""Encoder padding in MP3 and AAC files, and libraries from marker version 4."""

import os
import struct

RATE = 44100
FRAME = b"\xff\xfb\x90\0" + bytes(413)


def mp3(frames=12, start=576, end=901, encoder=b"LAME3.100", fields=15, size=None, tail=b"", id3=b""):
    """An MP3 as LAME writes it: a Xing frame with the padding, then the song."""
    length = len(FRAME) * (frames + 1)
    xing = b"Xing" + struct.pack(">I", fields)
    if fields & 1:
        xing += struct.pack(">I", frames)
    if fields & 2:
        xing += struct.pack(">I", length if size is None else size)
    if fields & 4:
        xing += bytes(100)
    if fields & 8:
        xing += bytes(4)
    xing += encoder.ljust(21, b"\0") + (start << 12 | end).to_bytes(3, "big")
    header = b"\xff\xfb\x90\0" + bytes(32) + xing
    return id3 + header.ljust(len(FRAME), b"\0") + FRAME * frames + tail


def box(tag, body):
    return struct.pack(">I4s", 8 + len(body), tag) + body


def aac(packets=20, start=2112, end=517, rate=RATE, scale=RATE, edit=None, text=None, name=b"iTunSMPB", count=1):
    """An AAC file as iTunes writes it, with the padding in a comment."""
    ticks = packets * 1024
    if text is None:
        text = b" 00000000 %08X %08X %016X 00000000" % (start, end, ticks - start - end)
    index = {44100: 4, 22050: 7}[rate]
    config = bytes((5, 2, 2 << 3 | index >> 1, (index & 1) << 7 | 2 << 3))
    decoder = bytes((4, 13 + len(config), 0x40)) + bytes(12) + config
    esds = box(b"esds", bytes(4) + bytes((3, 3 + len(decoder))) + bytes(3) + decoder)
    entry = bytearray(28)
    struct.pack_into(">H", entry, 16, 2)
    struct.pack_into(">H", entry, 24, RATE)
    stsd = box(b"stsd", struct.pack(">II", 0, 1) + box(b"mp4a", bytes(entry) + esds))
    edits = b""
    if edit is not None:
        edits = box(b"edts", box(b"elst", struct.pack(">2I", 0, count)
                         + struct.pack(">3I", ticks - edit, edit, 0x10000) * count))
    media = box(b"mdhd", bytes(12) + struct.pack(">II", scale, ticks) + bytes(4))
    trak = box(b"trak", edits + box(b"mdia", media + box(b"minf", box(b"stbl", stsd))))
    comment = box(
        b"----",
        box(b"mean", bytes(4) + b"com.apple.iTunes")
        + box(b"name", bytes(4) + name)
        + box(b"data", struct.pack(">II", 1, 0) + text),
    )
    meta = box(b"udta", box(b"meta", bytes(4) + box(b"ilst", comment)))
    movie = box(b"mvhd", bytes(12) + struct.pack(">III", scale, ticks, 0))
    return box(b"moov", movie + trak + meta)


def rows(data):
    """The byte position of every track by its file name."""
    found = {}
    pos = data.index(b"mhlt")
    pos += struct.unpack_from("<I", data, pos + 4)[0]
    while data[pos : pos + 4] == b"mhit":
        header, size, count = struct.unpack_from("<3I", data, pos + 4)
        item = pos + header
        for _ in range(count):
            length, kind = struct.unpack_from("<2I", data, item + 8)
            if kind == 2:
                text = struct.unpack_from("<I", data, item + 28)[0]
                path = data[item + 40 : item + 40 + text].decode("utf-16le")
                found[path.rsplit(":", 1)[1]] = pos
            item += length
        pos += size
    return found


def padding(data, pos):
    """Start padding, sample count, end padding and gapless bytes."""
    return (
        struct.unpack_from("<I", data, pos + 0xB8)[0],
        struct.unpack_from("<Q", data, pos + 0xBC)[0],
        struct.unpack_from("<I", data, pos + 0xC8)[0],
        struct.unpack_from("<I", data, pos + 0xF8)[0],
    )


def cases():
    """Files by name with their padding, as `padding` gives it."""
    whole = 12 * 1152
    song = (576, whole - 576 - 901, 901, 5 * len(FRAME))
    plain = (0, whole, 0, 0)
    id3v1 = b"TAG" + bytes(125)
    ape = b"APETAGEX" + bytes(56)
    ticks = 20 * 1024
    itunes = (2112, ticks - 2112 - 517, 517, 0)
    unpadded = (0, ticks, 0, 0)
    return {
        "LAME.mp3": (mp3(), song),
        "Lavc.mp3": (mp3(encoder=b"Lavc63.1."), song),
        "Lavf.mp3": (mp3(encoder=b"Lavf58.29"), song),
        "Tags.mp3": (mp3(id3=b"ID3\3\0\0\0\0\0\x14" + bytes(20), tail=id3v1), song),
        "APE.mp3": (mp3(tail=ape + id3v1), song),
        "APE without size.mp3": (mp3(fields=1, tail=ape), plain),
        "No table.mp3": (mp3(fields=3), song),
        "Junk before.mp3": (bytes(500) + mp3(), song),
        "Long.mp3": (mp3(frames=200), (576, 200 * 1152 - 1477, 901, 193 * len(FRAME))),
        "Other encoder.mp3": (mp3(encoder=b"XING     "), plain),
        "Unknown fields.mp3": (mp3(fields=31), plain),
        "Little padding.mp3": (mp3(end=528), plain),
        "Cut off.mp3": (mp3()[:-600], plain),
        "Cut after a frame.mp3": (mp3(frames=40)[: -3 * len(FRAME)], (0, 40 * 1152, 0, 0)),
        "Damaged tail.mp3": (mp3()[:-1000] + bytes(1000), plain),
        "Short.mp3": (mp3(frames=6), (0, 6 * 1152, 0, 0)),
        "Only padding.mp3": (mp3(frames=1), (0, 1152, 0, 0)),
        "No Xing.mp3": (FRAME * 12, (0, 0, 0, 0)),
        "iTunes.m4a": (aac(), itunes),
        "HE-AAC.m4a": (aac(rate=22050, scale=22050), itunes),
        "Edited.m4a": (aac(edit=1024), (0, ticks - 1024, 0, 0)),
        "Two edits.m4a": (aac(edit=1024, count=2), (0, 465 * RATE // 1000, 0, 0)),
        "Other scale.m4a": (aac(rate=22050), unpadded),
        "Coarse scale.m4a": (aac(scale=1000), (0, 20481 * RATE // 1000, 0, 0)),
        "Wrong sum.m4a": (aac(text=b" 00000000 00000840 00000205 0000000000000001"), unpadded),
        "Not hex.m4a": (aac(text=b" 00000000 0000084Z 00000205 0000000000004FBB"), unpadded),
        "Cut text.m4a": (aac(text=b" 00000000 00000840"), unpadded),
        "Empty text.m4a": (aac(text=b""), unpadded),
        "Other name.m4a": (aac(name=b"iTunNORM"), unpadded),
    }


def headers(root, run):
    music = root / "Music"
    music.mkdir(parents=True)
    db = root / "iPod_Control/iTunes/iTunesDB"
    files = cases()
    for name, (data, _) in files.items():
        (music / name).write_bytes(data)
    run(f"added={len(files)}", "skipped=0", "verified=1")
    data = db.read_bytes()
    found = rows(data)
    for name, (_, expected) in files.items():
        assert padding(data, found[name]) == expected, (name, padding(data, found[name]), expected)
    run(f"kept={len(files)}", "wrote=0")
    print("Encoder padding of MP3 and AAC files passed")


def put(path, data, clock=[1600000000]):
    """Writes a file with a time of its own: two of one second and size look the same."""
    clock[0] += 60
    path.write_bytes(data)
    os.utime(path, (clock[0], clock[0]))


def moves(root, run, library):
    """Songs without a sample count move by their duration, also without their marker."""
    old, new = root / "Music/Old", root / "Music/New"
    old.mkdir(parents=True)
    db = root / "iPod_Control/iTunes/iTunesDB"
    db.parent.mkdir(parents=True)
    db.write_bytes(library())
    put(old / "01.mp3", FRAME * 12)
    run("added=1", "verified=1")
    # The same name and size at 192 kbit/s is another song.
    (old / "01.mp3").unlink()
    new.mkdir()
    other = b"\xff\xfb\xb0\0" + bytes(622)
    put(new / "01.mp3", (other * 7).ljust(len(FRAME) * 12, b"\0"))
    run("added=1", "removed=1", "moved=0", "verified=1")
    # So is one with the same name, size and bit rate at 48 kHz.
    (new / "01.mp3").unlink()
    put(old / "01.mp3", (b"\xff\xfb\xb4\0" + bytes(572)) * 8 + bytes(len(FRAME) * 12 - 8 * 576))
    run("added=1", "removed=1", "moved=0", "verified=1")
    (old / "01.mp3").unlink()
    put(new / "01.mp3", (other * 7).ljust(len(FRAME) * 12, b"\0"))
    run("added=1", "removed=1", "moved=0", "verified=1")
    (new / "01.mp3").rename(old / "01.mp3")
    run("added=0", "moved=1", "verified=1")

    (old / "Song.mp3").write_bytes(mp3())
    run("added=1", "verified=1")
    estimate = (len(FRAME) * 12 * 8 // 192) * RATE // 1000
    marked = version4(db.read_bytes(), {"01.mp3": estimate, "Song.mp3": 12 * 1152})
    db.with_suffix(".rfs-old").write_bytes(marked)
    db.write_bytes(marked.replace(b"RFS1", bytes(4)))
    old.rename(root / "Music/Renamed")
    run("tracks=2", "moved=2", "added=0", "verified=1")
    run("wrote=0")
    print("Moves of songs without a sample count and of unmarked version 4 rows passed")


def version4(data, counts):
    """The same library as marker version 4 wrote it."""
    old = bytearray(data)
    for name, pos in rows(data).items():
        struct.pack_into("<H", old, pos + 0x258 + 4, 4)
        struct.pack_into("<I", old, pos + 0xB8, 0)
        struct.pack_into("<I", old, pos + 0xC8, 0)
        struct.pack_into("<I", old, pos + 0xF8, 0)
        if name in counts:
            struct.pack_into("<Q", old, pos + 0xBC, counts[name])
    return old


def upgrade(root, run, library, jpeg, tagged):
    """Play counts, ratings, covers and moves outlive the second reading of every song."""
    music = root / "Music"
    (music / "Mix").mkdir(parents=True)
    db = root / "iPod_Control/iTunes/iTunesDB"
    db.parent.mkdir(parents=True)
    db.write_bytes(library())
    art = root / "iPod_Control/Artwork"
    (music / "Mix/cover.jpg").write_bytes(jpeg)
    (music / "Mix/Folder.mp3").write_bytes(mp3())
    (music / "Mix/Embedded.mp3").write_bytes(tagged)
    (music / "Bare.mp3").write_bytes(mp3(frames=30))
    (music / "Moved.mp3").write_bytes(mp3(frames=40))
    (music / "Estimate.mp3").write_bytes(FRAME * 50)
    (music / "Song.m4a").write_bytes(aac(packets=90))
    run("added=6", "verified=1", "artwork=2/2")
    data = db.read_bytes()
    counts = {
        "Folder.mp3": 12 * 1152,
        "Bare.mp3": 30 * 1152,
        "Moved.mp3": 40 * 1152,
        "Embedded.mp3": 4 * 417 * 8 // 128 * RATE // 1000,
        "Estimate.mp3": 50 * 417 * 8 // 128 * RATE // 1000,
        "Song.m4a": 90 * 1024 * 1000 // RATE * RATE // 1000,
    }
    old = version4(data, counts)
    fields = ((0x10, 4), (0x1F, 1), (0x40, 0x1C), (0x70, 8), (0x7C, 8), (0x160, 4))

    def history(data):
        return {name: [data[pos + at : pos + at + size] for at, size in fields]
                for name, pos in rows(data).items()}

    for number, pos in enumerate(rows(old).values()):
        old[pos + 0x1F] = 20 * (number % 5 + 1)
        struct.pack_into("<2I", old, pos + 0x4C, 1000 + number, number + 7)
    pictures = {path.name: path.read_bytes() for path in art.iterdir()}
    db.write_bytes(old)
    (music / "Other").mkdir()
    for name in ("Moved.mp3", "Estimate.mp3", "Song.m4a"):
        (music / name).rename(music / "Other" / name)
    run("moved=3", "added=0", "removed=0", "verified=1", "artwork=0/0")
    data = db.read_bytes()
    found = rows(data)
    assert history(data) == history(bytes(old))
    assert all(data[pos + 0x258 + 4] == 6 for pos in found.values())
    assert padding(data, found["Moved.mp3"])[0] == 576
    assert padding(data, found["Song.m4a"])[0] == 2112
    assert {path.name: path.read_bytes() for path in art.iterdir()} == pictures
    run("kept=6", "wrote=0")
    print("Libraries from marker version 4 keep history, covers and moves")
