# SPDX-License-Identifier: GPL-3.0-only
"""Whole imports of folders on this computer: check_sync.py SDK"""

import os
import shutil
import struct
import subprocess
import sys
import tempfile
import unicodedata
import wave
from pathlib import Path

import check_writer

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent / "tests"))
import rescans  # noqa: E402

SOURCES = """test_sync.c sync.c lists.c match.c tree.c fat.c writes.c catalog.c records.c order.c row.c
writer.c install.c song.c tags.c id3.c comments.c genres.c mp3.c mp4.c pcm.c ../tests/firmware.c""".split()


def composed_pairs():
    """The canonical pairs with a mark from U+0300 to U+036F."""
    for code in range(0x80, 0xD800):
        parts = unicodedata.normalize("NFD", chr(code))
        base = unicodedata.normalize("NFC", parts[:-1])
        if (
            len(base) == 1
            and 0x300 <= ord(parts[-1]) <= 0x36F
            and unicodedata.normalize("NFC", parts) == chr(code)
        ):
            yield f"{{{ord(base)}, {ord(parts[-1])}, {code}}},\n"


def compile_host(root, sdk):
    (root / "composed.inc").write_text("".join(composed_pairs()))
    flags = [
        "-std=c11",
        "-Wall",
        "-Wextra",
        "-Werror",
        "-O1",
        "-g",
        "-fsanitize=address,undefined",
    ]
    flags += [
        "-Wno-address",
        "-Wno-extra",
    ]  # GCC: RV_OPTIONAL with functions that are always there
    include = [f"-I{root}", f"-I{Path(sdk).resolve()}", "-I../../codec"]
    command = [
        os.environ.get("CC", "cc"),
        *flags,
        "-fno-sanitize-recover=all",
        *include,
        *SOURCES,
    ]
    subprocess.run([*command, "-o", root / "sync"], cwd=HERE, check=True)
    return root / "sync"


