# SPDX-License-Identifier: GPL-3.0-only
"""Exercise the actual database writer with temporary, synthetic libraries."""

import os
import shutil
import struct
import subprocess
import sys
import tempfile
import unicodedata
import wave
import zlib
from pathlib import Path

import gapless
import regressions
import rescans
import sound_check
from regressions import SyncLog

extension = Path(__file__).resolve().parents[1]


def record(tag, size, *fields):
    data = bytearray(size)
    struct.pack_into("<4sI" + "I" * len(fields), data, 0, tag, size, *fields)
    return data


def section(kind, body):
    return record(b"mhsd", 96, 96 + len(body), kind) + body


def library(podcast_group=False):
    tracks = section(1, record(b"mhlt", 92, 0))
    albums = section(4, record(b"mhla", 92, 0))
    lists = record(b"mhlp", 92, 1) + record(b"mhyp", 108, 108, 0, 0, 1)
    grouped = bytearray(lists)
    if podcast_group:
        struct.pack_into("<I", grouped, 8, 2)
        playlist = record(b"mhyp", 108, 108 + 76, 0, 1)
        struct.pack_into("<H", playlist, 0x2A, 1)
        grouped += playlist + record(b"mhip", 76, 76, 0, 0x100, 1, 0)
    data = tracks + albums + section(2, lists) + section(3, grouped)
    return record(b"mhbd", 244, len(data) + 244, 0, 0x19, 4) + data


def composed_pairs():
    """The canonical pairs with a mark from U+0300 to U+036F, as C initialisers."""
    lines = []
    for code in range(0x80, 0xD800):
        parts = unicodedata.normalize("NFD", chr(code))
        base = unicodedata.normalize("NFC", parts[:-1])
        if len(base) == 1 and 0x300 <= ord(parts[-1]) <= 0x36F:
            if unicodedata.normalize("NFC", parts) == chr(code):
                lines.append(f"{{{ord(base)}, {ord(parts[-1])}, {code}}},\n")
    return "".join(lines)


