# SPDX-License-Identifier: GPL-3.0-only
"""Build seekable OFL bitmap fonts from the sources identified in NOTICE.

Save Noto-3D-watch.ttf as color.ttf (use the Git LFS download), NotoColorEmoji.ttf
as flat.ttf and Noto Emoji as mono.ttf alongside Unicode 17.0 emoji-test.txt.
Both colour fonts use assets/LICENSE.emoji-colour. The other licences are
assets/LICENSE.emoji-mono and assets/LICENSE.unicode.

Build with fontTools 4.69.1, uharfbuzz 0.57.0 and Pillow 13.0.0
(FreeType 2.14.3, RAQM 0.11.0, HarfBuzz 14.5.0).
"""

import hashlib
import io
import struct
import sys
from pathlib import Path

import uharfbuzz as hb
from fontTools.ttLib import TTFont
from PIL import Image, ImageDraw, ImageFont

SIZE = 15
BUCKET = 384
ROOT = Path(__file__).resolve().parents[1]


def source(name, digest):
    path = Path(sys.argv[1]) / name
    data = path.read_bytes()
    if hashlib.sha256(data).hexdigest() != digest:
        raise ValueError(f"Unexpected version of {name}")
    return data


def glyph(font, text):
    buffer = hb.Buffer()
    buffer.add_str(text)
    buffer.guess_segment_properties()
    hb.shape(font, buffer)
    space = font.get_nominal_glyph(32)
    ids = [g.codepoint for g in buffer.glyph_infos if g.codepoint != space]
    return ids[0] if len(ids) == 1 else 0


def pack(image, colour):
    image = image.crop(image.getbbox())
    # Filter the original strike once, with premultiplied alpha.
    image.thumbnail((SIZE, SIZE), Image.Resampling.LANCZOS, reducing_gap=None)
    out = Image.new(image.mode, (SIZE, SIZE))
    out.paste(image, ((SIZE - image.width) // 2, (SIZE - image.height) // 2))
    alpha = out.getchannel("A") if colour else out
    mask = alpha.tobytes()
    if not colour:
        return mask
    rgb = out.convert("RGB").tobytes()
    return (
        b"".join(
            struct.pack(
                "<H",
                ((r * 31 + 127) // 255) << 11
                | ((g * 63 + 127) // 255) << 5
                | (b * 31 + 127) // 255,
            )
            for r, g, b in zip(rgb[::3], rgb[1::3], rgb[2::3])
        )
        + mask
    )


def build(name, data, strings):
    colour = name != "mono"
    shaping = hb.Font(hb.Face(data))
    if colour:
        font = TTFont(io.BytesIO(data))
        if name == "flat":
            images = font["CBDT"].strikeData[0]
        else:
            images = font["sbix"].strikes[55].glyphs
    else:
        face = ImageFont.truetype(
            io.BytesIO(data), 96, layout_engine=ImageFont.Layout.RAQM
        )
        face.set_variation_by_axes([700])
    buckets = [bytearray() for _ in range(256)]
    pixels = {}
    for key, text in sorted(strings.items()):
        index = glyph(shaping, text)
        if not index:
            continue
        if colour:
            bitmap = images.get(font.getGlyphName(index))
            if bitmap is None:
                continue
            if name == "colour":
                if bitmap.graphicType == "dupe":
                    bitmap = images[bitmap.referenceGlyphName]
                if bitmap.graphicType != "png ":
                    continue
            image = Image.open(io.BytesIO(bitmap.imageData)).convert("RGBA")
        else:
            image = Image.new("L", (256, 256))
            ImageDraw.Draw(image).text(
                (128, 128), text, font=face, anchor="mm", fill=255
            )
        if not image.getbbox():
            continue
        tile = pack(image, colour)
        slot = pixels.setdefault(tile, len(pixels))
        if len(key) > 32:
            raise ValueError("emoji key too long")
        h = 0
        for byte in key:
            h = (h * 131 + byte) & 0xFFFFFFFF
        h = (h ^ (h >> 16) ^ (h >> 8)) & 255
        buckets[h].extend(struct.pack("<HB", slot, len(key)) + key)
    with (ROOT / "glyphs" / f"emoji-{name}.bin").open("wb") as file:
        for bucket in buckets:
            if len(bucket) > BUCKET:
                raise ValueError("lookup bucket overflow")
            file.write(bucket.ljust(BUCKET, b"\0"))
        file.writelines(pixels)
    print(name, len(pixels), "distinct tiles", file.name)


if __name__ == "__main__":
    tests = source(
        "emoji-test.txt",
        "1d8a944f88d7952f7ef7c5167fef3c67995bcae24543949710231b03a201acda",
    )
    strings = {}
    for line in tests.decode().splitlines():
        if "; fully-qualified" in line:
            text = "".join(chr(int(c, 16)) for c in line.split(";")[0].split())
            strings[text.replace("\ufe0f", "").encode()] = text
    symbols = sorted(
        ord(t) for t in strings.values() if len(t) == 1 and ord(t) < 0x10000
    )
    with (ROOT / "emoji_symbols.inc").open("w") as file:
        print("/* Unicode Emoji 17.0, see assets/LICENSE.unicode. */", file=file)
        for i in range(0, len(symbols), 8):
            print(
                ", ".join(f"0x{cp:04x}" for cp in symbols[i : i + 8]) + ",", file=file
            )
    build(
        "colour",
        source(
            "color.ttf",
            "d5934469c144a951d26be9ae7173a702a6231418e18bfb395fbda3683891838c",
        ),
        strings,
    )
    build(
        "flat",
        source(
            "flat.ttf",
            "15671215ab769fdc7162a045d56fd7d7e477c51b04e6b3c761d914d8fdd6cc44",
        ),
        strings,
    )
    build(
        "mono",
        source(
            "mono.ttf",
            "de6c18832938afc99caf132b39d6a30a19bac7f2e812e28db2535b4608d27551",
        ),
        strings,
    )
