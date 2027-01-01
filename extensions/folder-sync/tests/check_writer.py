# SPDX-License-Identifier: GPL-3.0-only
"""Write libraries, read them back with a parser of their own, and fail every read and write once."""

import os
import random
import struct
import subprocess
import tempfile
from pathlib import Path

HERE = Path(__file__).parent
ENGINE = HERE.parent / "engine"
SOURCES = ("writer.c", "row.c", "records.c", "order.c", "tags.c", "id3.c", "comments.c", "genres.c")
SOURCES += ("mp3.c", "mp4.c", "pcm.c", "../tests/test_writer.c")
OURS, OUR_LIST = b"RFS1", b"1SFR"
LISTS = (3, 5, 4, 7, 18, 35, 36, 29, 30, 31)


def word(data, at):
    return struct.unpack_from("<I", data, at)[0]


def build(root):
    exe = root / "writer"
    flags = ["-std=gnu11", "-Wall", "-Wextra", "-Werror", "-O1", "-g", "-I."]
    flags += ["-fsanitize=address,undefined", "-fno-sanitize-recover=all"]
    subprocess.run([os.environ.get("CC", "cc"), *flags, *SOURCES, "-o", exe], cwd=ENGINE, check=True)
    return exe


# ---- Making files ----


def record(tag, size, fields=(), body=b"", count=0):
    head = bytearray(size)
    struct.pack_into("<4s3I", head, 0, tag, size, size + len(body), count)
    for at, value in fields:
        struct.pack_into("<I", head, at, value)
    return bytes(head) + body


def text(kind, value):
    data = value.encode("utf-16le")
    return record(b"mhod", 24, (), struct.pack("<4I", 1, len(data), 1, 0) + data, kind)


def song(number, path, title="", artist="", album="", extra=b"", ours=False, size=624, fields=()):
    texts = [(1, title), (4, artist), (3, album), (2, ":" + path.replace("/", ":"))]
    parts = [text(kind, value) for kind, value in texts if value] + ([extra] if extra else [])
    head = [(16, number), (0x70, number * 7), (0x74, 5), *fields]
    if ours:
        head += [(0x258, struct.unpack("<I", OURS)[0]), (0x25C, 0x380006)]
    return record(b"mhit", size, head, b"".join(parts), len(parts))


def album(number, name, by, representative=0):
    fields = [(16, number), (0x20, representative & 0xFFFFFFFF), (0x24, representative >> 32)]
    return record(b"mhia", 88, fields, text(200, name) + text(201, by), 2)


def item(track, number, group=0, parent=0):
    body = record(b"mhod", 24, (), struct.pack("<5I", number, 0, 0, 0, 0), 100)
    return record(b"mhip", 76, [(16, group), (20, number), (24, track), (32, parent)], body, 1)


def playlist(name, items, master=0, low=9, high=9, podcasts=0, extra=b""):
    fields = [(16, len(items)), (20, master), (28, low), (32, high), (40, 1 | podcasts << 16)]
    return record(b"mhyp", 108, fields, text(1, name) + extra + b"".join(items), 2 if extra else 1)


def section(kind, tag, rows):
    return record(b"mhsd", 96, (), record(tag, 92, [(8, len(rows))]) + b"".join(rows), kind)


def database(songs, albums, lists, podcasts=None, others=()):
    parts = [section(1, b"mhlt", songs), section(4, b"mhla", albums)]
    parts += [section(3, b"mhlp", podcasts if podcasts is not None else lists), section(2, b"mhlp", lists), *others]
    head = [(16, 0x30), (20, len(parts)), (0x24, 0x1234), (0x28, 0x5678), (0x58, 99)]
    data = bytearray(record(b"mhbd", 244, head, b"".join(parts)))
    return bytes(data)


# ---- Reading them back ----


