# SPDX-License-Identifier: GPL-3.0-only
"""Sound Check values from ReplayGain, R128 and iTunNORM tags."""

import os
import struct

from gapless import aac, box, mp3, rows

NORM = " 000001F4 000003E8 00001000 00002000 00000000 00000000 00007FFF 00007FFF 00000000 00000000"
GAIN = "REPLAYGAIN_TRACK_GAIN"


def level(gain):
    return min(round(1000 * 10 ** (-gain / 10)), 65535)


def text(encoding, value):
    if encoding == "be-bom":
        return b"\xfe\xff" + value.encode("utf-16be")
    return value.encode({0: "latin-1", 1: "utf-16", 2: "utf-16be", 3: "utf-8"}[encoding])


def named(name, value, encoding=3, version=3, comment=False):
    """A TXXX or COMM frame."""
    byte = 1 if encoding == "be-bom" else encoding
    end = b"\0\0" if byte in (1, 2) else b"\0"
    body = bytes((byte,)) + b"eng" * comment + text(encoding, name) + end + text(encoding, value)
    if version == 2:
        return (b"COM" if comment else b"TXX") + len(body).to_bytes(3, "big") + body
    size = len(body)
    if version == 4:
        size = sum((size >> 7 * i & 127) << 8 * i for i in range(4))
    return (b"COMM" if comment else b"TXXX") + struct.pack(">IH", size, 0) + body


def id3(*frames, version=3):
    data = b"".join(frames)
    size = bytes(len(data) >> shift & 127 for shift in (21, 14, 7, 0))
    return b"ID3" + bytes((version, 0, 0)) + size + data


def song(*frames, version=3):
    return mp3(id3=id3(*frames, version=version))


def comments(*items):
    data = struct.pack("<I", 4) + b"test" + struct.pack("<I", len(items))
    for item in items:
        item = item if isinstance(item, bytes) else item.encode()
        data += struct.pack("<I", len(item)) + item
    return data


def flac(*items):
    info = bytearray(34)
    struct.pack_into(">HH", info, 0, 4096, 4096)
    struct.pack_into(">Q", info, 10, (44100 << 44) | (1 << 41) | (15 << 36) | 44100)
    data = comments(*items)
    return b"fLaC\0\0\0\x22" + info + b"\x84" + len(data).to_bytes(3, "big") + data + bytes(8)