def wav(path, bits=16, channels=2, rate=44100):
    with wave.open(str(path), "wb") as file:
        file.setnchannels(channels)
        file.setsampwidth(bits // 8)
        file.setframerate(rate)
        file.writeframes(bytes(channels * (bits // 8) * 500))


def flac(path, channels=2):
    header = bytearray(34)
    struct.pack_into(">HH", header, 0, 4096, 4096)
    struct.pack_into(
        ">Q", header, 10, (44100 << 44) | ((channels - 1) << 41) | (15 << 36) | 44100
    )
    path.write_bytes(b"fLaC\x80\0\0\x22" + header + bytes(8))


def alac(path, bits=16, channels=2, rate=44100):
    def atom(tag, body):
        return struct.pack(">I4s", 8 + len(body), tag) + body

    cookie = bytearray(28)
    cookie[9], cookie[13] = bits, channels
    struct.pack_into(">I", cookie, 24, rate)
    entry = atom(b"alac", bytes(28) + atom(b"alac", cookie))
    stsd = atom(b"stsd", struct.pack(">II", 0, 1) + entry)
    mvhd = atom(b"mvhd", bytes(12) + struct.pack(">III", rate, rate, 0))
    path.write_bytes(atom(b"moov", mvhd + stsd))


def desktop_library(count, padding):
    tracks = record(b"mhlt", 92, count)
    for i in range(1, count + 1):
        strings = bytearray()
        for kind, value in (
            (1, f"Song {i:05}"),
            (8, "a" * padding),
            (2, f":iPod_Control:Music:F00:{i:05}.mp3"),
        ):
            text = value.encode("utf-16le")
            strings += record(b"mhod", 24, 40 + len(text), kind)
            strings += struct.pack("<4I", 1, len(text), 1, 0) + text
        row = record(b"mhit", 624, 624 + len(strings), 3, i)
        struct.pack_into("<Q", row, 0x70, i + 100)
        tracks += row + strings
    base = library()
    result = base[:244] + section(1, tracks) + base[244 + 96 + 92 :]
    struct.pack_into("<I", result, 8, len(result))
    return result


def listed_library(count, items, size):
    """A desktop library whose master playlist lists its first tracks without item IDs."""
    data = desktop_library(count, 1)
    rows = b"".join(
        bytes(record(b"mhip", 76, size, 1, 0, 0, i + 1)) + bytes(size - 76) for i in range(items)
    )
    out = data[:244]
    pos = 244
    while pos < len(data):
        length, kind = struct.unpack_from("<II", data, pos + 8)
        part = bytearray(data[pos : pos + length])
        if kind in (2, 3):
            struct.pack_into("<I", part, 8, length + len(rows))
            struct.pack_into("<I", part, 96 + 92 + 8, 108 + len(rows))
            struct.pack_into("<I", part, 96 + 92 + 16, items)
            part += rows
        out += part
        pos += length
    out = bytearray(out)
    struct.pack_into("<I", out, 8, len(out))
    return out


def red_png(side):
    def chunk(tag, data):
        return (
            struct.pack(">I", len(data))
            + tag
            + data
            + struct.pack(">I", zlib.crc32(tag + data))
        )

    header = struct.pack(">2I5B", side, side, 8, 2, 0, 0, 0)
    data = zlib.compress((b"\0" + b"\xff\0\0" * side) * side)
    return (
        b"\x89PNG\r\n\x1a\n"
        + chunk(b"IHDR", header)
        + chunk(b"IDAT", data[:100])
        + chunk(b"IDAT", data[100:])
        + chunk(b"IEND", b"")
    )


def tagged_mp3(picture):
    def frame(name, data):
        return name + struct.pack(">IH", len(data), 0) + data

    tags = frame(b"APIC", b"\0image/jpeg\0\3\0" + picture) + frame(
        b"TIT2", b"\3After picture"
    )
    length = bytes((len(tags) >> shift) & 127 for shift in (21, 14, 7, 0))
    return b"ID3\3\0\0" + length + tags + (b"\xff\xfb\x90\0" + bytes(413)) * 4


def run(*expected, fail=False, **env):
    result = subprocess.run(
        [exe, root], env={**os.environ, **env}, text=True, stdout=subprocess.PIPE
    )
    assert result.returncode == int(fail), (result.returncode, result.stdout)
    for field in expected:
        assert field in result.stdout.split(), (field, result.stdout)
    return result.stdout.strip()


def check_verifier(db):
    original = db.read_bytes()

    def reject(position, value, reason, offset):
        data = bytearray(original)
        struct.pack_into("<I", data, position, value)
        db.write_bytes(data)
        message = run(fail=True, VERIFY_ONLY="1")
        assert message.endswith(f"verify: {reason} at 0x{offset:x}"), message

    album = original.index(b"mhia")
    track = original.index(b"mhit")
    metadata = original.index(b"mhod", track)
    playlist = original.index(b"mhyp")
    item = original.index(b"mhip", playlist)
    cursor = playlist + struct.unpack_from("<I", original, playlist + 4)[0]
    records = {}
    while cursor < item:
        assert original[cursor : cursor + 4] == b"mhod"
        size, kind = struct.unpack_from("<II", original, cursor + 8)
        assert size >= 24
        records.setdefault(kind, cursor)
        cursor += size
    sort_index = records[52]
    try:
        run(VERIFY_ONLY="1", SIGNED_IMAGE="1")
        reject(4, 0, "header length", 4)
        reject(album + 16, 0, "album id 0", album)
        reject(track + 16, 0, "track id 0", track)
        reject(track + 0x120, 0, "album id not in the album list", track)
        reject(metadata + 28, 0xFFFFFFFF, "string length", metadata)
        reject(playlist + 4, 8, "playlist header length", playlist)
        reject(sort_index + 8, 24, "sort index size", sort_index)
        reject(records[53] + 8, 24, "letter table size", records[53])
        reject(sort_index + 72, 2, "sort index not a permutation", sort_index)
        reject(item + 24, 0, "master item out of step with the track list", item)
        reject(playlist + 16, 0xFFFFFFFF, "out of memory", 0)
    finally:
        db.write_bytes(original)
    print("Verifier diagnostics and record offsets passed")


with tempfile.TemporaryDirectory(prefix="folder-sync-") as tmp:
    root = Path(tmp)
    exe = root / "host"
    sdk = (
        Path(sys.argv[1])
        if len(sys.argv) > 1
        else extension.parents[2] / "repriseos/rvx-sdk"
    )
    subprocess.run([sys.executable, extension / "engine/check_tags.py"], check=True)
    subprocess.run([sys.executable, extension / "engine/check_writer.py"], check=True)
    subprocess.run([sys.executable, extension / "engine/check_order.py"], check=True)
    subprocess.run([sys.executable, extension / "engine/check_install.py", sdk], check=True)
    subprocess.run([sys.executable, extension / "engine/check_picture.py", sdk], check=True)
    subprocess.run([sys.executable, extension / "engine/check_sync.py", sdk], check=True)
    subprocess.run([sys.executable, extension / "engine/check_history.py", sdk], check=True)
    if shutil.which("mformat"):
        for check in ("check_fat.py", "check_tree.py"):
            subprocess.run([sys.executable, extension / "engine" / check, sdk], check=True)
    else:
        print("The FAT32 folder reader needs mtools for its checks: skipped")
    flac_src = extension.parent / "flac"
    wav_src = extension.parent / "hires-wav"
    compiler = [
        os.environ.get("CC", "cc"),
        "-std=c11",
        "-O1",
        "-g",
        "-Wall",
        "-Wextra",
        "-Werror",
        "-fsanitize=address,undefined",
        "-fno-sanitize-recover=all",
        "-DFOLDERSYNC_HOST_TEST",
        "-ffunction-sections",
        "-Wl,-dead_strip" if sys.platform == "darwin" else "-Wl,--gc-sections",
        f"-I{sdk}",
        f"-I{root}",
    ]
    (root / "composed.inc").write_text(composed_pairs())
    volume = root / "volume"
    subprocess.run([*compiler, extension / "tests/volume.c", "-o", volume], check=True)
    subprocess.run([volume], check=True)
    print("Folder Sync HFS+ and FAT32 volume checks passed")

    small_batches = root / "host-small-batches"
    builds = []
    for target, flags in ((exe, []), (small_batches, ["-DCOVER_BATCH=2"])):
        builds.append(subprocess.Popen(
            [
                *compiler,
                *flags,
                f"-I{extension.parent / 'codec'}",
                f"-I{flac_src}",
                f"-iquote{flac_src / 'include'}",
                f"-I{flac_src / 'libffmpegFLAC'}",
                f"-I{wav_src}",
                flac_src / "flac.c",
                wav_src / "wav.c",
                *sorted((extension / "libsync").rglob("*.c")),
                *sorted((extension / "artwork").glob("*.c")),
                extension / "jpeg/tjpgd.c",
                extension / "tests/host.c",
                extension / "tests/firmware.c",
                "-lz",
                "-o",
                target,
            ]
        ))
    arena = root / "arena"
    builds.append(subprocess.Popen(
        [*compiler, f"-I{extension}", *sorted((extension / "libsync").glob("*.c")),
         *sorted((extension / "libsync/audio").glob("*.c")), *sorted((extension / "artwork").glob("*.c")),
         extension / "jpeg/tjpgd.c", extension / "tests/arena.c", extension / "tests/firmware.c", "-lz", "-o", arena]
    ))
    for build in builds:
        assert build.wait() == 0, build.args

    # Every arena from the smallest: long items, short ones and a master without most tracks.
    for count, items, size in ((67, 67, 180), (67, 67, 100), (300, 40, 1500), (600, 1, 76)):
        listed = root / "listed"
        listed.write_bytes(listed_library(count, items, size))
        subprocess.run([arena, listed, str(items), str(size)], check=True)
    print("Database writes in the smallest arenas passed")

    original_root = root
    root = original_root / "reported-mixes"
    regressions.playlist_tree(root, run, wav)
    root = original_root / "marker-loss"
    regressions.lost_marker(root, run, library, wav)
    full = bool(os.getenv("FOLDER_SYNC_LIMITS"))
    for scenario in range(8 if full else 1):
        root = original_root / f"rescan-{scenario}"
        rescans.cycles(root, run, wav, scenario, 32 if full else 4)
    if full:
        root = original_root / "file-limit"
        regressions.limits(root, run, wav)
        root = original_root / "playlist-limit"
        regressions.playlist_limit(root, run, wav)
    root = original_root

    # The pending path fills the 1024-byte buffer without room for the terminator.
    long_root = "x" * (1024 - len("/iPod_Control/iTunes/Play Counts.rfs-pending"))
    result = subprocess.run([exe, long_root], text=True, stdout=subprocess.PIPE)
    assert result.returncode == 1 and "library path too long" in result.stdout, result

    root = root / "first-sync"
    music = root / "Music"
    music.mkdir(parents=True)
    db = root / "iPod_Control/iTunes/iTunesDB"
    backup = db.with_suffix(".rfs-old")
    staged = db.with_suffix(".rfs-new")
    run("wrote=0")
    assert not db.exists()
    wav(music / "First.wav")
    for path in ("iTunesDB", "iTunesDB.rfs-old", "Play Counts"):
        run("wrote=0", fail=True, FAIL_OPEN=path)
        assert not db.exists()
    run("added=1", "verified=1", "wrote=1", CHECK_IMAGE="1", SIGNED_IMAGE="1")
    first = db.read_bytes()
    assert not backup.exists() and not staged.exists()
    assert any(first[0x58:0x6C])
    ids = [first[pos : pos + 8] for pos in (0x18, 0x24, 0x48)]
    assert len(set(ids)) == 3 and bytes(8) not in ids
    run("kept=1", "wrote=0")
    assert db.read_bytes() == first
    wav(music / "Second.wav")
    run("kept=1", "added=1", "verified=1", CHECK_IMAGE="1", SIGNED_IMAGE="1")
    assert backup.read_bytes() == first
    assert db.read_bytes()[0x48:0x50] == ids[2]
    check_verifier(db)
    db.unlink()
    run("wrote=0", fail=True, FAIL_RESTORE="1")
    assert not db.exists() and backup.read_bytes() == first
    run("added=1", "kept=1", "verified=1")
    db.unlink()
    backup.unlink()
    for orphan in (db.parent / "Play Counts", db.parent / "Play Counts.rfs-pending"):
        orphan.write_bytes(b"damaged")
        run("wrote=0", fail=True)
        assert not db.exists() and orphan.read_bytes() == b"damaged"
        orphan.unlink()
    for path in (db, backup):
        path.write_bytes(b"damaged")
        run("wrote=0", fail=True)
        assert db.read_bytes() == b"damaged"
        db.unlink()
    for fault in ("FAIL_WRITE", "CORRUPT", "FAIL_SWAP"):
        run("wrote=0", fail=True, **{fault: "1"})
        assert not db.exists() and not staged.exists() and not backup.exists()
    staged.write_bytes(b"partial")
    lists = root / "Playlists"
    lists.mkdir()
    (lists / "Mix.m3u").write_text("/Music/First.wav\n")
    run("added=2", "playlists=1", "verified=1", "wrote=1")
    assert not staged.exists() and not backup.exists()
    data = db.read_bytes()
    assert data.count(b"mhyp") == 4
    for playlist in data.split(b"mhyp")[1:]:
        assert playlist[24:32] == playlist[64:72]
    run("kept=2", "wrote=0")
    print("First sync, signed resync, interrupted creation and recovery passed")
    root = original_root

    music = root / "Music"
    music.mkdir()
    db = root / "iPod_Control/iTunes/iTunesDB"
    db.parent.mkdir(parents=True)
    db.write_bytes(library())
    music.rmdir()
    run("wrote=0", "tracks=0")
    music.mkdir()
    wav(music / "First.wav")
    flac(music / "Desktop.flac")
    run("wrote=0", "db_reads=2", "mismatch", fail=True, DB_BAD_READS="2")
    assert db.read_bytes() == library()
    run("added=2", "verified=1", "progress=2/2", "db_reads=2", DB_BAD_READS="1")
    run("wrote=0", "probes=0")
    print("Database readback retry passed")
    original = db.read_bytes()
    run("wrote=0", "removed=0", fail=True, PARTIAL="1")
    assert db.read_bytes() == original

    missing = root / "Missing"
    music.rename(missing)
    before = db.read_bytes()
    run(fail=True)
    assert db.read_bytes() == before
    missing.rename(music)

    # Simulate a desktop writer owning the FLAC even though it lives under /Music.
    data = bytearray(db.read_bytes())
    desktop = data.index(b"mhit")
    assert data[desktop + 24 : desktop + 28] == b"CALF"
    data[desktop + 0x258 : desktop + 0x268] = bytes(16)
    db.write_bytes(data)
    run("wrote=0", "tracks=2")
    (music / "Desktop.flac").unlink()
    log = SyncLog(root)
    log.parent.mkdir(exist_ok=True)
    run("wrote=0", "tracks=2")
    assert "unmarked_absent=1" in log.read_text() and "/Music/Desktop.flac" in log.read_text()
    assert db.read_bytes() == data
    first = data.index(b"mhit", desktop + 4)
    identity = data[first + 0x70 : first + 0x78]
    counts = db.parent / "Play Counts"
    counts.write_bytes(
        record(b"mhdp", 96, 28, 2)
        + bytes(28)
        + struct.pack("<7I", 3, 123, 0, 80, 0, 0, 0)
    )
    album = music / ("Cafe\u0301 日本語 " + "x" * 155)
    album.mkdir()
    (music / "First.wav").rename(album / "First.wav")
    lists = root / "Playlists"
    lists.mkdir()
    # A Mac playlist can spell the catalog's decomposed filename in NFC.
    playlist_album = unicodedata.normalize("NFC", album.name)
    (lists / "Mix.m3u8").write_text(f"#EXTM3U\n/Music/{playlist_album}/First.wav\n")
    # Neither a failed swap nor a restart between renames may lose play counts.
    pending = counts.with_suffix(".rfs-pending")
    changes = counts.read_bytes()
    run(fail=True, FAIL_SWAP="1")
    assert counts.read_bytes() == changes and db.read_bytes() == data
    # A failed read that the firmware reports as "not found" changes nothing.
    for path in ("Play Counts", "iTunesDB"):
        run("wrote=0", fail=True, MISSING_OPEN=path)
        assert "does not confirm" in log.read_text()
        assert counts.read_bytes() == changes and db.read_bytes() == data
    db.rename(db.with_suffix(".rfs-old"))
    counts.rename(pending)
    counts.write_bytes(b"other counts")
    run("Conflicting", "Play", "Counts", fail=True)
    assert not db.exists() and pending.read_bytes() == changes and counts.read_bytes() == b"other counts"
    counts.unlink()
    run("moved=1", "verified=1", "tracks=2", "playlists=1")
    assert not counts.exists() and not pending.exists()
    moved = db.read_bytes()
    assert moved[desktop:first] == data[desktop:first]
    assert moved[first + 0x70 : first + 0x78] == identity
    assert moved[first + 31] == 80 and moved[first + 80] == 3
    assert album.name.encode("utf-16le") in moved
    assert moved.count(b"mhyp") == 4
    run("wrote=0", "skipped=1", "kept=1", FAIL_ENTRY="First.wav")
    assert db.read_bytes() == moved
    run("wrote=0", "playlists=1", "skipped=1", FAIL_ENTRY="Mix.m3u8")
    assert db.read_bytes() == moved
    # Restart after installing the new DB but before deleting the staged counts.
    pending.write_bytes(changes)
    run("wrote=0")
    assert not pending.exists() and db.read_bytes() == moved
    # A desktop writer may leave every mhip ID at zero, even outside the master.
    legacy = bytearray(moved)
    items = []
    pos = 0
    while (pos := legacy.find(b"mhip", pos)) >= 0:
        items.append(pos)
        struct.pack_into("<I", legacy, pos + 20, 0)
        pos += 4
    assert len(items) == 6
    legacy = legacy.replace(b"1SFR", b"Desk")
    db.write_bytes(legacy)
    run("verified=1", "playlists=1")
    repaired = db.read_bytes()
    assert repaired.count(b"mhyp") == 6
    assert repaired.count(b"Desk") >= 2
    db.write_bytes(moved)
    (lists / "Mix.m3u8").unlink()
    wav(music / "Second.wav")
    wav(music / "refused.wav", 24, 6, 192000)
    flac(music / "refused.flac", channels=6)
    flac(music / "._junk.flac")
    flac(music / "Third.flac")
    for failure in ("FAIL_WRITE", "FAIL_SWAP", "CORRUPT"):
        run(fail=True, **{failure: "1"})
        assert db.read_bytes() == moved
    counts.write_bytes(b"bad")
    run(fail=True)
    assert db.read_bytes() == moved and counts.read_bytes() == b"bad"
    counts.unlink()
    run("tracks=3", "skipped=3", "added=1", NOCODEC="1")
    run("tracks=4", "skipped=2", "added=1")
    (music / "Second.wav").unlink()
    run("removed=1", "tracks=3", "verified=1")
    assert db.read_bytes()[desktop:first] == data[desktop:first]
    wav(album / "First.wav", rate=48000, channels=1)
    run("updated=1", "verified=1")
    assert db.read_bytes()[first + 31] == 80
    saved = db.read_bytes()
    db.rename(db.with_suffix(".rfs-old"))
    db.with_suffix(".rfs-new").write_bytes(b"partial")
    run("wrote=0")
    assert db.read_bytes() == saved
    signed = bytearray(saved)
    signed[0x58] = 1
    db.write_bytes(signed)
    wav(music / "Fourth.wav")
    run(fail=True)
    assert db.read_bytes() == signed
    print("Folder Sync database, history, codec, playlist and recovery checks passed")

    db.write_bytes(library())
    jpeg = (extension / "tests/cover.jpg").read_bytes()
    (album / "cover.jpg").write_bytes(jpeg)
    run("verified=1", "artwork=1/1")
    art = root / "iPod_Control/Artwork"
    index = art / "ArtworkDB"
    original = index.read_bytes()
    assert original.count(b"mhii") == 1 and original.count(b"mhni") == 4
    assert (art / "F1060_100.ithmb").stat().st_size == 320 * 320 * 2
    assert (art / "F1055_100.ithmb").read_bytes()[:2] == b"\x00\xf8"
    run("wrote=0", "artwork=0/0")
    # Match the 56 x 55 variant of the Classic's 1061 thumbnail layout.
    retained = bytearray(original)
    small = art / "F1061_100.ithmb"
    assert small.stat().st_size == 56 * 56 * 2
    small.write_bytes(small.read_bytes()[: 56 * 55 * 2])
    for marker in (b"mhif", b"mhni"):
        offset = retained.index(marker)
        while struct.unpack_from("<I", retained, offset + 16)[0] != 1061:
            offset = retained.index(marker, offset + 4)
        if marker == b"mhif":
            struct.pack_into("<I", retained, offset + 20, 56 * 55 * 2)
        else:
            struct.pack_into("<I", retained, offset + 24, 56 * 55 * 2)
            struct.pack_into("<HH", retained, offset + 32, 55, 56)
            struct.pack_into("<I", retained, offset + 40, 56 * 55 * 2)
    index.write_bytes(retained)
    new = music / "Embedded"
    new.mkdir()
    audio = new / "Cover.flac"
    flac(audio)
    block = struct.pack(">8I", 3, 0, 0, 8, 8, 24, 0, len(jpeg)) + jpeg
    audio.write_bytes(
        audio.read_bytes()[:-8].replace(b"fLaC\x80", b"fLaC\0")
        + b"\x86"
        + len(block).to_bytes(3, "big")
        + block
        + bytes(8)
    )
    run("added=1", "verified=1")
    assert index.read_bytes().count(b"mhii") == 2
    assert index.with_suffix(".rfs-old").read_bytes() == retained
    assert (art / "F1061_101.ithmb").stat().st_size == 56 * 55 * 2
    expected = struct.pack("<IIIIHH", 1061, 0, 6160, 0, 55, 56)
    assert index.read_bytes().count(expected) == 2
    assert (art / "F1060_101.ithmb").read_bytes() == (
        art / "F1060_100.ithmb"
    ).read_bytes()
    run("wrote=0")

    # A solid 1280px grayscale JPEG. Each 8x8 block uses two zero bits for DC and EOB.
    def segment(marker, data):
        return struct.pack(">HH", marker, len(data) + 2) + data

    gray = (
        b"\xff\xd8"
        + segment(0xFFDB, b"\0" + bytes([1]) * 64)
        + segment(0xFFC0, struct.pack(">BHHBBBB", 8, 1280, 1280, 1, 1, 0x11, 0))
        + segment(0xFFC4, b"\0\1" + bytes(16) + b"\x10\1" + bytes(16))
        + segment(0xFFDA, bytes([1, 1, 0, 0, 63, 0]))
        + bytes(160 * 160 // 4)
        + b"\xff\xd9"
    )
    for folder, picture in (("Large", gray), ("Unsupported", b"no image")):
        target = music / folder
        target.mkdir()
        wav(target / "track.wav")
        (target / "cover.jpg").write_bytes(picture)
    run("added=2", "verified=1", "artwork=2/2")
    assert index.read_bytes().count(b"mhii") == 3
    assert (art / "F1060_102.ithmb").read_bytes() == b"\x10\x84" * (320 * 320)
    print("Folder JPEG, embedded FLAC cover and artwork append checks passed")

    def box(tag, body):
        return struct.pack(">I4s", 8 + len(body), tag) + body

    def episode(profile):
        header = box(b"mvhd", bytes(12) + struct.pack(">II", 1000, 360000) + bytes(12))
        sample = bytearray(98)
        struct.pack_into(">I4s", sample, 0, 98, b"avc1")
        struct.pack_into(">HH", sample, 32, 640, 480)
        struct.pack_into(">I4s4B", sample, 86, 12, b"avcC", 1, profile, 0, 30)
        return box(b"moov", header + box(b"stsd", bytes(8) + sample))

    tv = root / "TV Shows" / "Example" / "Season 2"
    tv.mkdir(parents=True)
    (tv / "S02E03 Pilot.m4v").write_bytes(episode(66))
    (tv / "S02E04 Refused.mp4").write_bytes(episode(100))
    prior = bytearray(db.read_bytes())
    prior[0x72:0xA0] = bytes([1]) * 46
    db.write_bytes(prior)
    run("added=1", "verified=1", SIGN="1")
    signed = db.read_bytes()
    assert any(signed[0x58:0x6C])
    assert signed[0x72:0xA0] == bytes(46)
    assert "S02E03".encode("utf-16le") in signed
    assert "S02E04".encode("utf-16le") not in signed
    run("wrote=0")
    (tv / "S02E03 Pilot.m4v").unlink()
    run("removed=1", "verified=1")
    print("Signed database and TV episode checks passed")

    retry = music / "Retry"
    (music / "refused.wav").unlink()
    (music / "refused.flac").unlink()
    (tv / "S02E04 Refused.mp4").unlink()
    retry.mkdir()
    (retry / "embedded.flac").write_bytes(audio.read_bytes())
    before_art = index.read_bytes()
    shards = set(art.glob("*.ithmb"))
    run("added=1", "Artwork", "install", "failed", ART_SWAP_FAIL="1")
    assert index.read_bytes() == before_art and set(art.glob("*.ithmb")) == shards
    before_tracks = db.read_bytes()
    run("added=0", "wrote=0", "failed", ART_SWAP_FAIL="1")
    assert db.read_bytes() == before_tracks and index.read_bytes() == before_art
    run("added=0", "wrote=0", "verification", CORRUPT="1")
    assert db.read_bytes() == before_tracks and index.read_bytes() == before_art
    assert set(art.glob("*.ithmb")) == shards
    run("added=0", "verified=1", "artwork=1/1", ART_BUSY="1", SHORT_WRITE="1")
    assert index.read_bytes().count(b"mhii") == 4
    assert len(set(art.glob("*.ithmb")) - shards) == 4
    run("wrote=0", "artwork=0/0", "probes=0")
    print("Artwork rollback and retry without reimport passed")

    # A mismatch in the final partial block must restart verification from byte zero.
    for i in range(20):
        folder = music / f"Readback {i}"
        folder.mkdir()
        (folder / "embedded.flac").write_bytes(audio.read_bytes())
    before_art = index.read_bytes()
    shards = set(art.glob("*.ithmb"))
    run("added=20", "art_reads=2", "verification", ART_BAD_READS="2")
    assert index.read_bytes() == before_art and set(art.glob("*.ithmb")) == shards
    run("added=0", "art_reads=2", "verified=1", ART_BAD_READS="1")
    assert len(index.read_bytes()) > 16384
    assert index.read_bytes().count(b"mhii") == 24
    assert index.with_suffix(".rfs-old").read_bytes() == before_art
    run("wrote=0", "art_reads=0")
    print("Multi-block artwork checksum and readback retry passed")

    # Same basename and duration in two directories cannot identify a unique move.
    moves = root / "moves"
    moves.mkdir()
    original_root = root
    root = moves
    move_db = root / "iPod_Control/iTunes/iTunesDB"
    move_db.parent.mkdir(parents=True)
    move_db.write_bytes(library(podcast_group=True))
    for name in ("left", "right"):
        folder = root / "Music" / name
        folder.mkdir(parents=True)
        wav(folder / "Duplicate.wav")
    run("added=2", "verified=1")
    assert move_db.read_bytes().count(b"mhyp") == 3
    for name in ("left", "right"):
        (root / "Music" / name / "Duplicate.wav").unlink()
    wav(root / "Music/Duplicate.wav")
    run("added=1", "moved=0", "removed=2", "verified=1")
    run("wrote=0")
    root = original_root

    root = original_root / "nested"
    album = root / "Music/1. Reference library/Artist/Disc 1"
    lists = root / "Music/Playlists/Mixes"
    other = root / "Playlists/Mixes"
    log = SyncLog(root)
    db = root / "iPod_Control/iTunes/iTunesDB"
    for folder in (album, lists, other, log.parent):
        folder.mkdir(parents=True)
    wav(album / "First.wav")
    wav(album / "Second.wav")
    (album / "Local.m3u").write_text("./Second.wav\nFirst.wav\n")
    (lists / "Mix.m3u8").write_text(
        "\ufeff#EXTM3U\n..\\..\\1. Reference library\\Artist\\Disc 1\\First.wav\nMissing.wav\n"
    )
    (other / "Mix.m3u").write_text(
        "../../Music/1. Reference library/Artist/Disc 1/Second.wav\n"
        "1. Reference library/Artist/Disc 1/First.wav\n"
        "/<HDD0>/Music/1. Reference library/Artist/Disc 1/First.wav\n"
    )
    run("added=2", "playlists=3", "verified=1")
    assert "Mix.m3u8 | unresolved | Missing.wav" in log.read_text()
    data = db.read_bytes()
    playlists = [struct.unpack_from("<I", pl, 12)[0] for pl in data.split(b"mhyp")[1:]]
    assert playlists == [2, 2, 1, 3] * 2, playlists
    run("kept=2", "wrote=0")
    assert "unresolved" not in log.read_text() and db.read_bytes() == data
    (root / "Playlists").rename(root / "hidden")
    run("wrote=0", "playlists=3")
    assert db.read_bytes() == data and "incomplete /Playlists" in log.read_text()
    wav(album / "Added.wav")
    run("added=1", "verified=1", "playlists=3")
    assert "deferred_playlists=1" in log.read_text()
    assert [struct.unpack_from("<I", pl, 12)[0] for pl in db.read_bytes().split(b"mhyp")[1:]] == [3, 3, 2, 1] * 2
    (album / "Added.wav").unlink()
    (root / "hidden").rename(root / "Playlists")
    before = db.read_bytes()
    run("removed=0", "playlists=3", "wrote=0", FAIL_ENTRY="Mixes")
    assert db.read_bytes() == before
    run("removed=1", "verified=1", "playlists=3")
    run("wrote=0", "playlists=3")
    report = log.read_text()
    run("wrote=0", FAIL_LOG="1")
    assert log.read_text() == report
    export = other / "Export.m3u8"
    path = "Music/1. Reference library/Artist/Disc 1/First.wav"
    export.write_text(
        f'{path}\n  "/{path}"\n/Volumes/Classic/{path}\n'
        + "C:\\Users\\Test\\" + path.replace("/", "\\") + "\n"
        + "file:///" + path.replace(" ", "%20") + f"\nfile://localhost/{path}\n"
        + f"https://host/{path}\nfile://host/{path}\n/../../{path}\nFirst.wav\n"
    )
    run("verified=1", "playlists=4")
    assert "unmatched_entries=5" in log.read_text()
    assert [struct.unpack_from("<I", pl, 12)[0] for pl in db.read_bytes().split(b"mhyp")[1:]] == [2, 2, 1, 6, 3] * 2
    stamp = export.stat().st_mtime_ns
    export.write_text(f"/{path}\n")
    os.utime(export, ns=(stamp, stamp))
    run("verified=1", "playlists=4")
    run("wrote=0")
    export.unlink()
    (lists / "Mix.m3u8").unlink()
    run("playlists=2", "verified=1")
    run("wrote=0", "skipped=1", "kept=2", FAIL_ENTRY="First.wav")
    assert "/Music/1. Reference library/Artist/Disc 1" in log.read_text()
    run("wrote=0", fail=True, FAIL_OPEN="iTunesDB")
    assert "iTunesDB code=-1" in log.read_text()
    flac(album / "Codec.flac")
    (album / "Broken.mp3").write_bytes(b"bad")
    (album / "Unsupported.wma").write_bytes(b"bad")
    wav(album / ("x" * 220 + ".wav"))
    alac(album / "Invalid bit depth.m4a", bits=17)
    alac(album / "Surround.m4a", channels=6)
    alac(album / "High rate.m4a", rate=96000)
    run("skipped=6", "wrote=0", NOCODEC="1")
    report = log.read_text()
    for reason in (
        "no enabled decoder", "Broken.mp3", "exceeds 255 bytes", "skipped=6",
        "ignored file type", "Unsupported.wma",
        "ALAC requires 16- or 24-bit (bits=17 channels=2 rate=44100)",
        "ALAC requires mono or stereo", "ALAC rate outside 8000-48000 Hz",
    ):
        assert reason in report
    run("wrote=0", FAIL_OPEN="Codec.flac")
    assert "open failed code=-1" in log.read_text()
    shutil.rmtree(log.folder)
    log.folder.write_text("")
    run("added=1", "verified=1")
    print("Nested playlists, relative paths and best-effort diagnostics passed")

    root = original_root / "directory-limits"
    log = SyncLog(root)
    log.parent.mkdir(parents=True)
    long_dir = root / "Music" / ("A" * 200) / ("B" * 200)
    deep_dir = root / "Music" / Path(*(["Disc"] * 33))
    for folder in (long_dir, deep_dir, root / "Music/Z"):
        folder.mkdir(parents=True)
        wav(folder / "Track.wav")
    run("added=1", "skipped=2", "verified=1")
    report = log.read_text()
    assert f"exceeds 255 bytes | /{long_dir.relative_to(root)}" in report
    assert f"depth limit 32 | /{deep_dir.relative_to(root)}" in report
    run("kept=1", "skipped=2", "wrote=0")

    root = original_root / "deferred"
    album = root / "Music/Reference Library/Pink Floyd/VA - Zabriskie Point [Disc 1]"
    db = root / "iPod_Control/iTunes/iTunesDB"
    log = SyncLog(root)
    album.mkdir(parents=True)
    log.parent.mkdir()
    wav(album / "First.wav")
    wav(album / "Second.wav")
    problem = album / " Zabriskie Point [Disc 1].m3u"
    problem.write_text("#PLAYLIST:Previous mix\nFirst.wav\nSecond.wav\n")
    (album / "Working.m3u8").write_text("First.wav\n")
    run("added=2", "playlists=1", "verified=1", "skipped=0", MISSING_OPEN=problem.name)
    assert f"skip playlist open code=-43 | /{problem.relative_to(root)}" in log.read_text()
    assert "deferred_playlists=1" in log.read_text()
    data = db.read_bytes()
    assert data.count(b"mhyp") == 4 and "Previous mix".encode("utf-16le") not in data
    run("kept=2", "wrote=0", MISSING_OPEN=problem.name)
    run("kept=2", "wrote=0", SHORT_READ=problem.name)
    assert "skip playlist read got=" in log.read_text() and db.read_bytes() == data
    run("kept=2", "added=0", "playlists=2", "verified=1")
    assert db.read_bytes().count("Previous mix".encode("utf-16le")) == 2
    run("wrote=0")

    # Force a rewrite with the same playlist timestamp and one old track removed.
    stamp = problem.stat().st_mtime_ns
    problem.write_text("#PLAYLIST:Recovered mix\nFirst.wav\nFirst.wav\n")
    os.utime(problem, ns=(stamp, stamp))
    (album / "Second.wav").unlink()
    run("removed=1", "playlists=2", "verified=1", SHORT_READ=problem.name)
    data = db.read_bytes()
    assert data.count("Previous mix".encode("utf-16le")) == 2
    assert all(struct.unpack_from("<I", pl, 12)[0] == 1 for pl in data.split(b"mhyp")[1:])
    run("kept=1", "wrote=0", FAIL_OPEN=problem.name)
    assert db.read_bytes() == data
    run("kept=1", "added=0", "playlists=2", "verified=1")
    assert db.read_bytes().count("Recovered mix".encode("utf-16le")) == 2
    run("wrote=0")
    large = album / "Large.m3u8"
    large.write_bytes(bytes(256 * 1024))
    run("wrote=0", "playlists=2")
    assert "skip playlist contains NUL" in log.read_text()
    large.write_text("First.wav\n")
    run("kept=1", "playlists=3", "verified=1")
    print("Unreadable playlist isolation, retention and automatic retry passed")

    root = original_root / "compat"
    album = root / "Music/Blocked"
    db = root / "iPod_Control/iTunes/iTunesDB"
    log = SyncLog(root)
    log.parent.mkdir(parents=True)
    album.mkdir(parents=True)
    wav(album / "Burger.wav")
    (album / "Fancy.gif").touch()
    (album / "Lunch.m3u8").write_bytes(
        b"\xef\xbb\xbf#PLAYLIST:Lunch \xed\xa0\xbc\xed\xbd\x94\r"
        + "D:\\MUSIC\\blocked\\🍔.WAV\r🍔.wav".encode()
    )
    run("added=1", "playlists=1", "verified=1", CESU_NAMES="1")
    assert "𝗙.gif" in log.read_text()
    data = db.read_bytes()
    assert ":Music:Blocked:🍔.wav".encode("utf-16le") in data
    assert "Lunch 🍔".encode("utf-16le") in data
    assert [struct.unpack_from("<I", pl, 12)[0] for pl in data.split(b"mhyp")[1:]] == [1, 2] * 2
    run("wrote=0", "kept=1", CESU_NAMES="1")
    wav(root / "Music/Added.wav")
    run("verified=1", "removed=0", "kept=1", "added=1", "playlists=1", FAIL_DIR="/Blocked")
    assert "defer folder" in log.read_text()
    assert "Lunch 🍔".encode("utf-16le") in db.read_bytes()
    run("wrote=0", "tracks=2", FAIL_DIR="/Blocked")
    run("verified=1", "kept=2", "playlists=1", CESU_NAMES="1")
    run("wrote=0", "kept=2", CESU_NAMES="1")
    run("wrote=0", "removed=0", fail=True, CESU_NAMES="1", HIDE_BURGER="1")
    assert "cannot confirm deletion" in log.read_text()
    print("Native CESU-8, strict logs, Windows paths and folder recovery passed")

    root = original_root / "moves"
    db = root / "iPod_Control/iTunes/iTunesDB"
    counts = db.with_name("Play Counts")
    log = SyncLog(root)
    for name, fault in (
        ("file", {"FAIL_OPEN": "C/One.wav"}),
        ("folder", {"FAIL_DIR": "/Music/C"}),
    ):
        shutil.rmtree(root, ignore_errors=True)
        log.parent.mkdir(parents=True)
        for folder in ("A", "B", "C"):
            (root / "Music" / folder).mkdir(parents=True)
        wav(root / "Music/A/One.wav")
        wav(root / "Music/B/Two.wav", rate=48000)
        wav(root / "Music/B/Three.wav", channels=1)
        run("added=3")
        before = db.read_bytes()
        (root / "Music/A/One.wav").rename(root / "Music/C/One.wav")
        (root / "Music/B/Three.wav").unlink()
        run(f"removed={0 if name == 'folder' else 1}", "added=0", "moved=0", **fault)
        run("moved=1", "added=0", f"removed={1 if name == 'folder' else 0}")
        after = db.read_bytes()
        ids = [struct.unpack_from("<Q", row, 0x70)[0] for row in before.split(b"mhit")[1:]]
        kept = [struct.unpack_from("<Q", row, 0x70)[0] for row in after.split(b"mhit")[1:]]
        assert len(kept) == 2 and set(kept) < set(ids), name
        run("wrote=0", "kept=2")

    # Two songs of one size: the readable one is matched, the unread one waits.
    shutil.rmtree(root)
    log.parent.mkdir(parents=True)
    (root / "Music/A").mkdir(parents=True)
    wav(root / "Music/A/One.wav")
    wav(root / "Music/A/Two.wav")
    run("added=2")
    ids = {row[0x70:0x78] for row in db.read_bytes().split(b"mhit")[1:]}
    (root / "Music/A").rename(root / "Music/C")
    run("moved=1", "added=0", "removed=0", "skipped=1", FAIL_OPEN="C/One.wav")
    run("moved=1", "added=0", "removed=0")
    assert {row[0x70:0x78] for row in db.read_bytes().split(b"mhit")[1:]} == ids

    # A readable file that is no media keeps no deleted song.
    size = (root / "Music/C/One.wav").stat().st_size
    (root / "Music/C/One.wav").unlink()
    (root / "Music/C/Broken.wav").write_bytes(b"x" * size)
    run("removed=1", "added=0", "skipped=1")
    print("Moves into an unread file or folder keep their history")

    root = original_root / "short-names"
    album = root / "Music"
    album.mkdir(parents=True)
    db = root / "iPod_Control/iTunes/iTunesDB"
    wav(album / "Short.wav")
    (album / "OEM.m3u8").write_text("MÖ$Q.wav\n")
    run("added=1", "playlists=1", "verified=1", FAT_NAMES="1")
    data = db.read_bytes()
    assert ":Music:MÖ$Q.wav".encode("utf-16le") in data
    assert data.count("MÖ$Q".encode("utf-16le")) == 2
    assert [struct.unpack_from("<I", pl, 12)[0] for pl in data.split(b"mhyp")[1:]] == [1, 1] * 2
    run("wrote=0", "kept=1", FAT_NAMES="1")
    print("FAT short name, fallback title and UTF-8 playlist lookup passed")

    root = original_root / "many-playlists"
    album = root / "Music"
    db = root / "iPod_Control/iTunes/iTunesDB"
    album.mkdir(parents=True)
    wav(album / "Café.wav")
    for i in range(150):
        (album / f"Old {i}.m3u").write_bytes(b"#PLAYLIST:Caf\xe9\rCAF\xc9.wav\r")
    large = album / "Big.m3u8"
    large.write_bytes(("#" + "x" * 8190 + "\n" + "./Café.wav\r\n" * 22000).encode())
    run("verified=1", "added=1", "playlists=151")
    data = db.read_bytes()
    entries = [struct.unpack_from("<I", pl, 12)[0] for pl in data.split(b"mhyp")[1:]]
    assert sorted(entries) == [1] * 302 + [22000] * 2, entries
    run("wrote=0", "playlists=151")
    large.write_bytes(b"Added.wav\n" * 32769)
    wav(album / "Added.wav")
    run("verified=1", "playlists=151", "added=1")
    entries = [struct.unpack_from("<I", pl, 12)[0] for pl in db.read_bytes().split(b"mhyp")[1:]]
    assert entries.count(22000) == 2
    print("Legacy M3U, large streamed playlists and item limit retention passed")

    root = original_root / "tag-readers"
    album = root / "Music"
    album.mkdir(parents=True)
    db = root / "iPod_Control/iTunes/iTunesDB"
    frames = (b"\xff\xfb\x90\0" + bytes(413)) * 4
    for version, genre in ((2, b"(17)"), (3, b"(17)Alt Rock"), (4, b"17")):
        data = b"\0" + genre
        if version == 2:
            tag = b"TCO" + len(data).to_bytes(3, "big") + data
        elif version == 3:
            tag = b"TCON" + struct.pack(">IH", len(data), 0) + data
        else:
            tag = b"TCON" + struct.pack(">IHI", len(data) + 4, 1, len(data)) + data
        header = b"ID3" + bytes([version, 0, 0, 0, 0, 0, len(tag)])
        (album / f"ID3v2.{version}.mp3").write_bytes(header + tag + frames)
    bad_info = album / "Bad INFO.wav"
    wav(bad_info)
    audio = bytearray(bad_info.read_bytes())
    audio += b"LIST" + struct.pack("<I", 12) + b"INFOINAM" + struct.pack("<I", 0xFFFFFFFF)
    struct.pack_into("<I", audio, 4, len(audio) - 8)
    bad_info.write_bytes(audio)
    run("added=4", "verified=1")
    genres = []
    for row in db.read_bytes().split(b"mhit")[1:]:
        for entry in row.split(b"mhod")[1:]:
            if struct.unpack_from("<I", entry, 8)[0] == 5:
                length = struct.unpack_from("<I", entry, 24)[0]
                genres.append(entry[36 : 36 + length].decode("utf-16le"))
    assert sorted(genres) == ["17", "Alt Rock", "Rock"], genres
    print("ID3v2 genre variants and oversized WAV INFO fields passed")

    root = original_root / "audio-headers"
    album = root / "Music"
    log = SyncLog(root)
    db = root / "iPod_Control/iTunes/iTunesDB"
    album.mkdir(parents=True)
    log.parent.mkdir()
    frames = (b"\xff\xfb\x90\0" + bytes(413)) * 4
    (album / "Padded.mp3").write_bytes(bytes(98303) + frames)
    (album / "Damaged size.mp3").write_bytes(b"ID3\4\0\0\x7f\x7f\x7f\x7f" + frames)
    (album / "Past limit.mp3").write_bytes(bytes(1048576) + frames)
    (album / "Truncated.mp3").write_bytes(frames[:150])
    (album / "Empty.m4a").touch()
    (album / "Missing.m4a").write_bytes(box(b"moov", box(b"free", b"")))

    def sample_table(entries):
        return box(b"stsd", struct.pack(">II", 0, len(entries)) + b"".join(entries))

    other = box(b"tx3g", bytes(28))
    (album / "Text.m4a").write_bytes(box(b"moov", sample_table([other])))
    # AAC parameters supplied by ESDS, timing from the audio track's stts.
    config = b"\x05\x02\x12\x10"
    decoder = b"\x04\x80\x80\x80\x11\x40" + bytes(12) + config
    esds = box(b"esds", bytes(4) + bytes((3, len(decoder) + 3)) + bytes(3) + decoder)
    aac = box(b"mp4a", bytes(28) + esds)
    timing = box(b"stts", struct.pack(">IIII", 0, 1, 100, 441))
    text_track = box(b"trak", box(b"mdhd", bytes(12) + struct.pack(">II", 1, 9)))
    audio = box(b"trak", box(b"stbl", sample_table([other, aac]) + timing))
    (album / "AAC.m4a").write_bytes(box(b"moov", text_track + audio))
    # QuickTime v1 with an ALAC cookie inside wave, duration in mdhd.
    cookie = bytearray(28)
    cookie[9], cookie[13] = 16, 2
    struct.pack_into(">I", cookie, 24, 48000)
    body = bytes(8) + b"\0\1" + bytes(34) + box(b"wave", box(b"alac", cookie))
    lossless = sample_table([box(b"alac", body)])
    mdhd = box(b"mdhd", bytes(12) + struct.pack(">II", 48000, 96000))
    (album / "Wave.m4a").write_bytes(box(b"moov", box(b"trak", mdhd + lossless)))
    run("verified=1", "added=4", "skipped=5", MB="3")
    reasons = log.read_text()
    for reason in ("scanned=1048576", "missing moov", "missing stsd", "entry=74783367"):
        assert reason in reasons, reasons
    rows = db.read_bytes().split(b"mhit")[1:]
    assert [(struct.unpack_from("<I", row, 36)[0], struct.unpack_from("<H", row, 58)[0])
            for row in rows if row[20:24] == b" A4M"] == [(1000, 44100), (2000, 48000)]
    run("kept=4", "skipped=5", "wrote=0")
    alac(album / "Lossless 24.M4A", bits=24, rate=48000)
    alac(album / "Surround 24.m4a", bits=24, channels=6)
    alac(album / "High rate 24.m4a", bits=24, rate=96000)
    run("kept=4", "added=1", "skipped=7", "verified=1")
    assert ":Music:Lossless 24.M4A".encode("utf-16le") in db.read_bytes()
    run("kept=5", "skipped=7", "wrote=0")
    asc = bytes.fromhex("f94844222cc04c00ae400084e0020000466cb000")
    config = bytes((5, len(asc))) + asc
    decoder = bytes((4, 13 + len(config), 0x40)) + bytes(12) + config
    usac = box(b"mp4a", bytes(28) + box(b"esds", bytes(4) + decoder))
    (album / "USAC.m4b").write_bytes(box(b"moov", sample_table([usac]) + timing))
    run("kept=5", "skipped=8", "wrote=0")
    assert "xHE-AAC (USAC)" in log.read_text()
    print("MP3 search boundaries, AAC descriptors, timing and 16/24-bit ALAC passed")

    root = original_root / "gapless"
    gapless.headers(root, run)
    root = original_root / "gapless-moves"
    gapless.moves(root, run, library)
    root = original_root / "gapless-upgrade"
    gapless.upgrade(root, run, library, jpeg, tagged_mp3(red_png(8)))
    root = original_root / "sound-check"
    sound_check.tags(root, run)
    root = original_root / "sound-check-gains"
    sound_check.every_gain(root, run)
    root = original_root / "sound-check-changes"
    sound_check.changes(root, run, library, jpeg)
    root = original_root / "sound-check-marker"
    sound_check.lost_marker(root, run, library)
    root = original_root / "sound-check-ogg"
    sound_check.ogg(root, run)

    root = original_root / "staging"
    db = root / "iPod_Control/iTunes/iTunesDB"
    rows = db.with_suffix(".rfs-rows")
    log = SyncLog(root)
    log.parent.mkdir(parents=True)
    folder = root / "Music" / ("A" * 190)
    folder.mkdir(parents=True)
    wav(folder / "First.wav")
    run("added=1", "verified=1")
    before = db.read_bytes()
    counts = db.parent / "Play Counts"
    counts.write_bytes(record(b"mhdp", 96, 28, 1) + struct.pack("<7I", 3, 123, 0, 80, 0, 0, 0))
    (folder / "cover.jpg").write_bytes(jpeg)
    for i in range(1600):
        (folder / f"Long track title {i:04d}.wav").symlink_to("First.wav")
    for fault in ({"FAIL_OPEN": "iTunesDB.rfs-rows"}, {"CORRUPT": "1"}):
        run("wrote=0", fail=True, MB="3", **fault)
        assert counts.exists() and not rows.exists() and db.read_bytes() == before
        assert "temporary tracks" in log.read_text() or "temporary track verification" in log.read_text()
    run("wrote=0", fail=True, MB="0")
    assert "stage=allocate arena" in log.read_text()
    run(
        "added=1600", "kept=1", "verified=1", "artwork=1/1", MB="3", SHORT_WRITE="1",
        ROW_BAD_READ="1", CHECK_IMAGE="1", SIGNED_IMAGE="1",
    )
    data = db.read_bytes()
    first = data.index(b"mhit")
    assert not counts.exists() and data[first + 31] == 80 and data[first + 80] == 3
    assert data[first + 0x70 : first + 0x78] == before[first + 0x70 : first + 0x78]
    assert data[first + 0x160 : first + 0x164] != bytes(4)
    assert "retry temporary track verification" in log.read_text()
    assert "staging=disk" in log.read_text() and not rows.exists()
    rows.write_bytes(b"interrupted")
    run("kept=1601", "wrote=0", MB="3")
    assert not rows.exists()
    wav(folder / "Extra.wav")
    run("kept=1601", "added=1", "verified=1", MB="3", CHECK_IMAGE="1", SIGNED_IMAGE="1")
    print("Low-memory import, temporary track failures, cleanup and rescan passed")

    for count, padding, budget in ((4000, 1880, "3"), (20000, 1880, "8")):
        root = original_root / f"desktop-{count}"
        db = root / "iPod_Control/iTunes/iTunesDB"
        db.parent.mkdir(parents=True)
        desktop = desktop_library(count, padding)
        assert len(desktop) > 4500 * count
        db.write_bytes(desktop)
        if count == 4000:
            run("wrote=0", SIGN="1")
            desktop = db.read_bytes()
        run("wrote=0", f"tracks={count}", MB="3")
        assert db.read_bytes() == desktop
        folder = root / "Music/One"
        folder.mkdir(parents=True)
        wav(folder / "New.wav")
        old_end = desktop.index(b"mhsd", desktop.index(b"mhit"))
        first = desktop.index(b"mhit")
        counts = db.parent / "Play Counts"
        counts.write_bytes(
            record(b"mhdp", 96, 28, count)
            + struct.pack("<7I", 3, 0, 0, 80, 0, 0, 0)
            + bytes(28 * (count - 1))
        )
        run("wrote=0", "cannot", "read", fail=True, MB=budget, DB_READ_FAIL="1")
        assert db.read_bytes() == desktop and counts.exists()
        retry = {"DB_BAD_READS": "1"} if count == 4000 else {}
        run("added=1", "verified=1", f"tracks={count + 1}", MB=budget, **retry)
        written = db.read_bytes()
        assert written[first + 31] == 80 and written[first + 80] == 3
        assert written[first + 624 : old_end] == desktop[first + 624 : old_end]
        assert not counts.exists()
        check = {"SIGNED_IMAGE": "1"} if count == 4000 else {}
        run("wrote=0", "probes=0", MB=budget, CHECK_IMAGE="1", **check)
        assert db.read_bytes() == written
        print(
            f"{count} desktop tracks, {len(desktop)} bytes, mixed update in {budget} MiB passed"
        )

    root = original_root / "big-art"
    db = root / "iPod_Control/iTunes/iTunesDB"
    db.parent.mkdir(parents=True)
    db.write_bytes(library())
    art = root / "iPod_Control/Artwork"
    art.mkdir()
    index = art / "ArtworkDB"
    pos = original.index(b"mhii")
    size = struct.unpack_from("<I", original, pos + 8)[0]
    large = bytearray(original[:pos])
    for i in range(6000):
        off = len(large)
        large += original[pos : pos + size]
        struct.pack_into("<IQ", large, off + 16, 100 + i, 100 + i)
    large += original[pos + size :]
    struct.pack_into("<I", large, 8, len(large))
    struct.pack_into("<I", large, 28, 6100)
    struct.pack_into("<I", large, 132 + 8, 188 + size * 6000)
    struct.pack_into("<I", large, 132 + 96 + 8, 6000)
    index.write_bytes(large)
    for side in (1000, 1280, 2000, 3000, 4104):
        folder = root / f"Music/{side}"
        folder.mkdir(parents=True)
        wav(folder / "Track.wav")
        image = gray.replace(
            struct.pack(">HH", 1280, 1280), struct.pack(">HH", side, side)
        )
        image = image[:-2] + bytes((side // 8) ** 2 // 4 + 8) + image[-2:]
        (folder / "cover.jpg").write_bytes(image)
    folder = root / "Music/Progressive"
    folder.mkdir()
    wav(folder / "Track.wav")
    (folder / "cover.jpg").write_bytes(
        b"\xff\xd8"
        + segment(0xFFDB, b"\0" + bytes([1]) * 64)
        + segment(0xFFC2, struct.pack(">BHHBBBB", 8, 1280, 1280, 1, 1, 0x11, 0))
        + segment(0xFFC4, b"\0\1" + bytes(16) + b"\x10\1" + bytes(16))
        + segment(0xFFDA, bytes([1, 1, 0, 0, 0, 0]))
        + bytes(160 * 160 // 8)
        + segment(0xFFDA, bytes([1, 1, 0, 1, 63, 0]))
        + bytes(160 * 160 // 8)
        + b"\xff\xd9"
    )
    folder = root / "Music/PNG"
    folder.mkdir()
    wav(folder / "Track.wav")
    (folder / "cover.png").write_bytes(red_png(1024))
    # APP segments keep the JPEG valid while pushing the next tag past 1 MiB.
    big = jpeg[:2] + segment(0xFFE2, bytes(60000)) * 19 + jpeg[2:]
    folder = root / "Music/MP3"
    folder.mkdir()
    (folder / "Track.mp3").write_bytes(tagged_mp3(big))
    folder = root / "Music/FLAC"
    folder.mkdir()
    track = folder / "Track.flac"
    flac(track)
    block = struct.pack(">8I", 3, 0, 0, 8, 8, 24, 0, len(big)) + big
    comment = b"TITLE=Beyond picture"
    tags = struct.pack("<III", 0, 1, len(comment)) + comment
    track.write_bytes(
        track.read_bytes()[:-8].replace(b"fLaC\x80", b"fLaC\0")
        + b"\x06"
        + len(block).to_bytes(3, "big")
        + block
        + b"\x84"
        + len(tags).to_bytes(3, "big")
        + tags
        + bytes(8)
    )
    run("added=9", "artwork=9/9", "verified=1", MB="3")
    assert index.read_bytes().count(b"mhii") == 6009
    assert index.read_bytes()[pos : pos + size * 6000] == large[pos : pos + size * 6000]
    assert "After picture".encode("utf-16le") in db.read_bytes()
    assert "Beyond picture".encode("utf-16le") in db.read_bytes()
    pixels = (art / "F1060_6100.ithmb").read_bytes()
    assert pixels.count(b"\0\xf8" * (320 * 320)) == 3
    assert pixels.count(b"\x10\x84" * (320 * 320)) == 6
    run("wrote=0", "artwork=0/0", MB="3")
    # A previous release cached an unsupported picture. Retry it just once.
    legacy = bytearray(db.read_bytes())
    pos = legacy.index(b"mhit")
    struct.pack_into("<I", legacy, pos + 0x160, 0)
    struct.pack_into("<H", legacy, pos + 0x258 + 6, 8)
    db.write_bytes(legacy)
    run("added=0", "artwork=1/1", "verified=1", MB="3")
    run("wrote=0", "artwork=0/0", MB="3")
    print("Large covers, trailing tags and streamed ArtworkDB passed")
    root = original_root

    root = original_root / "folder-lists"
    mix = root / "Music/playlists/Travel/Road Trip"
    mix.mkdir(parents=True)
    log = SyncLog(root)
    log.parent.mkdir()
    db = root / "iPod_Control/iTunes/iTunesDB"
    wav(root / "Music/Outside.wav")
    for song in ("Third.wav", "First.wav", "Second.wav"):
        wav(mix / song)
    run("added=4", "playlists=1", "verified=1")
    assert "folder playlist /Music/playlists/Travel/Road Trip tracks=3/3" in log.read_text()
    assert db.read_bytes().count("Road Trip".encode("utf-16le")) == 5
    # Idle syncs share a file, also across restarts; the report before them stays.
    run("wrote=0", "playlists=1", RUNS="2")
    assert "tracks=3/3" in log.read_text(1) and log.read_text().count("idle=1") == 2
    numbers = log.numbers()
    for _ in range(6):
        run("wrote=0", "playlists=1")
    assert log.numbers() == numbers and "tracks=3/3" in log.read_text(1)
    assert log.read_text().count("idle=1") == 8
    mix = mix.rename(mix.with_name("Weekend"))
    run("tracks=4", "moved=3", "playlists=1")
    assert "Road Trip".encode("utf-16le") not in db.read_bytes()
    (mix / "First.wav").unlink()
    run("tracks=3", "removed=1", "playlists=1")
    assert "tracks=2/2" in log.read_text()
    (mix / "Explicit.m3u").write_text("WrongAlbum.wav\n")
    run("playlists=1", "verified=1")
    assert "using folder songs" in log.read_text()
    assert "Explicit".encode("utf-16le") not in db.read_bytes()
    assert [struct.unpack_from("<I", pl, 12)[0] for pl in db.read_bytes().split(b"mhyp")[1:]] == [3, 2] * 2
    run("wrote=0")
    (mix / "Explicit.m3u").write_text("Third.wav\n")
    run("playlists=1", "verified=1")
    assert db.read_bytes().count("Explicit".encode("utf-16le")) == 2
    saved = db.read_bytes()
    (mix / "Explicit.m3u").write_text("Gone.wav\n")
    stamp = (mix / "Explicit.m3u").stat().st_mtime + 10
    os.utime(mix / "Explicit.m3u", (stamp, stamp))
    run("playlists=1", "wrote=0")
    assert db.read_bytes() == saved and "keeping previous playlist" in log.read_text()
    for song in (root / "Music").rglob("*.wav"):
        song.unlink()
    saved = db.read_bytes()
    (mix / "bad.mp3").write_bytes(b"bad")
    run("skipped=1", "wrote=0", fail=True)
    assert db.read_bytes() == saved and "no readable songs" in log.read_text()
    print("Folder playlists, moves, removals and unreadable replacement guard passed")

    root = original_root / "root-playlists"
    lists = root / "Playlists"
    mix = lists / "Travel/Chill Rap"
    mix.mkdir(parents=True)
    log = SyncLog(root)
    log.parent.mkdir()
    db = root / "iPod_Control/iTunes/iTunesDB"
    for song in ("Zen.wav", "Alpha.wav"):
        wav(mix / song)
    run("added=2", "playlists=1", "verified=1")
    assert "folder playlist /Playlists/Travel/Chill Rap tracks=2/2" in log.read_text()
    saved = db.read_bytes()
    ids = [row[12:16] + row[108:116] for row in saved.split(b"mhit")[1:]]
    run("kept=2", "playlists=1", "wrote=0")
    assert db.read_bytes() == saved
    (root / "Music").mkdir()
    lists.rename(root / "Music/Playlists")
    run("tracks=2", "moved=2", "playlists=1", "verified=1")
    run("wrote=0", "playlists=1")
    (root / "Music/Playlists").rename(lists)
    run("tracks=2", "moved=2", "playlists=1", "verified=1")
    assert [row[12:16] + row[108:116] for row in db.read_bytes().split(b"mhit")[1:]] == ids
    wav(root / "Music/Outside.wav")
    run("added=1", "kept=2", "removed=0", "playlists=1", "verified=1", FAIL_DIR="/Chill Rap")
    run("tracks=3", "playlists=1")
    lists.rename(root / "hidden")
    wav(root / "Music/Another.wav")
    run("tracks=4", "removed=0", "playlists=1", "verified=1")
    (root / "hidden").rename(lists)
    (mix / "Explicit.m3u8").write_text("Playlists/Travel/Chill Rap/Zen.wav\n")
    run("playlists=1", "verified=1")
    assert db.read_bytes().count("Explicit".encode("utf-16le")) == 2
    assert [struct.unpack_from("<I", pl, 12)[0] for pl in db.read_bytes().split(b"mhyp")[1:]] == [4, 1] * 2
    (mix / "Explicit.m3u8").unlink()
    (mix / "Empty.m3u").write_text("Missing.wav\n")
    wav(lists / "Loose.wav")
    wav(mix.parent / "Parent.wav")
    run("tracks=6", "playlists=2", "verified=1")
    assert "using folder songs" in log.read_text()
    assert [struct.unpack_from("<I", pl, 12)[0] for pl in db.read_bytes().split(b"mhyp")[1:]] == [6, 1, 2] * 2
    saved = db.read_bytes()
    (root / "Music").rename(root / "offline")
    run("wrote=0", fail=True)
    (root / "Music").mkdir()
    run("wrote=0", fail=True)
    assert db.read_bytes() == saved
    print("Root playlists, cross-root moves and incomplete scans passed")

    root = original_root / "moved-list"
    (root / "Music").mkdir(parents=True)
    (root / "Reprise").mkdir()
    wav(root / "Music/Music.wav")
    lists = root / "Playlists/Mixes"
    lists.mkdir(parents=True)
    (lists / "Moved.m3u").write_text("../../Music/Music.wav\n")
    run("added=1", "playlists=1", "verified=1")
    (root / "Music/Playlists").mkdir()
    (root / "Playlists").rename(root / "Music/Playlists/Extra")
    run("playlists=1", "wrote=0", FAIL_OPEN="Moved.m3u")
    run("playlists=1", "verified=1")
    assert "moved playlist" in SyncLog(root).read_text()
    run("playlists=1", "wrote=0")

    lists.mkdir(parents=True)
    (lists / "Other.m3u").write_text("/Music/Music.wav\n/Music/Second.wav\n")
    wav(root / "Music/Second.wav")
    run("playlists=2", "verified=1")
    (root / "Playlists").rename(root / "Music/Playlists/New")
    (root / "Music/Playlists/New/Mixes/Other.m3u").write_text("/Music/Second.wav\n/Music/Music.wav\n")
    run("playlists=3", "verified=1")
    run("playlists=3", "wrote=0")

    root = original_root / "artwork-mix"
    mix = root / "Music/Mixed"
    mix.mkdir(parents=True)
    db = root / "iPod_Control/iTunes/iTunesDB"
    db.parent.mkdir(parents=True)
    db.write_bytes(library())
    art = root / "iPod_Control/Artwork"
    index = art / "ArtworkDB"
    for name, size in (("A", 8), ("B", 8), ("C", 16)):
        (mix / f"{name}.mp3").write_bytes(tagged_mp3(red_png(size)))
    wav(mix / "D.wav")
    (mix / "cover.jpg").write_bytes(jpeg)
    run("added=4", "artwork=3/3", "verified=1")

    def cover_ids():
        return [struct.unpack_from("<I", row, 0x160 - 4)[0]
                for row in db.read_bytes().split(b"mhit")[1:]]

    a, b, c, d = cover_ids()
    assert a == b and len({a, c, d}) == 3 and all((a, c, d))
    run("wrote=0", "artwork=0/0")
    # Simulate the shared artwork saved by older releases.
    legacy = bytearray(db.read_bytes())
    pos = 0
    while (pos := legacy.find(b"mhit", pos)) >= 0:
        struct.pack_into("<H", legacy, pos + 0x258 + 6, 16)
        struct.pack_into("<I", legacy, pos + 0x160, a)
        pos += 4
    db.write_bytes(legacy)
    (mix / "cover.jpg").unlink()
    run("verified=1", "artwork=2/2")
    a, b, c, d = cover_ids()
    assert a == b and a and c and c != a and d == 0
    run("wrote=0")
    partial = bytearray(index.read_bytes())
    struct.pack_into("<I", partial, partial.index(b"mhif") + 16, 4999)
    index.write_bytes(partial)
    (mix / "cover.jpg").write_bytes(jpeg)
    run("verified=1", "artwork=1/1")
    assert cover_ids()[:3] == [a, b, c]
    last = index.read_bytes().split(b"mhii")[-1]
    assert struct.unpack_from("<I", last, 8)[0] == 4
    formats = [struct.unpack_from("<I", node, 12)[0] for node in last.split(b"mhni")[1:]]
    assert formats == [1060, 1061, 1068]
    assert index.with_suffix(".rfs-old").read_bytes() == partial
    run("wrote=0")
    invalid = bytearray(index.read_bytes())
    struct.pack_into("<I", invalid, invalid.index(b"mhif", invalid.index(b"mhif") + 4) + 20, 1)
    index.write_bytes(invalid)
    (mix / "E.mp3").write_bytes(tagged_mp3(red_png(32)))
    assert "Unsupported artwork index" in run("added=1", "verified=1")
    assert index.read_bytes() == invalid
    print("Mixed embedded covers, legacy migration and partial Classic indexes passed")

    # Two covers fit a batch: one sync writes all six and tries the damaged one once.
    root = original_root / "artwork-batches"
    db = root / "iPod_Control/iTunes/iTunesDB"
    index = root / "iPod_Control/Artwork/ArtworkDB"
    for i in range(7):
        folder = root / f"Music/{i}"
        folder.mkdir(parents=True)
        wav(folder / "Track.wav")
        (folder / "cover.jpg").write_bytes(b"damaged" if i == 2 else jpeg)
    normal, exe = exe, small_batches
    run("added=7", "artwork=7/7", "verified=1")
    ids = cover_ids()
    assert ids.count(0) == 1 and len(set(ids)) == 7
    assert index.read_bytes().count(b"mhii") == 6
    assert len(list(index.parent.glob("F1060_*.ithmb"))) == 3
    run("wrote=0", "artwork=0/0")
    exe = normal
    run("wrote=0", "artwork=0/0")
    (root / "Music/7").mkdir()
    wav(root / "Music/7/Track.wav")
    (root / "Music/7/cover.jpg").write_bytes(jpeg)
    before = index.read_bytes()
    run("added=1", "artwork=0/1", "verified=1", MISSING_OPEN="ArtworkDB")
    assert index.read_bytes() == before
    run("wrote=1", "artwork=1/1")
    assert cover_ids().count(0) == 1
    print("Artwork in batches passed")

    # A computer takes the disk at any point. The old library stays, or the new
    # one goes in with the covers so far, and the next sync does the rest.
    base = original_root / "stop"
    for i in range(6):
        folder = base / f"Music/{i}"
        folder.mkdir(parents=True)
        wav(folder / "Track.wav")
        (folder / "cover.jpg").write_bytes(jpeg)
        if i == 1:
            root = base
            run("added=2", "artwork=2/2", "verified=1")
    (base / "Music/0/Track.wav").rename(base / "Music/0/Moved.wav")
    before = (base / "iPod_Control/iTunes/iTunesDB").read_bytes()
    ended = partial = at = 0
    while True:
        at += 1
        root = original_root / "stopped"
        shutil.copytree(base, root)
        db = root / "iPod_Control/iTunes/iTunesDB"
        result = subprocess.run([exe, root], env={**os.environ, "STOP_AT": str(at)},
                                text=True, stdout=subprocess.PIPE)
        stopped = "Stopped," in result.stdout
        incomplete = "Artwork continues" in result.stdout
        assert result.returncode == int(stopped), result.stdout
        assert (db.read_bytes() == before) == stopped, (at, result.stdout)
        assert not list(root.rglob("*.rfs-new")), at
        if stopped or incomplete:
            assert not (stopped and partial), "stopped after artwork began"
            ended += stopped
            partial += incomplete
            run("tracks=6", "removed=0", "verified=1")
        run("tracks=6", "wrote=0", "artwork=0/0")
        ids = cover_ids()
        assert all(ids) and len(set(ids)) == 6, (at, ids)
        shutil.rmtree(root)
        if not (stopped or incomplete):
            break
    assert ended > 10 and partial == 5, (ended, partial)
    print(f"Stops at {at - 1} points passed")

    root = original_root / "artwork-shards"
    mix = root / "Music/Batch"
    mix.mkdir(parents=True)
    art = root / "iPod_Control/Artwork"
    index = art / "ArtworkDB"
    db = root / "iPod_Control/iTunes/iTunesDB"
    # Same size and tags, distinct pictures. Host shards hold 24 covers.
    for i in range(49):
        image = jpeg[:2] + segment(0xFFFE, struct.pack(">I", i)) + jpeg[2:]
        (mix / f"{i:02}.mp3").write_bytes(tagged_mp3(image))
    run("added=49", "artwork=49/49", "art_reads=3", "verified=1")
    assert len(set(cover_ids())) == 49 and 0 not in cover_ids()
    assert index.read_bytes().count(b"mhii") == 49
    assert sorted(p.stat().st_size // 204800 for p in art.glob("F1060_*.ithmb")) == [1, 24, 24]
    data = db.read_bytes()
    index_bytes = index.read_bytes()
    backup = index.with_suffix(".rfs-old")
    index.replace(backup)
    run("wrote=0", "artwork=0/0")
    assert db.read_bytes() == data and index.read_bytes() == index_bytes
    index.rename(backup)
    backup.write_bytes(b"partial")
    run("wrote=0", "backup", "invalid")
    assert not index.exists() and db.read_bytes() == data
    backup.write_bytes(index_bytes)
    mix = mix.rename(mix.with_name("Moved"))
    run("moved=49", "removed=0", "added=0", "verified=1")
    assert [row[12:16] + row[108:116] for row in data.split(b"mhit")[1:]] == [
        row[12:16] + row[108:116] for row in db.read_bytes().split(b"mhit")[1:]
    ]
    run("wrote=0")
    broken = root / "Music/Broken"
    broken.mkdir()
    (broken / "cover.jpg").write_bytes(jpeg)
    (broken / "A.mp3").write_bytes(tagged_mp3(b"\xff\xd8" + bytes(50)))
    run("added=1", "verified=1", "artwork=1/1")
    assert cover_ids()[-1] and index.read_bytes().count(b"mhii") == 99
    run("wrote=0")
    retry = root / "Music/More"
    retry.mkdir()
    for i in range(25):
        (retry / f"{i:02}.mp3").write_bytes((mix / f"{i:02}.mp3").read_bytes())
    run("added=25", "verified=1", "install", "failed", ART_SECOND_FAIL="1")
    assert cover_ids().count(0) == 1
    run("added=0", "verified=1", "artwork=1/1")
    assert 0 not in cover_ids()
    run("wrote=0")
    print("Multiple artwork shards, recovery, folder fallback and unique moves passed")


    root = original_root
    if full:
        root = original_root / "reported-counts"
        regressions.production_counts(root, run, library, wav, episode)
        root = original_root
    if os.getenv("FOLDER_SYNC_STRESS"):
        count = int(os.environ["FOLDER_SYNC_STRESS"])
        root = root / "stress"
        db = root / "iPod_Control/iTunes/iTunesDB"
        db.parent.mkdir(parents=True)
        db.write_bytes(library())
        for i in range(count):
            directory = root / "Music" / f"Album {i // 250}"
            if i % 250 == 0:
                directory.mkdir(parents=True)
            (directory / f"Track {i}.wav").symlink_to(music / "Fourth.wav")
        (root / "Music/Album 0/Mix.m3u").write_text("Track 0.wav\n")
        print(run(f"added={count}", "verified=1", f"progress={count}/{count}",
                  "playlists=0", MISSING_OPEN="Mix.m3u"))
        print(run(f"kept={count}", "wrote=0", MISSING_OPEN="Mix.m3u"))
        print(run(f"kept={count}", "added=0", "playlists=1", "verified=1"))
        print(run(f"kept={count}", "wrote=0"))
