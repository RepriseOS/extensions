# SPDX-License-Identifier: GPL-3.0-only
"""Style prefix layout and the Classic defaults."""

import re
import struct
import unittest
from pathlib import Path

import fixtures  # noqa: F401
from rvt import rvtfile as format
from rvt import style, theme

APPEARANCE = Path(__file__).resolve().parents[2] / "extensions" / "appearance"
STYLE_C = APPEARANCE / "stock_color.c"


def classic(appearance):
    """Colours, flags and palettes of the Classic appearance."""
    colors = style.COLOR_DEFAULTS[appearance]
    palettes = {
        name: theme.accent_palette(name, appearance, colors, None, False, appearance)
        for name in style.ACCENTS
    }
    return colors, 0, palettes


class StyleTests(unittest.TestCase):
    def test_prefix_follows_the_header_offsets(self):
        self.assertEqual(style.FLAGS_OFFSET, 64)
        self.assertEqual(style.PALETTE_OFFSET, 68)
        self.assertEqual(style.TINT_OFFSET, 428)
        self.assertEqual(style.STYLE_BYTES, 1068)
        colors, flags, palettes = classic("light")
        data = style.encode(
            dict(colors, icon_tint="#ff4477"),
            6,
            palettes,
            {0: "icon_tint", 3: "background", 9: "cover_border"},
        )
        self.assertEqual(len(data), format.STYLE_BYTES)
        self.assertEqual(
            data[:64].hex(),
            "ffffffff000000ff236cc5ff3185d0ffffffffff236cc5ff7e8183ffff4477ff"
            "3a92f9ff1e5da3ff87bdfbff6d6d6dff474747ffe3e3e3ffd1d1d1ffdce8f6ff",
        )
        self.assertEqual(struct.unpack_from("<I", data, 64)[0], 6)
        # Blue is the first accent; its light palette is Classic's.
        self.assertEqual(
            data[68:104].hex(),
            "236cc5ff3185d0ff236cc5ffffffffff3185d0ff3a92f9ff1e5da3ff87bdfbffdce8f6ff",
        )
        tints = data[428:]
        self.assertEqual((tints[0], tints[3], tints[9]), (8, 1, 7))
        self.assertEqual(sum(tints), 16)

    def test_classic_dark_and_accent_defaults(self):
        colors, flags, palettes = classic("dark")
        data = style.encode(colors, flags, palettes, {})
        self.assertEqual(
            data[:44].hex(),
            "181818ffe8e8e8ff00a1ffff00a1ffffffffffff00a1ffff383838ff00a1ffff"
            "06a0f8ff0863acff68c5fbff",
        )
        self.assertEqual(style.accent_builtin("teal", "dark"), ("#00787d", "#40d2d7"))
        # Yellow's bright fill keeps its own light bar.
        self.assertEqual(
            [palettes["yellow"][role] for role in style.BAR_ROLES],
            ["#e89f08", "#a77d03", "#f4d087"],
        )
        self.assertEqual(
            palettes["teal"],
            {
                "accent_fill": "#00787d",
                "accent_text": "#40d2d7",
                "selection": "#00787d",
                "on_accent": "#ffffff",
                "icon_tint": "#40d2d7",
                "selection_start": "#05a9b2",
                "selection_end": "#086b71",
                "selection_top_line": "#67cbd0",
                "accent_wash": "#123031",
            },
        )
        self.assertEqual(
            theme.accent_palette(
                "teal",
                "dark",
                dict(colors, selection="#101010", on_accent="#000000"),
                None,
                False,
                "dark",
            ),
            {
                "accent_fill": "#00787d",
                "accent_text": "#40d2d7",
                "selection": "#00787d",
                "on_accent": "#000000",
                "icon_tint": "#40d2d7",
                "selection_start": "#05a9b2",
                "selection_end": "#086b71",
                "selection_top_line": "#67cbd0",
                "accent_wash": "#123031",
            },
        )

    def test_derived_roles_match_the_core(self):
        # Classic light's greys are the core's table in RepriseOS
        # core/runtime/ui/graphics.c: Apple's row detail and paragraph, then fill
        # and separator.
        light, dark = style.COLOR_DEFAULTS["light"], style.COLOR_DEFAULTS["dark"]
        self.assertEqual(
            [light[role] for role in ("dim", "paragraph", "fill", "separator")],
            ["#6d6d6d", "#474747", "#e3e3e3", "#d1d1d1"],
        )
        self.assertEqual(light["accent_wash"], "#dce8f6")
        self.assertEqual(dark["accent_wash"], "#123a52")
        self.assertEqual(style.mixed("#ffffff", "#000000", 128), "#7f7f7f")

    def test_classic_light_is_apples(self):
        # The extension recognises stock draws by Apple's colours, so Classic
        # light keeps them.
        table = re.search(
            r"stock\[RVT_ROLE_ICON_TINT \+ 1\]\[4\] = \{(.*?)\};",
            STYLE_C.read_text(),
            re.S,
        )
        stock = [
            "#" + "".join(f"{int(c):02x}" for c in color)
            for color in re.findall(r"RGB\((\d+), (\d+), (\d+)\)", table.group(1))
        ]
        base = style.ROLES[: style.ROLES.index("icon_tint") + 1]
        self.assertEqual([style.COLOR_DEFAULTS["light"][role] for role in base], stock)

    def test_decode_round_trip_and_rejections(self):
        colors, flags, palettes = classic("light")
        tinted = {5: "text", 639: ("icon_tint", "darkness")}
        decoded = style.decode(style.encode(colors, 6, palettes, tinted))
        self.assertEqual(decoded["colors"], colors)
        self.assertEqual(decoded["rendering"], 6)
        self.assertEqual(decoded["accents"], palettes)
        self.assertEqual(
            decoded["tinted"], {5: ("text", "alpha"), 639: ("icon_tint", "darkness")}
        )
        with self.assertRaisesRegex(ValueError, "exceeds 640"):
            style.encode(colors, 0, palettes, {640: "text"})
        with self.assertRaisesRegex(ValueError, "rendering flags"):
            style.encode(colors, 32, palettes, {})
        for radii in (
            style.radii(12, 0, None, 0),
            style.radii(0, 15, None, 0),
            style.radii(6, 0, 23, 0),
            style.radii(0, 7, 4, 0),
            style.radii(0, 0, None, 65),
        ):
            with self.subTest(radii), self.assertRaisesRegex(ValueError, "radii"):
                style.encode(colors, radii, palettes, {})
        data = bytearray(style.encode(colors, 0, palettes, {}))
        data[3] = 0
        with self.assertRaisesRegex(ValueError, "opaque"):
            style.decode(bytes(data))
        data[3] = 255
        data[428] = 16
        with self.assertRaisesRegex(ValueError, "tint byte 16"):
            style.decode(bytes(data))
        data[428] = 8 | format.TINT_DARKNESS
        data[429] = 8 | format.TINT_SOLID
        self.assertEqual(
            style.decode(bytes(data))["tinted"],
            {0: ("icon_tint", "darkness"), 1: ("icon_tint", "solid")},
        )
        data[429] |= format.TINT_DARKNESS
        self.assertEqual(
            style.decode(bytes(data))["tinted"][1], ("icon_tint", "shading")
        )
        self.assertAlmostEqual(style.contrast("#000000", "#ffffff"), 21.0)


if __name__ == "__main__":
    unittest.main()
