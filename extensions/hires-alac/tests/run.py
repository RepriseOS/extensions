#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Run the Hi-Res ALAC host tests: python3 tests/run.py SDK.

Builds MP4 files around uncompressed ALAC frames, with the layouts the
framer has to read, and checks which files the extension takes, the packets
it frames, its seeks and the decoded samples. With ffmpeg on the PATH it
also decodes ffmpeg's compressed ALAC and compares it with the source."""

import os
import shutil
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

root = Path(__file__).resolve().parent
ext = root.parent
codec_ext = ext.parent / "codec"
sdk = Path(sys.argv[1]).resolve()
cc = os.environ.get("CC", "cc")
ffmpeg = shutil.which("ffmpeg")


def run(*args):
    subprocess.run([str(a) for a in args], check=True)


class Bits:
    def __init__(self):
        self.value = 0
        self.count = 0

    def put(self, width, value):
        self.value = self.value << width | (value & ((1 << width) - 1))
        self.count += width

    def bytes(self):
        pad = -self.count % 8
        return (self.value << pad).to_bytes((self.count + pad) // 8, "big")


def alac_frame(channels, bits, frame_length):
    """An uncompressed ALAC frame of the samples in `channels`, and the end tag."""
    frames = len(channels[0])
    w = Bits()
    w.put(3, len(channels) - 1)
    w.put(4, 0)
    w.put(12, 0)
    w.put(1, frames != frame_length)  # the frame states its length
    w.put(2, 0)  # no shifted-out low bytes
    w.put(1, 1)  # not compressed
    if frames != frame_length:
        w.put(32, frames)
    for i in range(frames):
        for samples in channels:
            w.put(bits, samples[i])
    w.put(3, 7)  # ID_END
    return w.bytes()


def box(kind, *payload):
    data = b"".join(payload)
    return struct.pack(">I4s", 8 + len(data), kind) + data


def full(kind, version, flags, *payload):
    return box(kind, bytes([version]) + flags.to_bytes(3, "big"), *payload)


def alac_config(frame_length, bits, channels, rate, compatible=0, kb=14):
    return struct.pack(
        ">IBBBBBBHIII",
        frame_length,
        compatible,
        bits,
        40,
        10,
        kb,
        channels,
        255,
        0,
        0,
        rate,
    )


def sample_entry(kind, config, channels, bits, rate, version=0, wave=False):
    inner = full(b"alac", 0, 0, config)
    if wave:
        inner = box(b"wave", box(b"frma", b"alac"), inner, box(b"\0\0\0\0"))
    sound = struct.pack(">HHI", version, 0, 0)
    sound += struct.pack(">HHhHI", channels, bits, 0, 0, (rate & 0xFFFF) << 16)
    if version == 1:
        sound += bytes(16)
    return box(kind, bytes(6), struct.pack(">H", 1), sound, inner)


def track(handler, entry, timescale, times, chunk_plan, sizes, offsets, wide):
    stsd = full(b"stsd", 0, 0, struct.pack(">I", 1), entry)
    stts = full(
        b"stts",
        0,
        0,
        struct.pack(">I", len(times)),
        b"".join(struct.pack(">II", n, d) for n, d in times),
    )
    runs = []
    for i, n in enumerate(chunk_plan):
        if not runs or runs[-1][1] != n:
            runs.append((i + 1, n))
    stsc = full(
        b"stsc",
        0,
        0,
        struct.pack(">I", len(runs)),
        b"".join(struct.pack(">III", first, n, 1) for first, n in runs),
    )
    stsz = full(
        b"stsz",
        0,
        0,
        struct.pack(">II", 0, len(sizes)),
        b"".join(struct.pack(">I", s) for s in sizes),
    )
    if wide:
        stco = full(
            b"co64",
            0,
            0,
            struct.pack(">I", len(offsets)),
            b"".join(struct.pack(">Q", o) for o in offsets),
        )
    else:
        stco = full(
            b"stco",
            0,
            0,
            struct.pack(">I", len(offsets)),
            b"".join(struct.pack(">I", o) for o in offsets),
        )
    stbl = box(b"stbl", stsd, stts, stsc, stsz, stco)
    minf = box(b"minf", full(b"smhd", 0, 0, bytes(4)), stbl)
    duration = sum(n * d for n, d in times)
    mdhd = full(b"mdhd", 0, 0, struct.pack(">IIIIHH", 0, 0, timescale, duration, 0, 0))
    hdlr = full(b"hdlr", 0, 0, struct.pack(">I4s", 0, handler), bytes(12), b"Sound\0")
    return box(b"trak", full(b"tkhd", 0, 7, bytes(80)), box(b"mdia", mdhd, hdlr, minf))


def m4a(
    packets,
    times,
    entry,
    rate,
    chunk_plan=None,
    gaps=None,
    moov_first=False,
    wide=False,
    large_mdat=False,
    text_track=False,
):
    """An .m4a file of `packets`, grouped into chunks by `chunk_plan`, with
    `gaps[i]` filler bytes before chunk i (another track's data)."""
    chunk_plan = chunk_plan or [len(packets)]
    gaps = gaps or {}
    sizes = [len(p) for p in packets]
    ftyp = box(b"ftyp", b"M4A ", struct.pack(">I", 0), b"M4A mp42isom")

    def build(offsets):
        traks = []
        if text_track:
            traks.append(
                track(
                    b"text",
                    box(b"text", bytes(8)),
                    1000,
                    [(1, 1)],
                    [1],
                    [1],
                    [0],
                    False,
                )
            )
        traks.append(
            track(b"soun", entry, rate, times, chunk_plan, sizes, offsets, wide)
        )
        return box(b"moov", full(b"mvhd", 0, 0, bytes(96)), *traks)

    body = bytearray()
    starts = []
    index = 0
    for i, n in enumerate(chunk_plan):
        body += b"\xa5" * gaps.get(i, 0)
        starts.append(len(body))
        for p in packets[index : index + n]:
            body += p
        index += n
    mdat_header = 16 if large_mdat else 8

    def mdat():
        if large_mdat:
            return struct.pack(">I4sQ", 1, b"mdat", 16 + len(body)) + body
        return box(b"mdat", bytes(body))

    if moov_first:
        moov_size = len(build([0] * len(chunk_plan)))
        base = len(ftyp) + moov_size + mdat_header
        offsets = [base + s for s in starts]
        return ftyp + build(offsets) + mdat()
    base = len(ftyp) + mdat_header
    offsets = [base + s for s in starts]
    return ftyp + mdat() + build(offsets)


def signal(frames, channels, bits, seed):
    top = 1 << (bits - 1)
    out = []
    for c in range(channels):
        x = (seed * 7919 + c * 104729) & 0xFFFFFFFF
        samples = []
        for i in range(frames):
            x = (x * 1103515245 + 12345) & 0xFFFFFFFF
            s = ((x >> 7) % (2 * top)) - top
            if i % 97 == 0:
                s = top - 1 if (i // 97) % 2 else -top  # full scale both ways
            samples.append(s)
        out.append(samples)
    return out


def packetize(channels, bits, frame_length):
    frames = len(channels[0])
    packets, times = [], []
    for start in range(0, frames, frame_length):
        part = [c[start : start + frame_length] for c in channels]
        packets.append(alac_frame(part, bits, frame_length))
        n = len(part[0])
        if times and times[-1][1] == n:
            times[-1] = (times[-1][0] + 1, n)
        else:
            times.append((1, n))
    return packets, times


def expected_pcm(channels, bits):
    shift = 29 - bits
    out = bytearray()
    for i in range(len(channels[0])):
        for c in channels:
            out += struct.pack("<i", c[i] << shift)
    return bytes(out)


def case(
    work, name, rate, channels_n, bits, frames, frame_length=4096, seed=1, **layout
):
    channels = signal(frames, channels_n, bits, seed)
    packets, times = packetize(channels, bits, frame_length)
    entry = sample_entry(
        b"alac",
        alac_config(frame_length, bits, channels_n, rate),
        channels_n,
        bits,
        rate,
        layout.pop("version", 0),
        layout.pop("wave", False),
    )
    path = work / f"{name}.m4a"
    path.write_bytes(m4a(packets, times, entry, rate, **layout))
    pcm = work / f"{name}.pcm"
    pcm.write_bytes(expected_pcm(channels, bits))
    return path, pcm, max(len(p) for p in packets)


def apple_case(work, name, rate=44100, channels_n=2, bits=24, kind=b"alac", **config):
    channels = signal(300, channels_n, bits, 3)
    packets, times = packetize(channels, bits, 4096)
    entry = sample_entry(
        kind,
        alac_config(4096, bits, channels_n, rate, **config),
        channels_n,
        bits,
        rate,
    )
    path = work / f"{name}.m4a"
    path.write_bytes(m4a(packets, times, entry, rate))
    return path


with tempfile.TemporaryDirectory(prefix="hires-alac-tests-") as name:
    work = Path(name)
    exe = work / "test_hires_alac"
    run(
        cc,
        "-std=gnu11",
        "-O1",
        "-g",
        "-Wall",
        "-Wextra",
        "-Werror",
        "-fsanitize=address,undefined",
        "-fno-sanitize-recover=all",
        "-fno-sanitize=alignment,shift",
        "-Wno-pointer-to-int-cast",
        "-Wno-int-to-pointer-cast",
        f"-I{sdk}",
        f"-I{codec_ext}",
        f"-I{ext}",
        f"-I{ext / 'include'}",
        f"-I{ext / 'libalac'}",
        root / "test_hires_alac.c",
        ext / "main.c",
        ext / "mp4.c",
        ext / "libalac/alac.c",
        "-o",
        exe,
    )
    run(exe, "claims")

    plays = [
        # name, rate, channels, bits, frames, options; block sizes vary below
        ("s24-44k", 44100, 2, 24, 4096 * 3 + 1000, {}),
        ("s24-48k-front", 48000, 2, 24, 4096 * 2, {"moov_first": True}),
        ("m24-96k", 96000, 1, 24, 5000, {"wide": True, "large_mdat": True}),
        ("s16-96k", 96000, 2, 16, 4096 + 17, {"version": 1}),
        ("s16-88k-wave", 88200, 2, 16, 3000, {"wave": True}),
        (
            "s24-chunks",
            44100,
            2,
            24,
            4096 * 5 + 5,
            {"chunk_plan": [2, 2, 1, 1], "gaps": {1: 33, 3: 4}, "text_track": True},
        ),
        (
            "s24-small",
            44100,
            2,
            24,
            1152 * 7 + 100,
            {"frame_length": 1152, "chunk_plan": [3, 1, 4], "moov_first": True},
        ),
    ]
    for case_name, rate, channels_n, bits, frames, options in plays:
        path, pcm, largest = case(
            work, case_name, rate, channels_n, bits, frames, **options
        )
        # The library reads 512 KB blocks; smaller ones split more packets
        # across blocks. The smallest holds the largest packet, as the
        # library's do (CODEC_CHUNK_MAX).
        for block in (1 << 19, 65536, 30011, largest):
            run(exe, "play", path, pcm, rate, channels_n, bits, block)

    apple = [
        apple_case(work, "s16-44k", bits=16),
        apple_case(work, "s16-48k", rate=48000, bits=16),
        apple_case(work, "s24-192k", rate=192000),
        apple_case(work, "s24-7k", rate=7000),
        apple_case(work, "aac", kind=b"mp4a"),
        apple_case(work, "compat1", compatible=1),
        apple_case(work, "kb0", kb=0),
        apple_case(work, "s20", bits=20),
        apple_case(work, "s32", bits=32),
        apple_case(work, "6ch", channels_n=6, bits=16, rate=96000),
    ]
    good, _, _ = case(work, "damage-source", 44100, 2, 24, 4096 * 2 + 10)
    data = good.read_bytes()
    damaged = work / "truncated.m4a"
    damaged.write_bytes(data[: len(data) - 40])
    apple.append(damaged)
    garbage = work / "garbage.m4a"
    garbage.write_bytes(bytes(range(256)) * 64)
    apple.append(garbage)
    empty = work / "empty.m4a"
    empty.write_bytes(b"")
    apple.append(empty)
    for path in apple:
        run(exe, "apple", path)
    # Every prefix of a file is read without overrunning it.
    run(exe, "prefixes", good)

    if ffmpeg:
        for bits, rate, sample_fmt, codec in (
            (24, 44100, "s32", "pcm_s24le"),
            (24, 96000, "s32", "pcm_s24le"),
            (16, 96000, "s16", "pcm_s16le"),
        ):
            channels = signal(rate // 2, 2, bits, bits + rate)
            # Smooth the noise so that the encoder's predictor has work to do.
            for c in channels:
                for i in range(1, len(c)):
                    c[i] = (c[i - 1] * 3 + c[i]) // 4
            raw = work / f"ff-{bits}-{rate}.raw"
            raw.write_bytes(
                b"".join(
                    struct.pack("<i", s << (32 - bits))
                    for pair in zip(*channels, strict=True)
                    for s in pair
                )
            )
            out = work / f"ff-{bits}-{rate}.m4a"
            fmt = "s32le"
            run(
                ffmpeg,
                "-v",
                "error",
                "-f",
                fmt,
                "-ar",
                rate,
                "-ac",
                2,
                "-i",
                raw,
                "-sample_fmt",
                sample_fmt + "p",
                "-bits_per_raw_sample",
                bits,
                "-c:a",
                "alac",
                out,
            )
            pcm = work / f"ff-{bits}-{rate}.pcm"
            pcm.write_bytes(expected_pcm(channels, bits))
            run(exe, "play", out, pcm, rate, 2, bits, 65536)
        print("Hi-Res ALAC: ffmpeg's compressed ALAC decodes bit-exact")
    else:
        print("Hi-Res ALAC: ffmpeg not found, compressed ALAC skipped")
print("Hi-Res ALAC host tests passed")
