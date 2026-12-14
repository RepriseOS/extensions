#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Render moon.png, the icon of the Now Playing timer: Cupertino Icons moon_fill
fitted into an 11 x 11 grayscale coverage mask. Drawing uses
ImageMagick's `magick`; the font (CupertinoIcons.ttf from the Flutter
`cupertino_icons` package, MIT, see LICENSE.cupertino-icons) is not in the
repository.

    python3 assets/render.py --font CupertinoIcons.ttf
    python3 assets/render.py --font CupertinoIcons.ttf --check
"""

import argparse
import os
import struct
import subprocess
import sys
import zlib
from pathlib import Path

HERE = Path(__file__).resolve().parent
OUT = HERE / "moon.png"
SIZE = 11
MOON_FILL = 0xF719


def render(font):
    pixels = subprocess.run(
        [
            "magick",
            "-background",
            "black",
            "-fill",
            "white",
            "-font",
            font,
            "-pointsize",
            "400",
            f"label:{chr(MOON_FILL)}",
            "-trim",
            "+repage",
            "-resize",
            f"{SIZE}x{SIZE}",
            "-gravity",
            "Center",
            "-extent",
            f"{SIZE}x{SIZE}",
            "-colorspace",
            "gray",
            "-depth",
            "8",
            "gray:-",
        ],
        check=True,
        capture_output=True,
    ).stdout
    if len(pixels) != SIZE * SIZE:
        sys.exit(f"magick returned {len(pixels)} bytes, not {SIZE * SIZE}")
    return png(pixels)


def png(gray):
    """An 8-bit grayscale PNG of SIZE x SIZE, byte for byte the same each run."""

    def chunk(kind, body):
        return struct.pack(">I", len(body)) + kind + body + struct.pack(
            ">I", zlib.crc32(kind + body)
        )

    rows = b"".join(b"\0" + gray[y * SIZE : (y + 1) * SIZE] for y in range(SIZE))
    return (
        b"\x89PNG\r\n\x1a\n"
        + chunk(b"IHDR", struct.pack(">IIBBBBB", SIZE, SIZE, 8, 0, 0, 0, 0))
        + chunk(b"IDAT", zlib.compress(rows, 9))
        + chunk(b"IEND", b"")
    )


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument(
        "--font", default=os.environ.get("CUPERTINO_ICONS"), help="CupertinoIcons.ttf"
    )
    parser.add_argument("--check", action="store_true", help="fail when moon.png differs")
    args = parser.parse_args()
    if not args.font:
        sys.exit("give the font with --font or CUPERTINO_ICONS")
    data = render(args.font)
    if args.check:
        if not OUT.exists() or OUT.read_bytes() != data:
            sys.exit(f"{OUT.name} is out of date: run {Path(__file__).name}")
        return
    OUT.write_bytes(data)


if __name__ == "__main__":
    main()