def children(data, at, end, tag, count):
    rows = []
    for _ in range(count):
        assert data[at : at + 4] == tag, (tag, hex(at), data[at : at + 4])
        head, size = word(data, at + 4), word(data, at + 8)
        assert 12 <= head <= size <= end - at, (tag, hex(at))
        rows.append((at, at + head, at + size))
        at += size
    return rows, at


def strings(data, row, count):
    rows, end = children(data, row[1], row[2], b"mhod", count)
    found = {}
    for at, _, stop in rows:
        kind = word(data, at + 12)
        if (kind < 50 and kind != 17) or kind in (200, 201):
            assert word(data, at + 28) == stop - at - 40
            found[kind] = data[at + 40 : stop].decode("utf-16le")
        else:
            found[kind, word(data, at + 24)] = data[at:stop]
    return found, end


def parse(data):
    assert data[:4] == b"mhbd" and word(data, 8) == len(data)
    sections, end = children(data, word(data, 4), len(data), b"mhsd", word(data, 20))
    assert end == len(data)
    kinds = [word(data, at + 12) for at, _, _ in sections]
    assert len(set(kinds)) == len(kinds) and kinds[:4] == [1, 4, 3, 2]
    library = {"others": {}, "head": data[: word(data, 4)]}
    for kind, (at, body, stop) in zip(kinds, sections):
        if kind > 4:
            library["others"][kind] = data[at:stop]
            continue
        tag = {1: b"mhit", 4: b"mhia"}.get(kind, b"mhyp")
        rows, end = children(data, body + word(data, body + 4), stop, tag, word(data, body + 8))
        assert end == stop, (kind, hex(end), hex(stop))
        library[kind] = found = []
        for row in rows:
            values, at = strings(data, row, word(data, row[0] + 12))
            entry = {"head": data[row[0] : row[1]], "text": values, "raw": data[row[0] : row[2]]}
            if tag == b"mhyp":
                items, at = children(data, at, row[2], b"mhip", word(data, row[0] + 16))
                entry["items"] = [(word(data, i + 24), word(data, i + 20), word(data, i + 16)) for i, _, _ in items]
            assert at == row[2]
            found.append(entry)
    check(library)
    return library


def check(library):
    ids = [word(row["head"], 16) for row in library[1]]
    albums = [word(row["head"], 16) for row in library[4]]
    assert len(set(ids)) == len(ids) and 0 not in ids and len(set(albums)) == len(albums)
    used = {word(row["head"], 0x120) for row in library[1] if len(row["head"]) >= 0x124}
    assert used - {0} == set(albums)
    for row in library[1]:
        if row["head"][0x258:0x25C] == OURS:
            assert word(row["head"], 0x120) in albums
    for kind in (3, 2):
        master, *others = library[kind]
        assert master["head"][20] == 1 and [i[0] for i in master["items"]] == ids
        for name in LISTS if ids else ():
            order = master["text"][52, name]
            listed = struct.unpack_from(f"<{len(ids)}I", order, 72)
            assert sorted(listed) == list(range(len(ids))) and len(order) == 72 + 4 * len(ids)
        for letters in (value for key, value in master["text"].items() if isinstance(key, tuple) and key[0] == 53):
            at = 0
            for i in range(word(letters, 28)):
                _, start, count = struct.unpack_from("<III", letters, 40 + 12 * i)
                assert start == at and count
                at += count
            assert at == len(ids)
        for other in others:
            assert other["head"][20] == 0
            assert all(track in ids for track, _, group in other["items"] if not group)


# ---- Runs ----


class Bench:
    def __init__(self, root, exe):
        self.root, self.exe = root, exe

    def write(self, old, script, fail=0, good=True, **env):
        for name, data in (("old", old), ("script", script.encode())):
            (self.root / name).write_bytes(data) if data is not None else (self.root / name).unlink(missing_ok=True)
        args = [self.exe, self.root, *(self.root / name for name in ("old", "new", "script"))]
        run = subprocess.run(args, env={**os.environ, "FAIL": str(fail), **env}, capture_output=True, text=True)
        assert run.returncode in ((0,) if good else (0, 1, 2, 3)), run.stderr[-3000:]
        self.calls = int(run.stdout.split()[0]) if not run.returncode else 0
        self.report = run.stdout.strip()
        return parse((self.root / "new").read_bytes()) if not run.returncode and good else run.returncode


