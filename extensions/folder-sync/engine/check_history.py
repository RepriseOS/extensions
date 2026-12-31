# SPDX-License-Identifier: GPL-3.0-only
"""Libraries of older releases, Sound Check, gapless playback and limits.

python3 check_history.py SDK [CASE ...]
"""

import struct
import sys
import tempfile
import traceback
from pathlib import Path

import check_sync
from check_sync import HERE, Volume, covered, png, wav

from fixtures import desktop_library, episode, library

sys.path.insert(0, str(HERE.parent / "tests"))
import gapless  # noqa: E402
import regressions  # noqa: E402
import sound_check  # noqa: E402


def adapter(volume):
    def run(*expected, fail=False, **env):
        fields = []
        for field in expected:
            name, _, value = field.partition("=")
            if name == "artwork":
                fields.append("covers=" + value.split("/")[0])
            elif name in ("tracks", "added", "moved", "removed", "skipped", "wrote", "playlists"):
                fields.append(field)
        return volume.run(*fields, fail=fail, **env)

    return run


def main(root, sdk, wanted):
    exe = check_sync.compile_host(root, sdk)
    jpeg = (HERE.parent / "tests/cover.jpg").read_bytes()
    sample = root / "tagged.mp3"
    covered(sample, png(8))
    cases = {
        "gapless.headers": lambda r, run: gapless.headers(r, run),
        "gapless.moves": lambda r, run: gapless.moves(r, run, library),
        "gapless.upgrade": lambda r, run: gapless.upgrade(r, run, library, jpeg, sample.read_bytes()),
        "sound.tags": lambda r, run: sound_check.tags(r, run),
        "sound.every_gain": lambda r, run: sound_check.every_gain(r, run),
        "sound.changes": lambda r, run: sound_check.changes(r, run, library, jpeg),
        "sound.lost_marker": lambda r, run: sound_check.lost_marker(r, run, library),
        "sound.ogg": lambda r, run: sound_check.ogg(r, run),
        "lists.playlist_tree": lambda r, run: regressions.playlist_tree(r, run, wav),
        "lists.lost_marker": lambda r, run: regressions.lost_marker(r, run, library, wav),
        "lists.counts": lambda r, run: regressions.production_counts(r, run, library, wav, episode),
        "lists.playlist_limit": lambda r, run: regressions.playlist_limit(r, run, wav),
        "lists.limits": lambda r, run: regressions.limits(r, run, wav),
    }
    cases |= {case.__name__: case for case in (videos, desktop, names)}
    failed = False
    for name, case in cases.items():
        if wanted and name not in wanted:
            continue
        folder = root / name
        try:
            case(folder, adapter(Lazy(exe, folder)))
        except Exception:
            print("FAILED", name)
            print("\n".join(traceback.format_exc().splitlines()[-7:])[:1800], flush=True)
            failed = True
    if failed:
        raise SystemExit(1)


def videos(root, run):
    db = root / "iPod_Control/iTunes/iTunesDB"
    show = root / "TV Shows/Example/Season 2"
    show.mkdir(parents=True)
    db.parent.mkdir(parents=True)
    before = bytearray(library())
    before[0x72:0xA0] = b"\1" * 46
    db.write_bytes(before)
    (show / "S02E03 Pilot.m4v").write_bytes(episode(66))
    (show / "S02E04 Refused.mp4").write_bytes(episode(100))
    run("added=1", "skipped=1")
    data = db.read_bytes()
    assert data[0x72:0xA0] == bytes(46)
    row = data[data.index(b"mhit") :]
    assert struct.unpack_from("<3I", row, 0xD0) == (0x40, 2, 3)
    for text in ("Pilot", "Example", "S02E03"):
        assert text.encode("utf-16le") in row, text
    # What another program set for it outlives a move. A song and an episode can go.
    data = bytearray(data)
    data[data.index(b"mhit") + 0x1F] = 60
    db.write_bytes(data)
    (root / "TV Shows/Example").rename(root / "TV Shows/Renamed")
    run("moved=1", "skipped=1")
    data = db.read_bytes()
    assert data[data.index(b"mhit") + 0x1F] == 60
    (root / "TV Shows/Renamed/Season 2/S02E03 Pilot.m4v").unlink()
    (root / "Music").mkdir()
    wav(root / "Music/Song.wav")
    run("removed=1", "added=1", "tracks=1")
    print("TV episodes passed")


