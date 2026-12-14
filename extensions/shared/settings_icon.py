#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Render the editable Settings and catalog SVGs as native grayscale masks."""

import argparse
import struct
import subprocess
import zlib
from pathlib import Path
from xml.etree import ElementTree

WIDTH, HEIGHT, SCALE = 78, 121, 8


def chunk(kind, data):
    return (
        struct.pack(">I", len(data))
        + kind
        + data
        + struct.pack(">I", zlib.crc32(kind + data))
    )


def render(source, finish):
    width, height = WIDTH * SCALE, HEIGHT * SCALE
    mask = subprocess.check_output(
        [
            "magick",
            "-background",
            "black",
            "-density",
            str(72 * SCALE),
            str(source),
            "-resize",
            f"{width}x{height}!",
            "-alpha",
            "off",
            "-depth",
            "8",
            "gray:-",
        ]
    )
    if len(mask) != width * height:
        raise ValueError(f"{source}: expected a single mask")

    # Apple's Brightness rays have a roughly two-pixel dark rim. Dilate a
    # separate mask so the rim takes no width from the bright SVG strokes.
    rim = None
    if finish == "stock-rim":
        rim = subprocess.check_output(
            [
                "magick",
                "-size",
                f"{width}x{height}",
                "-depth",
                "8",
                "gray:-",
                "-morphology",
                "Dilate",
                f"Disk:{2 * SCALE}",
                "-depth",
                "8",
                "gray:-",
            ],
            input=mask,
        )
    pixels = bytearray(WIDTH * HEIGHT)
    for y in range(75):
        face = min(235, round(229 - (y - 12) * 1.4))
        for x in range(WIDTH):
            brightness = 0
            for sy in range(SCALE):
                row = (y * SCALE + sy) * width
                for sx in range(SCALE):
                    i = row + x * SCALE + sx
                    coverage = mask[i]
                    lower = mask[i + 4 * width]
                    upper = mask[i - 4 * width] if i >= 4 * width else 0
                    edge = 28 * (255 - lower) // 255
                    surround = rim[i] * 38 if rim is not None else upper * 44
                    brightness += (
                        coverage * (face - edge) + (255 - coverage) * surround // 255
                    )
            pixels[y * WIDTH + x] = round(brightness / (255 * SCALE**2))

    if not any(pixels):
        raise ValueError(f"{source}: empty Settings silhouette")

    for y in range(85, HEIGHT):
        source_y = 154 - y
        opacity = 0.42 * ((128 - y - 0.5) / 40) ** 1.5
        for x in range(WIDTH):
            pixels[y * WIDTH + x] = round(pixels[source_y * WIDTH + x] * opacity)
    rows = b"".join(b"\0" + pixels[i : i + WIDTH] for i in range(0, len(pixels), WIDTH))
    header = struct.pack(">IIBBBBB", WIDTH, HEIGHT, 8, 0, 0, 0, 0)
    return (
        b"\x89PNG\r\n\x1a\n"
        + chunk(b"IHDR", header)
        + chunk(b"IDAT", zlib.compress(rows, 9))
        + chunk(b"IEND", b"")
    )


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--check", action="store_true", help="check the committed PNGs")
    args = parser.parse_args()
    sources = Path(__file__).resolve().parents[1].glob("*/assets/*.svg")
    for source in sorted(sources):
        finish = ElementTree.parse(source).getroot().get("data-finish")
        if finish not in ("stock-rim", "fine-bevel"):
            continue
        png = source.with_suffix(".png")
        data = render(source, finish)
        if args.check:
            if not png.exists() or png.read_bytes() != data:
                raise SystemExit(f"Regenerate {png}")
        else:
            png.write_bytes(data)


if __name__ == "__main__":
    main()
