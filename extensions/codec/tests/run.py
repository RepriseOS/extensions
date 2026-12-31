#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Run codec startup, block and FIR tests: python3 tests/run.py SDK."""

import os
import random
import shutil
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

root = Path(__file__).resolve().parent
ext = root.parent
sdk = Path(sys.argv[1]).resolve()
cc = os.environ.get("CC", "cc")
x17 = os.environ.get("X17") or shutil.which("x17")


def run(*args):
    subprocess.run(args, check=True)


def check_pcm(name, got_path, ref_path):
    got = got_path.read_bytes()
    ref = ref_path.read_bytes()
    assert len(got) == len(ref), (name, len(got), len(ref))
    g = struct.unpack(f"<{len(got) // 2}h", got)
    r = struct.unpack(f"<{len(ref) // 2}h", ref)
    diff = max((abs(a - b) for a, b in zip(g, r, strict=True)), default=0)
    assert diff <= 1, (name, diff)


with tempfile.TemporaryDirectory(prefix="codec-tests-") as name:
    work = Path(name)
    exe = work / "test_fir"
    flags = [
        cc,
        "-std=c11",
        "-O2",
        "-Wall",
        "-Wextra",
        "-Werror",
        "-fsanitize=address,undefined",
        "-fno-sanitize=alignment",
        "-Wno-pointer-to-int-cast",
        "-Wno-int-to-pointer-cast",
        f"-I{sdk}",
        f"-I{ext}",
    ]
    run(
        *flags,
        str(root / "test_block.c"),
        str(ext / "block.c"),
        "-o",
        str(work / "test_block"),
    )
    run(str(work / "test_block"))
    run(*flags, str(root / "test_startup.c"), "-o", str(work / "test_startup"))
    run(str(work / "test_startup"))
    run(
        *flags,
        str(root / "test_fir.c"),
        str(ext / "startup.c"),
        str(ext / "rate.c"),
        str(ext / "halve.c"),
        "-o",
        str(exe),
    )
    run(str(exe), str(work))
    wv, wav = ext.parent / "wavpack", ext.parent / "hires-wav"
    run(
        cc,
        "-std=c11",
        "-O2",
        "-fsanitize=address",
        "-DCODEC",
        "-Wno-int-to-pointer-cast",
        "-Wno-pointer-to-int-cast",
        f"-iquote{sdk}",
        f"-I{ext}",
        f"-I{wav}",
        f"-I{wv}",
        f"-I{wv / 'libwavpack'}",
        f"-iquote{wv / 'include'}",
        root / "test_packed.c",
        wav / "wav.c",
        wv / "wv.c",
        *(
            wv / "libwavpack" / f"{n}.c"
            for n in ("words", "unpack", "bits", "float", "metadata")
        ),
        "-o",
        work / "test_packed",
    )
    files = []
    if shutil.which("ffmpeg"):
        for ch in ("1", "2"):
            files.append(work / f"{ch}.wv")
            run(
                "ffmpeg",
                "-v",
                "error",
                "-f",
                "lavfi",
                "-i",
                "sine=frequency=502:duration=0.1",
                "-ac",
                ch,
                "-c:a",
                "wavpack",
                "-frame_size",
                "4096",
                "-sample_fmt",
                "s16p",
                files[-1],
            )
    run(work / "test_packed", *files)
    if x17:
        image = work / "pcm24.x17i"
        run(x17, "image", str(ext / "sm1/pcm24.sm"), "-o", str(image))
        packets = bytearray()
        expected = bytearray()
        for mode in (32, 33):
            for frames in (1, 7, 512):
                samples = struct.pack("<4h", -32768, 32767, 1, -3) * frames
                body = samples[: frames * (2 if mode == 33 else 4)]
                packets += struct.pack("<I", len(body) + 8)
                packets += struct.pack(">HB5x", 2 * frames, mode) + body
                if mode == 33:
                    body = b"".join(
                        struct.pack("<hh", v, v)
                        for (v,) in struct.iter_unpack("<h", body)
                    )
                expected += body
        rng = random.Random(44)
        # ASRC returns byte + 1. Exercise carry through both byte boundaries,
        # the signed wrap during unpacking and the final saturating shift.
        for mode in (0, 1, *range(64, 79), *range(80, 95)):
            bits = 24 if mode < 2 else 32
            limit = 1 << (bits - 1)
            shift = 8 if mode < 2 else mode & 15
            values = [-limit, -limit + 255, -65537, -1, 0, 255, 65535, limit - 1]
            values += [v << shift for v in (-32769, -32768, 32767, 32768)
                       if -limit <= v << shift < limit]
            values += [rng.randrange(-limit, limit) for _ in range(1024 - len(values))]
            order = "big" if mode == 0 else "little"
            body = b"".join(v.to_bytes(bits // 8, order, signed=True) for v in values)
            packets += struct.pack("<I", len(body) + 8)
            seed = rng.getrandbits(32)
            packets += struct.pack(">HBBHH", len(values), mode, 0, seed & 65535, seed >> 16) + body
            for value in values:
                if mode < 2 or mode & 16:
                    for sign in (1, -1):
                        seed = (1664525 * seed + 1013904223) & 0xFFFFFFFF
                        value += sign * (seed >> (32 - shift))
                v = (value + ((1 << shift) // 2)) >> shift
                expected += struct.pack("<h", max(-32768, min(32767, v)))
        for shift in range(9, 15):
            for channels in (1, 2):
                for n in (1, 7, 507, 508, 512):
                    values = [
                        rng.randrange(-(2**31), 2**31) for _ in range(n * channels)
                    ]
                    mode = (128 if channels == 2 else 160) + shift
                    body = struct.pack(f"<{len(values)}i", *values)
                    packets += struct.pack("<I", len(body) + 8)
                    packets += struct.pack(">HB5x", n * 2, mode) + body
                    for i in range(n):
                        for c in (0, channels - 1):
                            v = (values[c * n + i] + (1 << (shift - 1))) >> shift
                            expected += struct.pack("<h", max(-32768, min(32767, v)))
        (work / "packed.pkt").write_bytes(packets)
        run(x17, "play", image, "-p", work / "packed.pkt", "-o", work / "packed.pcm")
        assert (work / "packed.pcm").read_bytes() == expected
        for case in ("raw_514", "raw_610", "trunc_1000"):
            pcm = work / f"{case}.pcm"
            run(
                x17, "play", str(image), "-p", str(work / f"{case}.pkt"), "-o", str(pcm)
            )
            check_pcm(case, pcm, work / f"{case}.ref")
print("Codec startup, block and FIR tests passed")