def offsets(data):
    at = data.index(b"mhlt")
    count, at = word(data, at + 8), at + word(data, at + 4)
    for _ in range(count):
        yield at
        at += word(data, at + 8)


def keep(data, skip=(), change=lambda i: "-\t-\t"):
    return "".join(f"keep\t{at}\t{change(i)}\n" for i, at in enumerate(offsets(data)) if i not in skip)


def mixed():
    chapters = record(b"mhod", 24, (), bytes(range(256)) * 200, 17)
    songs = [
        song(40, "iPod_Control/Music/F00/A.mp3", "Desktop", "B\u00e9la", "One", chapters, fields=[(0x120, 3)]),
        song(12, "Music/X/1.mp3", "\U0001f354 Burger", "Band", "Two", ours=True, fields=[(0x120, 8)]),
        song(30, "Music/X/2.mp3", "Second", "Band", "Two", ours=True, fields=[(0x120, 8)]),
        song(31, "iPod_Control/Music/F01/B.mp3", "Old " * 3000, "", "", size=0x9C),
        song(7, "Music/X/3.mp3", "Lost album", "Solo", "Three", ours=True, fields=[(0x120, 77)]),
    ]
    smart = record(b"mhod", 24, (), bytes(72), 50)
    lists = [
        playlist("My iPod", [item(n, n) for n in (40, 12, 30, 31, 7)], 1),
        playlist("Desktop mix", [item(31, 0), item(12, 0), item(40, 0), item(12, 0)]),
        playlist("Smart", [item(30, 90)], extra=smart),
        playlist("Ours", [item(12, 91), item(30, 92)], low=5, high=struct.unpack("<I", OUR_LIST)[0]),
        playlist("Ours too", [item(7, 93)], low=6, high=struct.unpack("<I", OUR_LIST)[0]),
    ]
    casts = [lists[0], playlist("Podcasts", [item(0, 60, 0x100), item(40, 61, 0, 60)], podcasts=1), *lists[3:]]
    albums = [album(3, "One", "B\u00e9la"), album(8, "Two", "Band"), album(9, "Gone", "Nobody")]
    others = [record(b"mhsd", 96, (), record(b"mhlp", 92), 5), record(b"mhsd", 96, (), record(b"mhli", 92), 8)]
    return database(songs, albums, lists, casts, others)


