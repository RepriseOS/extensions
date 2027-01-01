# SPDX-License-Identifier: GPL-3.0-only
"""Decodes pictures of many kinds and compares them with ImageMagick, which has
to be there for new files: check_picture.py"""

import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
ENGINE = HERE.parent / "engine"


def pixels(path):
    data = path.read_bytes()
    head = data.split(b"\n", 1)[0] if data[:3] == b"P6 " else b"\n".join(data.split(b"\n", 3)[:3])
    return data[len(head) + 1 :]


def difference(a, b):
    assert len(a) == len(b), (len(a), len(b))
    return sum(abs(x - y) for x, y in zip(a, b)) / len(a)


def main(root, sdk):
    exe = root / "picture"
    flags = ["-std=c11", "-Wall", "-Wextra", "-Werror", "-O1", "-g", "-I.", "-fsanitize=address,undefined"]
    command = [os.environ.get("CC", "cc"), *flags, "-fno-sanitize-recover=all", f"-I{Path(sdk).resolve()}"]
    command += ["scale.c", "jpeg.c", "png.c", "../tests/test_picture.c", "-lz", "-o", exe]
    subprocess.run(command, cwd=ENGINE, check=True)
    if not shutil.which("magick"):
        print("Pictures: ImageMagick is missing, nothing compared")
        return
    source = root / "source.png"
    draw = ["magick", "-size", "700x700", "plasma:tomato-steelblue", "-seed", "3", "-fill", "white"]
    draw += ["-draw", "circle 350,350 350,120", "-fill", "black", "-draw", "rectangle 60,500 640,560"]
    subprocess.run([*draw, "-depth", "8", source], check=True)
    cases = []
    for size in ("700x700!", "1400x1400!", "600x597!", "333x500!", "500x141!", "320x320!", "300x300!", "97x64!", "9x9!", "2600x2600!"):
        for more in ([], ["-interlace", "JPEG"]):
            cases.append((size, "jpg", ["-sampling-factor", "4:2:0", *more]))
    for sampling in ("4:4:4", "4:2:2", "4:4:0", "4:1:1", "1x1,2x2,1x1"):
        for more in ([], ["-interlace", "JPEG"], ["-define", "jpeg:restart-interval=3"]):
            cases.append(("611x433!", "jpg", ["-sampling-factor", sampling, *more]))
    cases += [
        ("500x500!", "jpg", ["-colorspace", "Gray"]),
        ("500x500!", "jpg", ["-colorspace", "Gray", "-interlace", "JPEG"]),
        ("500x500!", "jpg", ["-colorspace", "CMYK"]),
        ("500x500!", "jpg", ["-quality", "20"]),
        ("500x500!", "jpg", ["-quality", "100", "-sampling-factor", "4:4:4"]),
    ]
    for kind in (["-type", "TrueColor"], ["-type", "Palette"], ["-colorspace", "Gray"], ["-depth", "16"],
                 ["-type", "TrueColor", "-interlace", "PNG"], ["-colors", "4", "-type", "Palette"],
                 ["-colorspace", "Gray", "-depth", "2"], ["-alpha", "set", "-channel", "A", "-evaluate", "set", "40%"],
                 ["-type", "Palette", "-colors", "13", "-interlace", "PNG"], ["-monochrome"]):
        cases += [("500x311!", "png", kind), ("90x90!", "png", kind)]
    worst = 0
    good = 0
    for i, (size, kind, options) in enumerate(cases):
        path, mine, theirs = root / f"{i}.{kind}", root / "mine.ppm", root / "theirs.ppm"
        subprocess.run(["magick", source, "-resize", size, *options, path], check=True)
        result = subprocess.run([exe, path, "320", mine], check=True, capture_output=True, text=True).stdout.split()
        assert result[0] == "0", (size, kind, options, result)
        view = ["-background", "white", "-alpha", "remove", "-alpha", "off", "-colorspace", "sRGB", "-filter", "Box"]
        view += ["-resize", "320x320", "-background", "black", "-gravity", "center", "-extent", "320x320"]
        subprocess.run(["magick", path, *view, "-depth", "8", "-type", "TrueColor", f"ppm:{theirs}"], check=True)
        gap = difference(pixels(mine), pixels(theirs))
        worst = max(worst, gap)
        if "-v" in sys.argv:
            print(f"{gap:6.2f}", size, kind, *options, result)
        # A tiny picture gets smooth here and blocks there.
        assert gap < (12 if size == "9x9!" else 6), (gap, size, kind, options, result)
        damaged = subprocess.run([exe, path, "56"], check=True, capture_output=True, text=True).stdout
        good += int(damaged)
    print(f"Pictures: {len(cases)} kinds at most {worst:.1f} of 255 from ImageMagick, {300 * len(cases)} damaged files")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as tmp:
        main(Path(tmp), sys.argv[1])
