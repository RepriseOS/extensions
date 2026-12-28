#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Makes assets/fonts/ from fonts of github.com/google/fonts.

    uvx --from fonttools==4.60.1 python tools/bundled_fonts.py FOLDER

FOLDER gets a download of each source when it lacks one. Each font of SOURCES
and STATIC becomes a static regular and bold file with the letters of Apple's languages
outside Chinese, Japanese and Korean, of Romanian and of Vietnamese, without
hinting tables and layout features, as themes/docs/authoring.md describes.

Helvetica draws each character a font lacks. A font with a part of the Greek or
Cyrillic letters loses that part, so that a word keeps one font. A part of the
Vietnamese letters goes too."""

import hashlib
import sys
import urllib.parse
import urllib.request
from pathlib import Path

from fontTools import subset
from fontTools.ttLib import TTFont
from fontTools.ttLib.reorderGlyphs import reorderGlyphs
from fontTools.varLib import instancer

COMMIT = "ba5b6e57f9ba58c967fbe54dafb5eaa12fcc77c9"
OUT = Path(__file__).resolve().parent.parent / "assets" / "fonts"
WEIGHTS = {"": 400, "-bold": 700}
OPTICAL_SIZE = 16
LATIN = (
    "U+0020-007E,U+00A0-017F,U+0218-021B,U+2013-2014,U+2018-201A,U+201C-201E,"
    "U+2022,U+2026,U+20AC,U+2122"
)
# The letters of an alphabet stay only when the font has all of them, with the
# rarer ones that it has.
WHOLE = (
    ("U+0386,U+0388-038A,U+038C,U+038E-03A1,U+03A3-03CE", ""),
    ("U+0401-044F,U+0451-045F", "U+0400,U+0450,U+0490-0491"),
    ("U+01A0-01A1,U+01AF-01B0,U+1EA0-1EF9", ""),
)
# id: folder and file in the repository, SHA-256
SOURCES = {
    "inter": (
        "inter/Inter[opsz,wght].ttf",
        "29160a80ff49ddcab2c97711247e08b1fab27a484a329ce8b813d820dc559031",
    ),
    "roboto": (
        "roboto/Roboto[wdth,wght].ttf",
        "d7598e12c5dbef095ff8272cfc55da0250bd07fbdecbac8a530b9b277872a134",
    ),
    "opensans": (
        "opensans/OpenSans[wdth,wght].ttf",
        "36643644f318a812aab2d2ed3bb98f8cf0872527f835fe9398d95fe6b9adb878",
    ),
    "figtree": (
        "figtree/Figtree[wght].ttf",
        "26ad3db9b31ff7dde67a91ff515d022d2f495cd506590699cf264f0bfe6fb714",
    ),
    "lexend": (
        "lexend/Lexend[wght].ttf",
        "3add53e641fbc81da64da4bb254285e2831b52b029527bc0714e2b9610832ee6",
    ),
    "atkinson": (
        "atkinsonhyperlegiblenext/AtkinsonHyperlegibleNext[wght].ttf",
        "5a455d1cfa099b601ab70751bb9673e8fe1854dc4500c80e1a220d0d75e31745",
    ),
    "nunito": (
        "nunito/Nunito[wght].ttf",
        "bb55a5ca5c2042335b3991af27c4d0705d0ef41cac6164ac737fd8f2a1e85207",
    ),
    "baloo2": (
        "baloo2/Baloo2[wght].ttf",
        "d47a6852548059b1db49a1319d06d499d546c3fa2237cf9eee9c43c8abb025c2",
    ),
    "literata": (
        "literata/Literata[opsz,wght].ttf",
        "b41138c9373112f32abb589cc22e8674b06ed4048b0c513be922bdd26f274440",
    ),
    "gelasio": (
        "gelasio/Gelasio[wght].ttf",
        "4daecea457258c9ebeb8bc99ed3fd24353618bfad3ea4b93fa0b5d0468fc04e4",
    ),
}

# Fonts with a file for each weight, cut like SOURCES.
# file: path in the repository, SHA-256
STATIC = {
    "comicneue": (
        "comicneue/ComicNeue-Regular.ttf",
        "a0ee5a37c8b27c4db0700137d928598b1e23b0089e1546a8961909176b779360",
    ),
    "comicneue-bold": (
        "comicneue/ComicNeue-Bold.ttf",
        "3e7e5fccfd7e0788f317b43312151c1bd5cf058c9697a8d83eac3939050bd61e",
    ),
}

# Fonts whose licence reserves their name for unchanged files. These are copies.
# file: commit, path in the repository, SHA-256
ORIGINALS = {
    "varelaround": (
        COMMIT,
        "varelaround/VarelaRound-Regular.ttf",
        "e1e47eb66dbc2ddc106661338e712d9176c9e83c669a82fde155324823d03aa2",
    ),
    "comfortaa": (
        "d76415e6d10823546b8d0029bef09921eed0cbce",
        "comfortaa/Comfortaa-Regular.ttf",
        "6f4c00a5fedd7c521cdd7948bde0050ad58d3928ada1f7bc6a5f14600c08bc2f",
    ),
    "comfortaa-bold": (
        "d76415e6d10823546b8d0029bef09921eed0cbce",
        "comfortaa/Comfortaa-Bold.ttf",
        "b8d849e1dce6d8d6f9f4430d677d1c0d95c2bdda141cb6f0f169ae6cbf48a7be",
    ),
    "orbitron": (
        "c8e3197f63e4ff7b487f69f76cf17bcc023c980c",
        "orbitron/Orbitron-Regular.ttf",
        "5cb600fd587eb95dad4de7586a19829f92575ac2fee806dc4e741644de6850f0",
    ),
    "orbitron-bold": (
        "c8e3197f63e4ff7b487f69f76cf17bcc023c980c",
        "orbitron/Orbitron-Bold.ttf",
        "f7b8cee3c4c2b21a9ab8dfc6c3c8731bf4f7633698cac007322c11dc2df38bcd",
    ),
}


def fetch(
    folder: Path, name: str, path: str, digest: str, commit: str = COMMIT
) -> Path:
    file = folder / f"{name}.ttf"
    if not file.exists():
        url = "https://raw.githubusercontent.com/google/fonts/"
        url += f"{commit}/ofl/{urllib.parse.quote(path)}"
        with urllib.request.urlopen(url, timeout=60) as response:
            file.write_bytes(response.read())
    if hashlib.sha256(file.read_bytes()).hexdigest() != digest:
        sys.exit(f"{file}: SHA-256 differs from the one in this script")
    return file


def make(source: Path, weight: int, out: Path) -> None:
    font = TTFont(source, recalcTimestamp=False)
    axes = {axis.axisTag: axis.defaultValue for axis in font["fvar"].axes}
    axes["wght"] = weight
    if "opsz" in axes:
        axes["opsz"] = OPTICAL_SIZE
    cut(instancer.instantiateVariableFont(font, axes), out)


def cut(font: TTFont, out: Path) -> None:
    options = subset.Options(hinting=False, layout_features=[], recalc_bounds=True)
    subsetter = subset.Subsetter(options)
    subsetter.populate(unicodes=subset.parse_unicodes(LATIN))
    covered = font.getBestCmap().keys()
    for letters, rare in WHOLE:
        if covered >= set(subset.parse_unicodes(letters)):
            subsetter.populate(unicodes=subset.parse_unicodes(letters))
            subsetter.populate(unicodes=subset.parse_unicodes(rare))
    subsetter.subset(font)
    # Accented letters name their parts by the order the file has.
    font["glyf"].ensureDecompiled(recurse=True)
    # In the order of their characters: Apple keeps a table per size from the
    # lowest glyph index in use to the highest.
    first = [font.getGlyphOrder()[0], *dict.fromkeys(font.getBestCmap().values())]
    rest = [glyph for glyph in font.getGlyphOrder() if glyph not in first]
    reorderGlyphs(font, list(dict.fromkeys(first)) + rest)
    font.save(out)


def main() -> None:
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    folder = Path(sys.argv[1])
    folder.mkdir(parents=True, exist_ok=True)
    OUT.mkdir(exist_ok=True)
    for name, (path, digest) in SOURCES.items():
        source = fetch(folder, name, path, digest)
        for suffix, weight in WEIGHTS.items():
            out = OUT / f"{name}{suffix}.ttf"
            make(source, weight, out)
            print(f"{out.name}: {out.stat().st_size:,} bytes")
    for name, (path, digest) in STATIC.items():
        out = OUT / f"{name}.ttf"
        source = fetch(folder, name, path, digest)
        cut(TTFont(source, recalcTimestamp=False), out)
        print(f"{out.name}: {out.stat().st_size:,} bytes")
    for name, (commit, path, digest) in ORIGINALS.items():
        out = OUT / f"{name}.ttf"
        out.write_bytes(fetch(folder, name, path, digest, commit).read_bytes())
        print(f"{out.name}: {out.stat().st_size:,} bytes")


if __name__ == "__main__":
    main()