def updates(bench):
    old = mixed()
    same = bench.write(old, keep(old) + "same\t5\nsame\t6\n")
    before = [old[at : at + word(old, at + 8)] for at in offsets(old)]
    assert [row["raw"] for row in same[1]][:4] == before[:4]
    assert [row["text"][200] for row in same[4]] == ["One", "Two", "Three"]
    assert bench.write(old, keep(old), good=False, ALBUMS="0") == 3
    assert set(same["others"]) == {5, 8} and same["head"][0x58:0x6C] == bytes(20)
    names = ["My iPod", "Desktop mix", "Smart", "Ours", "Ours too"]
    assert [row["text"][1] for row in same[2]] == names
    assert [row["text"][1] for row in same[3]] == ["My iPod", "Podcasts", "Ours", "Ours too"]
    assert same[3][1]["raw"] == playlist("Podcasts", [item(0, 60, 0x100), item(40, 61, 0, 60)], podcasts=1)
    assert [track for track, _, _ in same[2][1]["items"]] == [31, 12, 40, 12]
    numbers = [number for row in same[2] for _, number, _ in row["items"]]
    assert 0 not in numbers and len(set(numbers)) == len(numbers)
    bench.write(old, keep(old) + "same\t5\nsame\t6\n")
    data = (bench.root / "new").read_bytes()
    again = bench.write(data, keep(data) + "same\t5\nsame\t6\n")
    assert [row["raw"] for row in again[1]] == [row["raw"] for row in same[1]]

    # Play counts for every song, a move, a cover, a song less and two playlists.
    def change(i):
        art = "55" if i == 2 else "-"
        path = "Music/Y/Long \u65e5\u672c \U0001f354 name.mp3" if i == 2 else ""
        return f"{art}\t2,900,30,60,1,800\t{path}"

    script = keep(old, {1}, change) + "list\t5\t44\tNew \u00e4\t0,1,1,3\nlist\t70\t1\tEmpty\t-\nsame\t6\nsame\t123\n"
    new = bench.write(old, script)
    calls = bench.calls
    moved = new[1][1]
    assert moved["text"][2] == ":Music:Y:Long \u65e5\u672c \U0001f354 name.mp3"
    assert word(moved["head"], 0x160) == 55 and moved["head"][0xA4] == 1
    for row in new[1]:
        assert (word(row["head"], 0x50), word(row["head"], 0x58), row["head"][31]) == (2, 900, 60)
        assert word(row["head"], 0x98) == 1
        assert len(row["head"]) < 0xA4 or (word(row["head"], 0x9C), word(row["head"], 0xA0)) == (1, 800)
    assert [row["text"][1] for row in new[2]] == ["My iPod", "Desktop mix", "Smart", "New \u00e4", "Empty", "Ours too"]
    assert [track for track, _, _ in new[2][1]["items"]] == [31, 40]
    assert [track for track, _, _ in new[2][3]["items"]] == [40, 30, 30, 7]
    assert word(new[2][3]["head"], 24) == 44
    for fail in range(1, calls + 1):
        assert bench.write(old, script, fail, good=False) in (1, 2), fail
    return old, script, calls