def pages(packet, first, serial=7, segments=255):
    """A packet on as many Ogg pages as it needs."""
    lacing = [255] * (len(packet) // 255) + [len(packet) % 255]
    out, pos = b"", 0
    for number, start in enumerate(range(0, len(lacing), segments)):
        part = lacing[start : start + segments]
        flag = 2 if first else int(number > 0)
        out += b"OggS\0" + bytes((flag,)) + struct.pack("<qIII", 0, serial, number, 0)
        out += bytes((len(part),)) + bytes(part) + packet[pos : pos + sum(part)]
        pos += sum(part)
    return out


def opus(*items, segments=255, cut=0, serial=7):
    head = b"OpusHead" + struct.pack("<BBHIhB", 1, 2, 0, 48000, 512, 0)
    tags = pages(b"OpusTags" + comments(*items), False, serial, segments)
    return pages(head, True) + tags[: len(tags) - cut]


def vorbis(*items, setup=b""):
    head = b"\1vorbis" + bytes(23)
    return pages(head, True) + pages(b"\3vorbis" + comments(*items) + b"\1" + setup, False)


def wavpack(*items):
    data = b"".join(
        struct.pack("<II", len(value), 0) + key.encode() + b"\0" + value.encode() for key, value in items
    )
    footer = b"APETAGEX" + struct.pack("<IIII", 2000, len(data) + 32, len(items), 0) + bytes(8)
    return bytes(64) + data + footer


def comment(name, value):
    return box(
        b"----",
        box(b"mean", bytes(4) + b"com.apple.iTunes")
        + box(b"name", bytes(4) + name.encode())
        + box(b"data", struct.pack(">II", 1, 0) + value.encode()),
    )


def m4a(*items):
    """An AAC file with its iTunSMPB comment and more."""
    data = aac()
    more = b"".join(comment(*item) for item in items)
    if not more:
        return data
    # The comment list is the last box in every one of its parents.
    data = bytearray(data)
    for tag in (b"moov", b"udta", b"meta", b"ilst"):
        at = data.rindex(tag) - 4
        struct.pack_into(">I", data, at, struct.unpack_from(">I", data, at)[0] + len(more))
    return bytes(data) + more


def chunked(kind):
    tag = id3(named(GAIN, "-4.00 dB"))
    if kind == "wav":
        fmt = struct.pack("<HHIIHH", 1, 2, 44100, 176400, 4, 16)
        body = b"WAVEfmt " + struct.pack("<I", 16) + fmt
        body += b"data" + struct.pack("<I", 2000) + bytes(2000)
        body += b"id3 " + struct.pack("<I", len(tag)) + tag + bytes(len(tag) & 1)
        return b"RIFF" + struct.pack("<I", len(body)) + body
    rate = struct.pack(">HQ", 16383 + 15, 44100 << 48)
    body = b"AIFFCOMM" + struct.pack(">IHIH", 18, 2, 500, 16) + rate
    body += b"SSND" + struct.pack(">I", 2008) + bytes(2008)
    body += b"ID3 " + struct.pack(">I", len(tag)) + tag + bytes(len(tag) & 1)
    return b"FORM" + struct.pack(">I", len(body)) + body


def values(data):
    return {name: struct.unpack_from("<I", data, pos + 0x4C)[0] for name, pos in rows(data).items()}


def own(data):
    """The songs whose value Folder Sync wrote."""
    found = values(data)
    return {name for name, pos in rows(data).items()
            if found[name] and struct.unpack_from("<I", data, pos + 0x258 + 8)[0] == found[name]}


def cases():
    """Files by name with their Sound Check value."""
    gain = f"{GAIN}=-7.03 dB"
    picture = b"METADATA_BLOCK_PICTURE=" + b"A" * 300000
    norm = 1000
    files = {
        "Latin.mp3": (song(named(GAIN, "-7.03 dB", 0)), level(-7.03)),
        "UTF-16.mp3": (song(named(GAIN, "-7.03 dB", 1)), level(-7.03)),
        "UTF-16 big.mp3": (song(named(GAIN, "-7.03 dB", "be-bom")), level(-7.03)),
        "UTF-16BE.mp3": (song(named(GAIN, "-7.03 dB", 2, 4), version=4), level(-7.03)),
        "UTF-8.mp3": (song(named(GAIN, "-7.03 dB", 3, 4), version=4), level(-7.03)),
        "Version 2.mp3": (song(named(GAIN, "-7.03 dB", 0, 2), version=2), level(-7.03)),
        "Lower case.mp3": (song(named(GAIN.lower(), "+3.5 db")), level(3.5)),
        "No unit.mp3": (song(named(GAIN, "-0.004")), 1000),
        "Comma.mp3": (song(named(GAIN, "-6,02 dB")), level(-6.02)),
        "Whole.mp3": (song(named(GAIN, " 6 dB ")), level(6)),
        "Many places.mp3": (song(named(GAIN, "-7.030000 dB")), level(-7.03)),
        "Zero end.mp3": (song(named(GAIN, "-7.03 dB\0\0")), level(-7.03)),
        "Very loud.mp3": (song(named(GAIN, "-25.00 dB")), 65535),
        "Limit.mp3": (song(named(GAIN, "30.00 dB")), 1),
        "iTunes.mp3": (song(named("iTunNORM", NORM, 0, comment=True)), norm),
        "iTunes 2.mp3": (song(named("iTunNORM", NORM, 0, 2, True), version=2), norm),
        "Both.mp3": (song(named("iTunNORM", NORM, 0, comment=True), named(GAIN, "-7.03 dB")), level(-7.03)),
        "Damaged and iTunes.mp3": (song(named(GAIN, "loud"), named("iTunNORM", NORM, comment=True)), norm),
        "Other comment.mp3": (song(named("", NORM, comment=True)), 0),
        "Album only.mp3": (song(named("REPLAYGAIN_ALBUM_GAIN", "-7.03 dB")), 0),
        "R128.mp3": (song(named("R128_TRACK_GAIN", "-512")), 0),
        "Plain.mp3": (mp3(), 0),
        "Vorbis.flac": (flac("TITLE=Song", gain), level(-7.03)),
        "iTunes.flac": (flac("ITUNNORM=" + NORM), norm),
        "Plain.flac": (flac("TITLE=Song"), 0),
        "Vorbis.ogg": (vorbis(gain.lower()), level(-7.03)),
        "Shared page.ogg": (vorbis("A=B", setup=b"\5vorbis" + bytes(3000)), 0),
        "After a picture.ogg": (vorbis(picture, gain), level(-7.03)),
        "R128.opus": (opus("R128_TRACK_GAIN=-512"), level(3)),
        "R128 up.opus": (opus("R128_TRACK_GAIN=1280"), level(10)),
        "Two.opus": (opus(gain, "R128_TRACK_GAIN=-2560"), level(-5)),
        "Damaged R128.opus": (opus("R128_TRACK_GAIN=x", gain), level(-7.03)),
        "Absurd R128.opus": (opus("R128_TRACK_GAIN=32767", gain), level(-7.03)),
        "ReplayGain.opus": (opus(gain), level(-7.03)),
        "Picture.opus": (opus(picture, "R128_TRACK_GAIN=-512"), level(3)),
        "Small pages.opus": (opus(picture, "R128_TRACK_GAIN=-512", segments=16), level(3)),
        "One segment.opus": (opus("A=" + "B" * 900, "R128_TRACK_GAIN=-512", segments=1), level(3)),
        "Cut.opus": (opus("R128_TRACK_GAIN=-512", cut=3), 0),
        "Other stream.opus": (opus("R128_TRACK_GAIN=-512", serial=8), 0),
        "APE.wv": (wavpack(("Title", "Song"), ("replaygain_track_gain", "-7.03 dB")), level(-7.03)),
        "Freeform.m4a": (m4a((GAIN.lower(), "-7.03 dB")), level(-7.03)),
        "iTunes.m4a": (m4a(("iTunNORM", NORM)), norm),
        "Both.m4a": (m4a(("iTunNORM", NORM), (GAIN, "-7.03 dB")), level(-7.03)),
        "Damaged and iTunes.m4a": (m4a((GAIN, "loud"), ("iTunNORM", NORM)), norm),
        "Plain.m4a": (m4a(), 0),
        "Empty.m4a": (m4a((GAIN, "")), 0),
        "Chunk.wav": (chunked("wav"), level(-4)),
        "Chunk.aiff": (chunked("aiff"), level(-4)),
    }
    bad = ("", " ", "dB", "-", ".", "- 7 dB", "nan", "-inf dB", "1e1", "1.2.3 dB", "-7.03 dBx", "-30.01 dB",
           "64.82 dB", "99999999999999999999", "-7 LU")
    for number, value in enumerate(bad):
        files[f"Bad {number}.mp3"] = (song(named(GAIN, value)), 0)
    broken = ("", " ", " 000001F4", " 000001F4 xyz", " 000001FG 000003E8", " 00000000 00000000",
              " FFFFFFFF FFFFFFFF", " 000F4241 00000001")
    for number, value in enumerate(broken):
        files[f"Norm {number}.mp3"] = (song(named("iTunNORM", value, comment=True)), 0)
    whole = named(GAIN, "-7.03 dB")
    for cut in range(1, len(whole) - 10):
        # The frame claims all its bytes, the tag ends early.
        files[f"Cut {cut:02}.mp3"] = (mp3(id3=id3(whole[:-cut])), 0)
    unnamed = b"TXXX" + struct.pack(">IH", 6, 0) + b"\3REPLA"
    files["No text.mp3"] = (song(unnamed, whole), level(-7.03))
    return files


def tags(root, run):
    music = root / "Music"
    music.mkdir(parents=True)
    db = root / "iPod_Control/iTunes/iTunesDB"
    files = cases()
    for name, (data, _) in files.items():
        (music / name).write_bytes(data)
    run(f"added={len(files)}", "skipped=0", "verified=1")
    data = db.read_bytes()
    found = values(data)
    for name, (_, expected) in files.items():
        assert found[name] == expected, (name, found[name], expected)
    assert own(data) == {name for name, (_, expected) in files.items() if expected}
    # The gapless comment still counts next to the others.
    for name in ("Freeform.m4a", "Both.m4a", "Plain.m4a"):
        assert struct.unpack_from("<I", data, rows(data)[name] + 0xB8)[0] == 2112
    run(f"kept={len(files)}", "wrote=0")
    print("Sound Check values from ReplayGain, R128 and iTunNORM passed")


def every_gain(root, run):
    """All gains in range, every 0.07 dB, against floating point."""
    music = root / "Music"
    music.mkdir(parents=True)
    db = root / "iPod_Control/iTunes/iTunesDB"
    gains = range(-3000, 3001, 7)
    for gain in gains:
        (music / f"{gain}.flac").write_bytes(flac(f"{GAIN}={gain / 100:+.2f} dB"))
    run(f"added={len(gains)}", "verified=1")
    found = values(db.read_bytes())
    for gain in gains:
        assert abs(found[f"{gain}.flac"] - level(gain / 100)) <= (gain < -1500), gain
    print("Sound Check conversion passed")


def changes(root, run, library, jpeg):
    """Values from iTunes stay, values from tags follow the file, older libraries keep their history."""
    music = root / "Music"
    music.mkdir(parents=True)
    db = root / "iPod_Control/iTunes/iTunesDB"
    db.parent.mkdir(parents=True)
    db.write_bytes(library())
    art = root / "iPod_Control/Artwork"
    (music / "cover.jpg").write_bytes(jpeg)
    names = ("Tagged.mp3", "iTunes.mp3", "Plain.mp3")
    tagged = song(named(GAIN, "-7.03 dB"))
    for name in names:
        (music / name).write_bytes(mp3() if name == "Plain.mp3" else tagged)
    run("added=3", "verified=1", "artwork=1/1")
    fields = ((0x10, 4), (0x1F, 1), (0x50, 12), (0x70, 8), (0x7C, 8), (0x160, 4))

    def history(data):
        return {name: [data[pos + at : pos + at + size] for at, size in fields]
                for name, pos in rows(data).items()}

    pictures = {path.name: path.read_bytes() for path in art.iterdir()}
    for version in (4, 5):
        old = bytearray(db.read_bytes())
        for number, (name, pos) in enumerate(sorted(rows(old).items())):
            struct.pack_into("<H", old, pos + 0x258 + 4, version)
            struct.pack_into("<I", old, pos + 0x258 + 8, 1700000000)
            struct.pack_into("<I", old, pos + 0x4C, 1234 if name == "iTunes.mp3" else 0)
            old[pos + 0x1F] = 20 * (number + version - 3)
            struct.pack_into("<I", old, pos + 0x50, number + version)
        db.write_bytes(old)
        run("added=0", "removed=0", "verified=1", "artwork=0/0")
        data = db.read_bytes()
        assert values(data) == {"Tagged.mp3": level(-7.03), "iTunes.mp3": 1234, "Plain.mp3": 0}
        assert own(data) == {"Tagged.mp3"}
        assert history(data) == history(bytes(old))
        assert {path.name: path.read_bytes() for path in art.iterdir()} == pictures
        run("kept=3", "wrote=0")

    # A pad of another size makes each file a changed one.
    for number, value in enumerate(("+2.00 dB", "loud", "-1.00 dB")):
        for name in names:
            (music / name).write_bytes(song(named(GAIN, value), named("PAD", "x" * (40 + number))))
        run("added=0", "removed=0", "verified=1")
        expected = {"+2.00 dB": level(2), "loud": 0, "-1.00 dB": level(-1)}[value]
        data = db.read_bytes()
        assert values(data) == {"Tagged.mp3": expected, "iTunes.mp3": 1234, "Plain.mp3": expected}
        assert "iTunes.mp3" not in own(data)
    assert struct.unpack_from("<I", data, rows(data)["iTunes.mp3"] + 0x50)[0] > 0

    # A move keeps both kinds.
    (music / "Moved").mkdir()
    for name in names:
        (music / name).rename(music / "Moved" / name)
    run("moved=3", "added=0", "verified=1")
    data = db.read_bytes()
    assert values(data) == {"Tagged.mp3": level(-1), "iTunes.mp3": 1234, "Plain.mp3": level(-1)}
    assert own(data) == {"Tagged.mp3", "Plain.mp3"}

    # A value iTunes changed stays, also while our marker is intact.
    data = bytearray(data)
    struct.pack_into("<I", data, rows(data)["Tagged.mp3"] + 0x4C, 777)
    db.write_bytes(data)
    for value in ("-3.00 dB", "-4.00 dB"):
        for name in names:
            (music / "Moved" / name).write_bytes(song(named(GAIN, value), named("PAD", "y" * len(value) * 9)))
            os.utime(music / "Moved" / name, (1600000000 + int(value[1]) * 10,) * 2)
        run("added=0", "removed=0", "verified=1")
        found = values(db.read_bytes())
        assert found == {"Tagged.mp3": 777, "iTunes.mp3": 1234, "Plain.mp3": level(float(value[:5]))}
    print("Sound Check values from iTunes, changed tags, moves and older libraries passed")


def lost_marker(root, run, library):
    """A song found again through the last library keeps the origin of its value."""
    music = root / "Music"
    (music / "Old").mkdir(parents=True)
    db = root / "iPod_Control/iTunes/iTunesDB"
    db.parent.mkdir(parents=True)
    db.write_bytes(library())
    names = ("Ours.mp3", "iTunes.mp3", "Plain.mp3")
    for number, name in enumerate(names):
        tag = () if name == "Plain.mp3" else (named(GAIN, "-7.03 dB"), named("PAD", "x" * number))
        (music / "Old" / name).write_bytes(song(*tag))
    run("added=3", "verified=1")
    original = db.read_bytes()
    for version in (5, 6):
        for size in (4, 16):
            old = bytearray(original)
            struct.pack_into("<I", old, rows(old)["iTunes.mp3"] + 0x4C, 1234)
            for pos in rows(old).values():
                struct.pack_into("<H", old, pos + 0x258 + 4, version)
                if version == 5:
                    struct.pack_into("<I", old, pos + 0x258 + 8, 1700000000)
            cleared = bytearray(old)
            for pos in rows(old).values():
                cleared[pos + 0x258 : pos + 0x258 + size] = bytes(size)
            db.with_suffix(".rfs-old").write_bytes(old)
            db.write_bytes(cleared)
            (music / "Old").rename(music / "New")
            run("tracks=3", "moved=3", "added=0", "verified=1")
            data = db.read_bytes()
            assert values(data) == {"Ours.mp3": level(-7.03), "iTunes.mp3": 1234, "Plain.mp3": 0}
            assert own(data) == ({"Ours.mp3"} if version == 6 else set())
            run("wrote=0")
            (music / "New").rename(music / "Old")
    print("Sound Check values of songs with a lost marker passed")


def ogg(root, run):
    """Tags after a long comment, comment sizes around the limit and failed reads."""
    music = root / "Music"
    music.mkdir(parents=True)
    db = root / "iPod_Control/iTunes/iTunesDB"
    tail = ("TITLE=Real title", "ALBUM=Real album", "R128_TRACK_GAIN=-512")
    sizes = (0, 253, 4090, *range(16376, 16392), 65000, 200000)
    for size in sizes:
        (music / f"{size}.opus").write_bytes(opus("X=" + "p" * size, *tail))
    run(f"added={len(sizes)}", "verified=1", MB="4")
    data = db.read_bytes()
    assert set(values(data).values()) == {level(3)}
    assert data.count("Real title".encode("utf-16le")) == len(sizes)
    for path in music.iterdir():
        path.unlink()

    path = music / "Song.opus"
    path.write_bytes(opus("X=" + "p" * 210000, *tail))
    run("added=1", "verified=1")
    before = db.read_bytes()
    path.write_bytes(opus("X=" + "p" * 210050, "TITLE=New title", *tail[1:]))
    for offset in (0, 16384, 65536, 196608):
        run("skipped=1", "kept=1", "updated=0", SONG_READ_FAIL=str(offset))
        assert values(db.read_bytes()) == values(before)
        assert "Real title".encode("utf-16le") in db.read_bytes()
    run("updated=1", "verified=1")
    assert "New title".encode("utf-16le") in db.read_bytes()
    print("Long Ogg comments and failed reads passed")
