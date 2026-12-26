#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Run FLAC host registration and SM1 handoff tests: python3 tests/run.py SDK."""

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
x17 = os.environ.get("X17") or shutil.which("x17")


def run(*args):
    subprocess.run(args, check=True)


def crc8(data):
    c = 0
    for b in data:
        c ^= b
        for _ in range(8):
            c = ((c << 1) ^ 0x07) & 0xFF if c & 0x80 else (c << 1) & 0xFF
    return c


def crc16(data):
    c = 0
    for b in data:
        c ^= b << 8
        for _ in range(8):
            c = ((c << 1) ^ 0x8005) & 0xFFFF if c & 0x8000 else (c << 1) & 0xFFFF
    return c


def make_flac(rate, bits, frames_samples):
    """Build a minimal valid stereo FLAC file with 192-sample verbatim frames."""
    blocksize = 192
    total_samples = blocksize * len(frames_samples)
    assert rate in (44100, 96000)
    assert bits in (16, 24)
    rate_code = 0x9 if rate == 44100 else 0xB
    bits_code = 0x4 if bits == 16 else 0x6

    # STREAMINFO block (last metadata block, type 0, 34 bytes)
    info = bytearray(34)
    struct.pack_into(">HH", info, 0, blocksize, blocksize)
    # min/max framesize left 0 (unknown)
    packed = (rate << 44) | ((2 - 1) << 41) | ((bits - 1) << 36) | total_samples
    info[10:18] = packed.to_bytes(8, "big")
    out = bytearray(b"fLaC")
    out += bytes([0x80, 0x00, 0x00, 34]) + info

    for idx, (left, right) in enumerate(frames_samples):
        assert len(left) == blocksize and len(right) == blocksize
        hdr = bytearray(
            [
                0xFF,
                0xF8,
                (0x1 << 4) | rate_code,
                (0x1 << 4) | (bits_code << 1),
                idx,
            ]
        )
        hdr.append(crc8(hdr))
        body = bytearray(hdr)
        for ch in (left, right):
            body.append(0x02)  # 0 pad + VERBATIM (000001) + 0 wasted
            if bits == 16:
                for s in ch:
                    body += struct.pack(">h", s)
            else:
                for s in ch:
                    u = s & 0xFFFFFF
                    body += bytes([(u >> 16) & 0xFF, (u >> 8) & 0xFF, u & 0xFF])
        body += struct.pack(">H", crc16(body))
        out += body
    return bytes(out)


with tempfile.TemporaryDirectory(prefix="flac-tests-") as name:
    work = Path(name)
    # Generate crc16-table.h and flac.inc (via x17 if present, else stub image)
    crc_h = work / "crc16-table.h"
    crc_h.write_text(
        subprocess.check_output(
            [sys.executable, str(ext / "crc16-table.py")], text=True
        )
    )
    flac_inc = work / "flac.inc"
    flac_x17i = work / "flac.x17i"
    if x17:
        run(x17, "image", str(ext / "sm1/flac.sm"), "-o", str(flac_x17i))
        run(
            sys.executable,
            str(codec_ext / "sm1/image.py"),
            str(flac_x17i),
            str(flac_inc),
        )
    else:
        flac_inc.write_text(
            "static const uint32_t init_words[4][2] = {{0}};\n"
            "static const struct sm1_lane init_lanes[4] = {{0}};\n"
            "static const uint32_t decode_words[4][2] = {{0}};\n"
            "static const struct sm1_lane decode_lanes[4] = {{0}};\n"
        )

    # Synthetic 16-bit/44.1 kHz (2 frames = 384 samples) + 24-bit/96 kHz (1 frame = 192 samples)
    f16_frames = [
        (
            [((i * 317) % 40000) - 20000 for i in range(192)],
            [((i * -251 + 12345) % 40000) - 20000 for i in range(192)],
        ),
        (
            [(((i + 192) * 317) % 40000) - 20000 for i in range(192)],
            [(((i + 192) * -251 + 12345) % 40000) - 20000 for i in range(192)],
        ),
    ]
    f24_frames = [
        (
            [i * 1024 - 90000 for i in range(192)],
            [-i * 768 + 70000 for i in range(192)],
        ),
    ]
    flac16 = work / "test16.flac"
    flac24 = work / "test24.flac"
    low24 = work / "test24-44100.flac"
    low24.write_bytes(make_flac(44100, 24, f24_frames))
    pkt16 = work / "test16.pkt"
    flac16.write_bytes(make_flac(44100, 16, f16_frames))
    flac24.write_bytes(make_flac(96000, 24, f24_frames))

    exe = work / "test_sm1"
    run(
        cc,
        "-std=c11",
        "-O2",
        "-Wall",
        "-Wextra",
        "-Werror",
        "-fsanitize=address,undefined",
        "-fno-sanitize=alignment,shift",
        "-Wno-pointer-to-int-cast",
        "-Wno-int-to-pointer-cast",
        f"-I{work}",
        f"-I{sdk}",
        f"-I{codec_ext}",
        f"-I{ext}",
        f"-I{ext.parent / 'shared'}",
        f"-I{ext / 'include'}",
        f"-I{ext / 'libffmpegFLAC'}",
        str(root / "test_sm1.c"),
        str(ext / "decoder.c"),
        str(ext / "sm1_packet.c"),
        str(ext / "flac.c"),
        str(ext / "crc16.c"),
        str(ext / "libffmpegFLAC/decoder.c"),
        "-o",
        str(exe),
    )
    run(str(exe), str(flac16), str(pkt16), str(flac24), str(low24))

    if x17:
        pcm = work / "test16.pcm"
        run(x17, "play", str(flac_x17i), "-p", str(pkt16), "-o", str(pcm))
        expected = bytearray()
        for left, right in f16_frames:
            for lsamp, rsamp in zip(left, right, strict=True):
                expected += struct.pack("<hh", lsamp, rsamp)
        actual = pcm.read_bytes()
        # The second pass drains each frame through three 64-frame slots.
        assert actual == bytes(expected) * 2, (len(actual), 2 * len(expected))
print("FLAC SM1 handoff tests passed")