def damage(bench, old, script):
    random.seed(4)
    for _ in range(400):
        broken = bytearray(old)
        for _ in range(random.randrange(1, 4)):
            at = random.choice((random.randrange(len(old) // 4), random.randrange(len(old)))) & ~3
            value = random.choice((0, 1, 8, 24, 255, 65536, len(old), 2**31, 2**32 - 1, random.getrandbits(32)))
            struct.pack_into("<I", broken, at, value)
        if random.random() < 0.2:
            del broken[random.randrange(len(broken)) :]
        bench.write(bytes(broken), script, good=False)


def fresh(bench):
    empty = bench.write(None, "")
    assert not empty[1] and empty[2][0]["text"][1] == "iPod"
    # Two songs of one album and names whose letters add up to the same.
    names = [("B", "a"), ("C", "B"), ("b", "B"), ("B", "a")]
    script = ""
    for i, (name, by) in enumerate(names):
        frames = b"".join(
            tag + struct.pack(">IH", len(value) + 1, 0) + b"\0" + value.encode()
            for tag, value in ((b"TALB", name), (b"TPE1", by), (b"TRCK", str(9 - i)), (b"TCMP", str(int(i == 1))))
        )
        size = len(frames)
        head = b"ID3\3\0\0" + bytes([size >> 21 & 127, size >> 14 & 127, size >> 7 & 127, size & 127])
        path = bench.root / f"Music/{i}.mp3"
        path.parent.mkdir(exist_ok=True)
        path.write_bytes(head + frames + (b"\xff\xfb\x90\0" + bytes(413)) * 4)
        script += f"add\tMusic/{i}.mp3\t0\tMP3 \t5\t6\t0\t-\n"
    script += "list\t9\t8\tMix\t3,0\n"
    library = bench.write(None, script)
    assert [(row["text"][200], row["text"][201]) for row in library[4]] == names[:3]
    assert [row["text"][1] for row in library[1]] == ["0", "1", "2", "3"]
    assert [row["head"][0x1E] for row in library[1]] == [0, 1, 0, 0]
    assert [row["head"][0x1E] for row in library[4]] == [0, 1, 0]
    assert [track for track, _, _ in library[2][1]["items"]] == [4, 1]
    for fail in range(1, bench.calls + 1):
        assert bench.write(None, script, fail, good=False) == 1
    # The second import replaces a song and keeps its history.
    bench.write(None, script)
    data = bytearray((bench.root / "new").read_bytes())
    at = list(offsets(data))[1]
    data[at + 31] = 40
    struct.pack_into("<I", data, at + 0x50, 12)
    struct.pack_into("<3I", data, at + 0x98, 8, 3, 900)
    replaced = keep(data, {1, 2, 3}) + f"add\tMusic/1.mp3\t0\tMP3 \t7\t8\t0\t{at}\nsame\t9\n"
    data[at + 0x1E] = 0
    album_start = data.index(b"mhia", data.index(b"mhia") + 4)
    data[album_start + 0x1E] = 0
    rebuilt = bench.write(bytes(data), replaced)
    row = rebuilt[1][1]["head"]
    assert row[0x1E] == rebuilt[4][1]["head"][0x1E] == 1
    assert (word(row, 16), row[31], word(row, 0x50), word(row, 0x20), word(row, 0x68)) == (2, 40, 12, 7, 6)
    assert struct.unpack_from("<3I", row, 0x98) == (8, 3, 900)


def album_traversal(bench):
    def persistent(number):
        return (5 << 32) + number * 7

    songs = [
        song(i, f"Music/{title}.mp3", title, title, "Shared", extra=text(22, "Band"),
             fields=[(0x120, group), (0x2C, track)])
        for i, (title, group, track) in enumerate(
            [("A2", 1, 2), ("B1", 2, 1), ("A1", 1, 1), ("B2", 2, 2), ("A3", 1, 3)], 1)
    ]
    albums = [album(1, "Shared", "Band", persistent(1)), album(2, "Shared", "Band", persistent(4))]
    master = playlist("iPod", [item(i, i) for i in range(1, 6)], 1)
    old = database(songs, albums, [master])
    result = bench.write(old, keep(old))
    for section in (2, 3):
        order = struct.unpack_from("<5I", result[section][0]["text"][52, 36], 72)
        assert [result[1][idx]["text"][1] for idx in order] == ["A1", "A2", "A3", "B1", "B2"]
    assert [row["raw"] for row in result[4]] == albums
    result = bench.write(old, keep(old, {0}))
    assert struct.unpack_from("<Q", result[4][0]["head"], 0x20)[0] == persistent(3)
    assert result[4][1]["raw"] == albums[1]
    result = bench.write(old, keep(old, {0, 2, 4}))
    assert [row["raw"] for row in result[4]] == [albums[1]]


def large(bench, songs):
    rows = [
        song(i + 1, f"Music/{i // 12}/{i}.mp3", f"Recording {i * 7919 % songs:05} of a title", f"Artist {i // 120}",
             f"Album {i // 12}", ours=True, fields=[(0x120, i // 12 + 1), (0x2C, i % 12)])
        for i in range(songs)
    ]  # fmt: skip
    albums = [album(i + 1, f"Album {i}", f"Artist {i // 10}") for i in range((songs + 11) // 12)]
    old = database(rows, albums, [playlist("iPod", [item(1, 1)], 1)])
    new = bench.write(old, keep(old))
    titles = [row["text"][1] for row in new[1]]
    order = struct.unpack_from(f"<{songs}I", new[2][0]["text"][52, 3], 72)
    assert [titles[i] for i in order] == sorted(titles)
    return bench.report


def main(root):
    bench = Bench(root, build(root))
    fresh(bench)
    album_traversal(bench)
    old, script, calls = updates(bench)
    damage(bench, old, script)
    report = large(bench, 20000)
    print(f"Library writer: {calls} failed reads and writes, 400 damaged files, 20000 songs in {report}")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as tmp:
        main(Path(tmp))