def desktop(root, run):
    """Songs, lists and podcasts of a computer stay, with little memory too."""
    db = root / "iPod_Control/iTunes/iTunesDB"
    db.parent.mkdir(parents=True)
    (root / "Music").mkdir()
    db.write_bytes(library(podcast_group=True))
    for name in ("Left", "Right"):
        (root / "Music" / name).mkdir()
        wav(root / "Music" / name / "Song.wav")
    run("added=2")
    assert db.read_bytes().count(b"mhyp") == 3
    # One file cannot be two songs.
    for name in ("Left", "Right"):
        (root / "Music" / name / "Song.wav").unlink()
    wav(root / "Music/Song.wav")
    run("added=1", "removed=2", "moved=0")

    before = desktop_library(6000, 300)
    db.write_bytes(before)
    for i in range(1200):
        (root / "Music" / f"Long title of a song {i:04}.wav").hardlink_to(root / "Music/Song.wav")
    old = db.stat().st_size
    run("wrote=0", fail=True, MB="1")
    assert db.read_bytes() == before and old == len(before)
    run("added=1201", "tracks=7201", "foreign=0", MB="4")
    rows = {bytes(row) for row in regressions.tracks(db.read_bytes())}
    assert all(bytes(row) in rows for row in regressions.tracks(before))
    run("wrote=0", MB="3")
    print("Desktop libraries, podcasts and little memory passed")


def names(root, run):
    """Playlists of old programs and paths at the limits."""
    music = root / "Music"
    long, deep = music / ("A" * 200) / ("B" * 200), music / "/".join(["Disc"] * 33)
    for folder in (long, deep, music / "Blocked"):
        folder.mkdir(parents=True)
        wav(folder / "Track.wav")
    wav(music / "Caf\u00e9.wav")
    wav(music / "Blocked/\U0001f354.wav")
    (music / "Blocked/Lunch.m3u8").write_bytes(
        b"\xef\xbb\xbf#PLAYLIST:Lunch \xed\xa0\xbc\xed\xbd\x94\r"
        + "D:\\MUSIC\\blocked\\\U0001f354.WAV\r\U0001f354.wav".encode()
    )
    for i in range(150):
        (music / f"Old {i}.m3u").write_bytes(b"#PLAYLIST:Caf\xe9\rCAF\xc9.wav\r")
    large = music / "Big.m3u8"
    large.write_bytes(("#" + "x" * 8190 + "\n" + "./Caf\u00e9.wav\r\n" * 22000).encode())
    run("playlists=152")
    db = root / "iPod_Control/iTunes/iTunesDB"

    def entries():
        return sorted(struct.unpack_from("<I", p, 12)[0] for p in db.read_bytes().split(b"mhyp")[1:])

    songs = db.read_bytes().count(b"mhit")
    assert entries() == sorted([songs, 22000, 2, *[1] * 150] * 2)
    assert "Lunch \U0001f354".encode("utf-16le") in db.read_bytes()
    # One with too many entries stays as it was.
    large.write_bytes(b"Added.wav\n" * 32769)
    wav(music / "Added.wav")
    run("added=1", "playlists=152")
    assert entries().count(22000) == 2
    print("Old playlists, long paths and names passed")


class Lazy(Volume):
    """The old cases make their own folders."""

    def __init__(self, exe, root):
        self.exe, self.root = exe, root
        self.tree = root.with_name(root.name + ".tree")
        self.db = root / "iPod_Control/iTunes/iTunesDB"

    def run(self, *expected, **env):
        self.db.parent.mkdir(parents=True, exist_ok=True)
        (self.root / "Reprise").mkdir(exist_ok=True)
        self.tree.unlink(missing_ok=True)
        output = super().run(*expected, **env)
        logs = self.root / "Reprise/Logs/folder-sync"
        logs.mkdir(parents=True, exist_ok=True)
        absent = f"unmarked_absent={self.fields['foreign']} \n"
        (logs / f"{len(list(logs.iterdir())) + 1}.log").write_text(absent + self.notes())
        return output


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as tmp:
        main(Path(tmp), sys.argv[1], sys.argv[2:])
