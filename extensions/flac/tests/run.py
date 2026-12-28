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


def make_flac(rate, bits, frames, *, mono_blocksize=None):
    """Build a minimal FLAC with verbatim stereo or supplied mono subframes."""
    blocksize = mono_blocksize or len(frames[0][0])
    block_code = {192: 1, 4096: 12}[blocksize]
    total_samples = blocksize * len(frames)
    assert bits in (16, 24)
    rate_code = {44100: 9, 48000: 10, 96000: 11}[rate]
    bits_code = 0x4 if bits == 16 else 0x6

    # STREAMINFO block (last metadata block, type 0, 34 bytes)
    info = bytearray(34)
    struct.pack_into(">HH", info, 0, blocksize, blocksize)
    # min/max framesize left 0 (unknown)
    stereo = int(mono_blocksize is None)
    packed = (rate << 44) | (stereo << 41) | ((bits - 1) << 36) | total_samples
    info[10:18] = packed.to_bytes(8, "big")
    out = bytearray(b"fLaC")
    out += bytes([0x80, 0x00, 0x00, 34]) + info

    for idx, frame in enumerate(frames):
        if stereo:
            assert len(frame) == 2 and all(len(ch) == blocksize for ch in frame)
        hdr = bytearray(
            [
                0xFF,
                0xF8,
                (block_code << 4) | rate_code,
                (stereo << 4) | (bits_code << 1),
                idx,
            ]
        )
        hdr.append(crc8(hdr))
        body = bytearray(hdr)
        if not stereo:
            body.extend(frame)
        for ch in frame if stereo else ():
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
    full = [work / f"full-{rate}.flac" for rate in (44100, 48000)]
    frame = [([i - 2048 for i in range(4096)], [2048 - i for i in range(4096)])]
    for path, rate in zip(full, (44100, 48000)):
        path.write_bytes(make_flac(rate, 16, frame))

    # Fixed order 1, an initial S24 sample and 191 residuals. Use both
    # a Rice2 parameter above 16 and raw signed escape coding.
    mono = work / "mono.flac"
    pkt24 = work / "mono.pkt"
    bodies, expected24 = [], bytearray()
    seed = 0x12345678
    for escape in (False, True):
        sample = -8388608 if escape else 8388607
        code = "00010010" + format(sample & 0xFFFFFF, "024b")
        code += "000000111111000" if escape else "01000010100"
        for i in range(192):
            if i:
                delta = (i * 193 % 41000) * (1 if escape else -1)
                sample += delta
                if escape:
                    code += format(delta & 0xFFFFFF, "024b")
                else:
                    folded = (delta << 1) ^ (delta >> 31)
                    code += "1" + format(folded, "020b")
            for _ in range(2):
                v = sample << 5
                for sign in (1, -1):
                    seed = (1664525 * seed + 1013904223) & 0xffffffff
                    v += sign * (seed >> 19)
                expected24 += struct.pack("<h", max(-32768, min(32767, (v + 4096) >> 13)))
        code += "0" * (-len(code) % 8)
        bodies.append(int(code, 2).to_bytes(len(code) // 8, "big"))
    mono.write_bytes(make_flac(44100, 24, bodies, mono_blocksize=192))
    exe = work / "test_sm1"
    compile_args = [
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
    ]
    for flags in ([], ["-DFLAC_SM1_MONO24"]):
        run(*compile_args, *flags)
        run(exe, flac16, pkt16, flac24, low24, *full, mono, pkt24)

    if x17:
        pcm = work / "test16.pcm"
        run(x17, "play", str(flac_x17i), "-p", str(pkt16), "-o", str(pcm))
        expected = bytearray()
        for left, right in f16_frames:
            for lsamp, rsamp in zip(left, right, strict=True):
                expected += struct.pack("<hh", lsamp, rsamp)
        actual = pcm.read_bytes()
        # The second pass drains each frame through three 64-frame slots.
        reference = expected * 2 + expected[37 * 4:] + expected[174 * 4:]
        assert actual == reference, (len(actual), len(reference))
        run(x17, "play", flac_x17i, "-p", pkt24, "-o", pcm, "--configure-arm", "--poison", "42")
        assert pcm.read_bytes() == expected24 * 2
print("FLAC SM1 handoff tests passed")
