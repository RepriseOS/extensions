#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Compare the fixed-point CELT output against the packed decoder and SM1."""

import os
import random
import re
import shutil
import struct
import subprocess
import sys
import tempfile
from pathlib import Path


def append_filter_vectors(packets, expected):
    # The host libopus build exercises generic Q15. ARMv5E doubles SMULWB.
    rng = random.Random(17)
    with packets.open("ab") as out, expected.open("ab") as ref:
        for n in (1, 2, 137, 312, 648, 959, 960):
            for bits in (26, 32):
                samples = [
                    rng.getrandbits(bits) - (1 << (bits - 1)) for _ in range(2 * n)
                ]
                for mode in (34, 35, 36, 37):
                    channels = 2 if mode < 36 else 1
                    history = [-1825374208, 1825374206][:channels]
                    for gain in (None, 0, 32567, 65536, 0x7FFFFF):
                        header = struct.pack(">HBB", 2 * n, mode, gain is not None)
                        values = history + samples[: channels * n]
                        if gain is not None:
                            values.append(gain)
                        out.write(struct.pack("<I", len(header) + 4 * len(values)))
                        out.write(header)
                        out.write(struct.pack(f"<{len(values)}i", *values))
                        for i in range(n):
                            pair = []
                            for c in range(channels):
                                v = samples[c * n + i] + history[c]
                                v = ((v + 2**31) % 2**32) - 2**31
                                product = v * 27853
                                history[c] = (
                                    product >> 15 if mode & 1 else (product >> 16) * 2
                                )
                                s = max(-32768, min(32767, (v + 2048) >> 12))
                                if gain is not None:
                                    s = max(-32767, min(32767, (s * gain + 32768) >> 16))
                                pair.append(s)
                            ref.write(struct.pack("<hh", pair[0], pair[-1]))


ext = Path(__file__).resolve().parents[1]
sdk = Path(sys.argv[1]).resolve()
x17 = os.environ.get("X17") or shutil.which("x17")
sources = re.findall(r"libopus/[\w/]+\.c\b", (ext / "Makefile").read_text())
with tempfile.TemporaryDirectory() as name:
    work = Path(name)
    exe = work / "q12"
    command = [
        os.environ.get("CC", "cc"),
        "-O2",
        "-DHAVE_CONFIG_H",
        "-DOPUS_SM1_Q12",
        "-Wno-int-to-pointer-cast",
        "-Wno-pointer-to-int-cast",
        f"-iquote{sdk}",
        "-I.",
        "-I../codec",
        "-I../shared/ogg",
        "-iquoteinclude",
        "-Ilibopus",
        "-Ilibopus/celt",
        "-Ilibopus/silk",
        "tests/q12.c",
        "oggopus.c",
        "../shared/ogg/ogg.c",
        "tests/crc.c",
        *dict.fromkeys(sources),
        "-lm",
        "-o",
        exe,
    ]
    subprocess.run(command, cwd=ext, check=True)
    data = subprocess.check_output([exe])
    if x17:
        image, packets, pcm = (work / n for n in ("pcm.x17i", "q12.pkt", "out.pcm"))
        subprocess.run(
            [x17, "image", ext / "../codec/sm1/pcm24.sm", "-o", image], check=True
        )
        with packets.open("wb") as out:
            for i in range(0, len(data), 4064):
                block = data[i : i + 4064]
                out.write(struct.pack("<I", len(block) + 8))
                out.write(struct.pack(">HB5x", len(block) // 4, 76) + block)
        subprocess.run([x17, "play", image, "-p", packets, "-o", pcm], check=True)
        ref = b"".join(
            struct.pack("<h", max(-32768, min(32767, (v + 2048) >> 12)))
            for (v,) in struct.iter_unpack("<i", data)
        )
        assert pcm.read_bytes() == ref
        image = work / "opus.x17i"
        subprocess.run([x17, "image", ext / "sm1/opus.sm", "-o", image], check=True)
        subprocess.run(
            [sys.executable, ext / "../codec/sm1/image.py", image, work / "opus.inc"],
            check=True,
        )
        command[command.index("tests/q12.c")] = "tests/filter.c"
        command[1:1] = ["-DOPUS_SM1_DEEMPHASIS", f"-I{work}", "sm1_packet.c"]
        subprocess.run(command, cwd=ext, check=True)
        expected = work / "expected.pcm"
        subprocess.run([exe, packets, expected], check=True)
        append_filter_vectors(packets, expected)
        subprocess.run(
            [
                x17,
                "play",
                image,
                "-p",
                packets,
                "-o",
                pcm,
                "--configure-arm",
                "--poison",
                "42",
                "--p-entry",
                "65532",
            ],
            check=True,
        )
        assert pcm.read_bytes() == expected.read_bytes()
        if len(sys.argv) > 2:
            dest = Path(sys.argv[2])
            dest.mkdir(exist_ok=True, parents=True)
            for src, filename in (
                (image, "opus.x17i"),
                (packets, "opus.packets"),
                (expected, "opus.pcm"),
            ):
                shutil.copyfile(src, dest / filename)
print("Opus Q12 tests passed")