def wav(path, bits=16, channels=2, rate=44100, frames=500):
    with wave.open(str(path), "wb") as file:
        file.setnchannels(channels)
        file.setsampwidth(bits // 8)
        file.setframerate(rate)
        file.writeframes(bytes(channels * (bits // 8) * frames))


def flac(path, channels=2):
    header = bytearray(34)
    struct.pack_into(
        ">Q", header, 10, (44100 << 44) | ((channels - 1) << 41) | (15 << 36) | 44100
    )
    path.write_bytes(b"fLaC\x80\0\0\x22" + header + bytes(8))


def mp3(path, title="", artist="", frames=4):
    def frame(name, text):
        data = b"\3" + text.encode()
        return name + struct.pack(">IH", len(data), 0) + data if text else b""

    tags = frame(b"TIT2", title) + frame(b"TPE1", artist)
    size = bytes((len(tags) >> shift) & 127 for shift in (21, 14, 7, 0))
    path.write_bytes(
        b"ID3\3\0\0" + size + tags + (b"\xff\xfb\x90\0" + bytes(413)) * frames
    )


class Volume:
    """A volume and its imports. Each one is followed by an import that lists
    every folder again: it must find nothing to do."""

    def __init__(self, exe, root):
        self.exe, self.root = exe, root
        self.tree = root.with_name(root.name + ".tree")
        self.db = root / "iPod_Control/iTunes/iTunesDB"
        self.db.parent.mkdir(parents=True)
        (root / "Reprise").mkdir()

    def call(self, code, env):
        env = {"UBSAN_OPTIONS": "print_stacktrace=1", **os.environ, **env}
        result = subprocess.run(
            [self.exe, self.root], env=env, text=True, capture_output=True
        )
        assert result.returncode == code, (
            result.returncode,
            result.stdout,
            result.stderr[-3000:],
        )
        self.fields = dict(
            field.split("=") for field in result.stdout.split(" | ")[0].split()
        )
        return result.stdout.strip()

    def run(self, *expected, fail=False, settled=True, **env):
        """expected: "added=2" as in the output."""
        output = self.call(2 if fail else 0, {"TREE": str(self.tree), **env})
        fields = output.split()
        for field in expected:
            if field != "verified=1":
                assert field in fields, (field, output, self.notes())
        assert not list(self.db.parent.glob("*.rfs-new")) and not list(
            self.db.parent.glob("*.rfs-rows")
        )
        if self.db.exists() and not fail:
            self.library = check_writer.parse(self.db.read_bytes())
        if not fail and settled and not env:
            before, notes = (
                self.db.read_bytes() if self.db.exists() else None,
                self.notes(),
            )
            again = self.call(0, {})
            assert "wrote=0" in again.split(), (output, again, notes, self.notes())
            assert before == (self.db.read_bytes() if self.db.exists() else None)
            (self.root / "notes.txt").write_text(notes)
        return output

    def notes(self):
        return (self.root / "notes.txt").read_text()

    def lists(self):
        """Every playlist as its name and the names of its files."""
        paths = {}
        for row in self.library[1]:
            paths[check_writer.word(row["head"], 16)] = row["text"][2].rsplit(":", 1)[1]
        found = [
            [
                (row["text"][1], [paths[item[0]] for item in row["items"]])
                for row in self.library[kind][1:]
            ]
            for kind in (2, 3)
        ]
        assert found[0] == found[1]
        return found[0]


# ---- Cases ----


def songs_and_history(new):
    v = new("songs")
    music = v.root / "Music"
    v.run("tracks=0", "wrote=0")
    assert not v.db.exists()
    music.mkdir()
    wav(music / "First.wav")
    flac(music / "Second.flac")
    (music / "Cover.gif").write_bytes(b"GIF")
    flac(music / "Refused.flac", channels=6)
    v.run("added=2", "skipped=1", "wrote=1", "again=0")
    assert (
        "ignored | Music/Cover.gif" in v.notes()
        and "skipped | Music/Refused.flac" in v.notes()
    )
    first = v.db.read_bytes()
    v.run("wrote=0", "reads=0", "tracks=2", TREE=str(v.tree))
    wav(music / "Third.wav")
    v.run("added=1", "tracks=3")
    assert v.db.with_suffix(".rfs-old").read_bytes() == first
    # Plays and ratings follow a song through a move, a change and a rename.
    plays = v.db.parent / "Play Counts"

    def played(count):
        entry = struct.pack("<7I", 3, 123, 0, 80, 0, 0, 0)
        plays.write_bytes(
            struct.pack("<4s3I", b"mhdp", 96, 28, count).ljust(96, b"\0")
            + entry * count
        )

    played(3)
    v.run("wrote=0", TREE=str(v.tree))
    assert plays.exists()
    (music / "Album").mkdir()
    (music / "First.wav").rename(music / "Album/First.wav")
    v.run("moved=1", "added=0", "removed=0", "reads=1")
    assert not plays.exists()
    row = next(r for r in v.library[1] if r["text"][2] == ":Music:Album:First.wav")
    assert row["head"][31] == 80 and check_writer.word(row["head"], 0x50) == 3
    wav(music / "Album/First.wav", rate=48000, frames=600)
    v.run("updated=1", "added=0")
    row = next(r for r in v.library[1] if r["text"][2] == ":Music:Album:First.wav")
    assert row["head"][31] == 80 and check_writer.word(row["head"], 0x3C) == 48000 << 16
    mp3(music / "Old name.mp3", "Title", "Artist")
    v.run("added=1")
    song = next(r for r in v.library[1] if r["text"][1] == "Title")["head"][0x70:0x78]
    (music / "Old name.mp3").rename(music / "New name.mp3")
    v.run("moved=1", "added=0", "removed=0")
    assert (
        next(r for r in v.library[1] if r["text"][1] == "Title")["head"][0x70:0x78]
        == song
    )
    # Two alike files say nothing about which song is which.
    for name in ("left", "right"):
        (music / name).mkdir()
        wav(music / name / "Same.wav")
    v.run("added=2")
    for name in ("left", "right"):
        (music / name / "Same.wav").unlink()
    wav(music / "Same.wav")
    v.run("added=1", "moved=0", "removed=2")
    # But a renamed folder above them does not mix them up.
    for name in ("left", "right"):
        (music / "Box" / name).mkdir(parents=True)
        wav(music / "Box" / name / "Same.wav")
        os.utime(music / "Box" / name / "Same.wav", (1700000000, 1700000000))
    v.run("added=2")
    (music / "Box").rename(music / "Case")
    v.run("moved=2", "added=0", "removed=0")
    # Case alone.
    (music / "Case").rename(music / "CASE")
    v.run("moved=2", "added=0")
    assert any(r["text"][2].startswith(":Music:CASE:") for r in v.library[1])
    saved = v.db.read_bytes()
    plays.write_bytes(b"bad")
    wav(music / "More.wav")
    v.run("wrote=0", fail=True)
    assert v.db.read_bytes() == saved and plays.read_bytes() == b"bad"
    plays.unlink()
    v.db.write_bytes(b"damaged")
    v.run("wrote=0", fail=True)
    assert v.db.read_bytes() == b"damaged"


def unread(new):
    v = new("unread")
    for name in "ABC":
        (v.root / "Music" / name).mkdir(parents=True)
    wav(v.root / "Music/A/One.wav")
    wav(v.root / "Music/B/Two.wav", rate=48000)
    wav(v.root / "Music/B/Three.wav", channels=1)
    v.run("added=3")
    (v.root / "Music/A/One.wav").rename(v.root / "Music/C/Renamed.wav")
    (v.root / "Music/B/Three.wav").unlink()
    # The unread file can be the missing song.
    v.run(
        "moved=0",
        "added=0",
        "removed=1",
        "skipped=1",
        "again=1",
        "tracks=2",
        FAIL_OPEN="C/Renamed.wav",
    )
    v.run("moved=0", "added=1", "removed=1")
    (v.root / "Music/C/Renamed.wav").rename(v.root / "Music/A/Again.wav")
    (v.root / "Music/B/Two.wav").unlink()
    v.run("removed=0", "wrote=0", "tracks=2", FAIL_DIR="Music/A")
    v.run("removed=2", "added=1", "tracks=1")
    v.run("wrote=0")
    wav(v.root / "Music/A/Other.wav")
    v.run("added=1", "tracks=2")
    # A listing that leaves out a file does not remove its song.
    v.tree.unlink()
    v.run("wrote=0", "removed=0", fail=True, HIDE="Other.wav")
    v.run("wrote=0", "tracks=2")
    saved = v.db.read_bytes()
    (v.root / "Music").rename(v.root / "Away")
    v.run("wrote=0", fail=True)
    (v.root / "Music").mkdir()
    v.run("wrote=0", fail=True)
    (v.root / "Music/Bad.mp3").write_bytes(b"bad")
    v.run("wrote=0", fail=True)
    assert v.db.read_bytes() == saved


def playlists(new):
    v = new("playlists")
    album = v.root / "Music/1. Reference library/Artist/Disc 1"
    lists = v.root / "Music/Playlists/Mixes"
    other = v.root / "Playlists/Mixes"
    for folder in (album, lists, other):
        folder.mkdir(parents=True)
    for name in ("First", "Second"):
        wav(album / f"{name}.wav")
    (album / "Local.m3u").write_text("./Second.wav\nFirst.wav\n")
    (lists / "Mix.m3u8").write_text(
        "\ufeff#EXTM3U\n..\\..\\1. Reference library\\Artist\\Disc 1\\First.wav\nMissing.wav\n"
    )
    (other / "Mix.m3u").write_text(
        "../../Music/1. Reference library/Artist/Disc 1/Second.wav\n"
        "1. Reference library/Artist/Disc 1/First.wav\n"
        "/<HDD0>/Music/1. Reference library/Artist/Disc 1/First.wav\n"
    )
    v.run("added=2", "playlists=3")
    first, second = "First.wav", "Second.wav"
    three = [
        ("Local", [second, first]),
        ("Mix", [first]),
        ("Mix", [second, first, first]),
    ]
    assert v.lists() == three
    assert "Missing.wav" in v.notes()
    # Nothing is read twice, and a song that turns up joins its playlist.
    v.run("wrote=0", TREE=str(v.tree))
    assert "Missing.wav" not in v.notes()
    wav(lists / "Missing.wav")
    v.run("added=1", "playlists=3")
    assert v.lists()[1] == ("Mix", [first, "Missing.wav"])
    (lists / "Missing.wav").unlink()
    v.run("removed=1")
    assert v.lists() == three
    (v.root / "Playlists").rename(v.root / "hidden")
    v.run("wrote=0", "playlists=3")
    wav(album / "Added.wav")
    v.run("added=1", "playlists=3")
    assert sorted(v.lists()) == sorted(three)
    (v.root / "hidden").rename(v.root / "Playlists")
    v.run("playlists=3", "removed=0")
    export, path = (
        other / "Export.m3u8",
        "Music/1. Reference library/Artist/Disc 1/First.wav",
    )
    export.write_text(
        f'{path}\n  "/{path}"\n/Volumes/Classic/{path}\n'
        + "C:\\Users\\Test\\" + path.replace("/", "\\") + "\n"
        + "file:///" + path.replace(" ", "%20") + f"\nfile://localhost/{path}\n"
        + f"https://host/{path}\nfile://host/{path}\n/../../{path}\nFirst.wav\n"
    )  # fmt: skip
    v.run("playlists=4")
    assert v.lists()[2] == ("Export", [first] * 6)
    stamp = export.stat().st_mtime_ns
    export.write_text(f"/{path}\n")
    os.utime(export, ns=(stamp, stamp))
    v.run("playlists=4", "added=0")
    assert v.lists()[2] == ("Export", [first])
    # An unreadable or empty one keeps what it had.
    export.write_text(f"#PLAYLIST:Named\n/{path}\n/{path}\n")
    v.run("playlists=4", "wrote=0", "again=1", FAIL_OPEN="Export")
    assert v.lists()[2] == ("Export", [first])
    v.run("playlists=4")
    assert v.lists()[2] == ("Named", [first, first])
    export.write_text("Gone.wav\n")
    v.run("playlists=4", "wrote=0")
    export.write_bytes(bytes(5000))
    v.run("playlists=4", "wrote=0")
    assert "contains NUL" in v.notes()
    export.unlink()
    (lists / "Mix.m3u8").unlink()
    v.run("playlists=2", "wrote=1")
    # A song that moves takes its place in a folder's playlist, not in a file's.
    mixes = v.root / "Playlists/Travel/Road Trip"
    mixes.mkdir(parents=True)
    for name in ("Third", "One", "Two"):
        wav(mixes / f"{name}.wav")
    wav(v.root / "Playlists/Loose.wav")
    v.run("added=4", "playlists=3")
    assert v.lists()[-1] == ("Road Trip", ["One.wav", "Third.wav", "Two.wav"])
    mixes = mixes.rename(mixes.with_name("Weekend"))
    v.run("moved=3", "playlists=3", "added=0")
    assert v.lists()[-1][0] == "Weekend"
    (mixes / "One.wav").unlink()
    v.run("removed=1", "playlists=3")
    assert v.lists()[-1] == ("Weekend", ["Third.wav", "Two.wav"])
    (mixes / "Explicit.m3u").write_text("WrongAlbum.wav\n")
    v.run("playlists=3", "wrote=0")
    (mixes / "Explicit.m3u").write_text("Third.wav\n")
    v.run("playlists=3", "wrote=1")
    assert v.lists()[-1] == ("Explicit", ["Third.wav"])
    (mixes / "Explicit.m3u").unlink()
    v.run("playlists=3", "wrote=1")
    assert v.lists()[-1] == ("Weekend", ["Third.wav", "Two.wav"])


def spellings(new):
    v = new("spellings")
    album = v.root / "Music" / "Cafe\u0301 \u65e5\u672c\u8a9e"
    album.mkdir(parents=True)
    wav(album / "\U0001f354.wav")
    wav(v.root / "Music" / "Caf\u00e9.wav")
    lists = v.root / "Playlists"
    lists.mkdir()
    name = unicodedata.normalize("NFC", album.name)
    (lists / "Mac.m3u8").write_text(f"/Music/{name}/\U0001f354.wav\n")
    (lists / "Old.m3u").write_bytes(b"#PLAYLIST:Caf\xe9\r../music/CAF\xc9.wav\r")
    (lists / "Halves.m3u8").write_bytes(
        b"\xef\xbb\xbf#PLAYLIST:Lunch \xed\xa0\xbc\xed\xbd\x94\r"
        + f"D:\\MUSIC\\{name}\\\U0001f354.WAV\r".encode()
    )
    (lists / "Big.m3u8").write_text(
        "#" + "x" * 8190 + "\n" + "../Music/Caf\u00e9.wav\r\n" * 22000
    )
    long = v.root / "Music" / ("A" * 120) / ("B" * 120)
    long.mkdir(parents=True)
    wav(long / "Track.wav")
    v.run("added=2", "playlists=4", "skipped=1")
    cafe, burger = "Caf\u00e9.wav", "\U0001f354.wav"
    assert v.lists() == [
        ("Big", [cafe] * 22000), ("Lunch \U0001f354", [burger]), ("Mac", [burger]), ("Caf\u00e9", [cafe]),
    ]  # fmt: skip
    (lists / "Big.m3u8").write_text("Added.wav\n" * 32769)
    wav(lists / "Added.wav")
    v.run("added=1", "playlists=4")
    assert v.lists()[0] == ("Big", [cafe] * 22000)


def other_programs(new):
    v = new("programs")
    music = v.root / "Music"
    music.mkdir()
    for name in ("One", "Two"):
        wav(music / f"{name}.wav")
    v.run("added=2")
    original = v.db.read_bytes()
    unmarked = original.replace(b"RFS1", bytes(4))
    v.db.write_bytes(unmarked)
    backup = v.db.with_suffix(".rfs-old")
    backup.unlink(missing_ok=True)
    v.run("tracks=2", "wrote=0", "foreign=0")
    music.rename(v.root / "Hidden")
    (v.root / "Music/New").mkdir(parents=True)
    for song in ("One", "Two"):
        (v.root / f"Hidden/{song}.wav").rename(v.root / f"Music/New/{song}.wav")
    # Without proof those songs belong to another program.
    other = bytearray(original)
    other[0x18] ^= 1
    for proof in (None, b"partial", unmarked, bytes(other)):
        v.db.write_bytes(unmarked)
        backup.write_bytes(proof) if proof else backup.unlink(missing_ok=True)
        v.run("tracks=4", "added=2", "removed=0", "foreign=2")
        assert [r["raw"] for r in v.library[1]][:2] == [
            r["raw"] for r in check_writer.parse(unmarked)[1]
        ]
    v.db.write_bytes(unmarked)
    backup.write_bytes(original)
    v.run("tracks=2", "moved=2", "added=0")
    ids = [
        [r["head"][0x70:0x78] for r in rows]
        for rows in (v.library[1], check_writer.parse(original)[1])
    ]
    assert ids[0] == ids[1] and v.db.read_bytes().count(b"RFS1") == 2


def updates(new):
    """A library of Folder Sync 0.1: its playlists have other IDs and no stamp."""
    v = new("updates")
    for folder in ("Music/Playlists/Mix", "Playlists"):
        (v.root / folder).mkdir(parents=True)
    for i in range(3):
        wav(v.root / f"Music/Playlists/Mix/{i}.wav", frames=500 + i)
    (v.root / "Playlists/One.m3u").write_text(
        "../Music/Playlists/Mix/1.wav\nMissing.wav\n"
    )
    v.run("added=3", "playlists=2")
    lists, songs = v.lists(), [row["raw"] for row in v.library[1]]

    def older():
        data = bytearray(v.db.read_bytes())
        at = 0
        while (at := data.find(b"mhyp", at + 4)) >= 0:
            if not data[at + 20]:
                struct.pack_into("<I", data, at + 24, 0)
                folder = b"M\0i\0x\0" in data[at : at + 220]
                struct.pack_into("<I", data, at + 28, 1000 + folder)
                data[at + 32 : at + 36] = b"2SFR" if folder else b"1SFR"
        v.db.write_bytes(data)
        v.tree.unlink(missing_ok=True)

    older()
    v.run("playlists=2", "added=0", "again=1", FAIL_OPEN="One.m3u")
    assert sorted(v.lists()) == sorted(lists)
    v.run("wrote=1", "playlists=2", "added=0", "updated=0", "moved=0", "reads=0")
    assert v.lists() == lists and [row["raw"] for row in v.library[1]] == songs
    # Without a folder for playlists at all, as for most people.
    older()
    (v.root / "Playlists/One.m3u").rename(v.root / "Music/One.m3u")
    (v.root / "Playlists").rmdir()
    (v.root / "Music/One.m3u").write_text("Playlists/Mix/1.wav\n")
    v.run("wrote=1", "playlists=2", "added=0")
    assert sorted(v.lists()) == sorted(lists)


def failures(exe, root):
    """Every call fails once, and the import ends at every step."""
    base = root / "failures"
    v = Volume(exe, base)
    for folder in ("Music/A", "Music/B", "Playlists/Mix"):
        (base / folder).mkdir(parents=True)
    for i in range(4):
        wav(base / f"Music/A/{i}.wav", frames=500 + i)
    mp3(base / "Music/B/Song.mp3", "Title", "Artist")
    (base / "Playlists/Some.m3u").write_text("../Music/A/1.wav\n../Music/A/2.wav\n")
    v.run("added=5", "playlists=1")
    (base / "Music/A/0.wav").rename(base / "Music/B/0.wav")
    (base / "Music/A/1.wav").unlink()
    (base / "Music/B/Song.mp3").rename(base / "Music/B/Other.mp3")
    wav(base / "Music/A/2.wav", rate=48000)
    wav(base / "Playlists/Mix/New.wav")
    (base / "Playlists/Some.m3u").write_text("../Music/A/3.wav\n../Music/B/0.wav\n\n")
    plays = base / "iPod_Control/iTunes/Play Counts"
    entry = struct.pack("<7I", 3, 123, 0, 80, 0, 0, 0)
    plays.write_bytes(
        struct.pack("<4s3I", b"mhdp", 96, 28, 5).ljust(96, b"\0") + entry * 5
    )
    before = v.db.read_bytes()
    counts = {"FAIL": 0, "STOP_AT": 0}
    for variable in counts:
        done = False
        while not done:
            counts[variable] += 1
            shutil.rmtree(root / "one", ignore_errors=True)
            shutil.copytree(base, root / "one")
            one = Volume.__new__(Volume)
            one.exe, one.root = exe, root / "one"
            one.tree, one.db = (
                root / "one.tree",
                root / "one/iPod_Control/iTunes/iTunesDB",
            )
            shutil.copyfile(v.tree, one.tree)
            env = {**os.environ, "TREE": str(one.tree), variable: str(counts[variable])}
            result = subprocess.run(
                [exe, one.root], env=env, text=True, capture_output=True
            )
            assert result.returncode in (0, 1, 2), result.stderr[-3000:]
            fields = dict(f.split("=") for f in result.stdout.split(" | ")[0].split())
            done = (
                int(fields["calls" if variable == "FAIL" else "steps"])
                < counts[variable]
            )
            data = (
                one.db.read_bytes()
                if one.db.exists()
                else one.db.with_suffix(".rfs-old").read_bytes()
            )
            assert fields["wrote"] == "1" or data == before, (
                variable,
                counts[variable],
                result.stdout,
            )
            # The next import does the rest, and no history is lost.
            first = f"{variable}={counts[variable]}: {result.stdout}{one.notes()}"
            try:
                one.run("tracks=5", "playlists=2")
            except AssertionError:
                print(first)
                raise
            rows = {r["text"][2].rsplit(":", 1)[1]: r["head"] for r in one.library[1]}
            assert sorted(rows) == ["0.wav", "2.wav", "3.wav", "New.wav", "Other.mp3"]
            for name in ("0.wav", "2.wav", "3.wav", "Other.mp3"):
                assert rows[name][31] == 80, (
                    variable,
                    counts[variable],
                    name,
                    result.stdout,
                )
            assert [(n, len(items)) for n, items in one.lists()] == [
                ("Mix", 1),
                ("Some", 2),
            ], (first, one.lists(), one.notes())
    print(
        f"Imports: {counts['FAIL'] - 1} failed calls and {counts['STOP_AT'] - 1} stops, no history lost"
    )


def main(root, sdk):
    exe = compile_host(root, sdk)

    def new(name):
        return Volume(exe, root / name)

    for case in (
        songs_and_history,
        unread,
        playlists,
        spellings,
        other_programs,
        updates,
    ):
        case(new)
        print(f"Imports: {case.__name__.replace('_', ' ')} passed", flush=True)
    failures(exe, root)
    for scenario in range(int(os.getenv("SCENARIOS", "2"))):
        v = new(f"cycles-{scenario}")

        def run(*expected, v=v, **env):
            return v.run(
                *expected, **({"TREE": str(v.tree)} if env.get("EJECT") else {})
            )

        rescans.cycles(v.root, run, wav, scenario, int(os.getenv("CYCLES", "6")))


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as tmp:
        main(Path(tmp), sys.argv[1])
