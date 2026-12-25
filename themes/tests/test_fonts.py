# SPDX-License-Identifier: GPL-3.0-only
"""Theme fonts: the file checks, the font sections of the .rvt and [fonts] in
theme.toml."""

import re
import shutil
import struct
import tempfile
import tomllib
import unittest
import zlib
from pathlib import Path

import fixtures
from rvt import fonts, inspector, rvtfile
from rvt.compiler import compile_theme

THEME = (
    'schema = 1\nid = "test"\nname = "Test"\nversion = "1.0"\nauthor = "Tester"\n'
    'repository = "https://example.com/test"\n'
)
META = {
    "version": "1.0",
    "author": "Tester",
    "license": "CC0-1.0",
    "repository": "https://example.com/x",
}
LATIN = range(0x20, 0x7F)


class CheckTests(unittest.TestCase):
    def test_reads_family_outlines_and_gaps(self):
        info = fonts.check(fixtures.font(LATIN, "Inter"), "f")
        self.assertEqual((info["family"], info["outlines"]), ("Inter", "glyf"))
        self.assertNotIn(fonts.BASIC_LATIN, info["missing"])
        self.assertEqual(info["missing"]["Greek"], len(fonts.REPERTOIRE["Greek"]))
        partial = fonts.check(fixtures.font(range(0x20, 0x41)), "f")
        self.assertEqual(partial["missing"][fonts.BASIC_LATIN], 0x7F - 0x41)

    def test_refuses_files_the_ipod_cannot_open(self):
        good = fixtures.font(LATIN)
        tables = {"cmap": b"", "head": b""}
        cases = {
            "font collection": b"ttcf" + good[4:],
            "WOFF;": b"wOFF" + good[4:],
            "not a TrueType": b"\x7fELF" + good[4:],
            "CFF2": fixtures.font(tables={**tables, "CFF2": b""}),
            "embedded bitmaps": fixtures.font(
                tables={**fonts._tables(good, "f"), "EBDT": b""}
            ),
            "lacks the tables .*hhea": fixtures.font(tables={"cmap": b"", "glyf": b""}),
            "runs past the end": good[:-8],
        }
        for message, data in cases.items():
            with self.subTest(message), self.assertRaisesRegex(ValueError, message):
                fonts.check(data, "f")
        with self.assertRaisesRegex(ValueError, "is empty"):
            fonts.check(b"", "f")
        with self.assertRaisesRegex(ValueError, "4,194,305 bytes.*subset it"):
            fonts.check(bytes(rvtfile.FONT_MAX + 1), "f")
        head = bytearray(fonts._tables(good, "f")["head"])
        for units in (0, 15, 16385):
            struct.pack_into(">H", head, 18, units)
            tables = {**fonts._tables(good, "f"), "head": bytes(head)}
            with self.assertRaisesRegex(ValueError, "units per em"):
                fonts.check(fixtures.font(tables=tables), "f")
        large = fixtures.font(LATIN, glyphs=fonts.GLYPHS_MAX + 1)
        with self.assertRaisesRegex(ValueError, "16,385 glyphs"):
            fonts.check(large, "f")
        with self.assertRaisesRegex(ValueError, "truncated cmap"):
            fonts._characters(b"\x00\x00", "f")
        for start, end in ((0x20, 0xFFFFFFFF), (0x40, 0x20)):
            cmap = struct.pack(">HHHHI", 0, 1, 3, 10, 12)
            cmap += struct.pack(">HHIII", 12, 0, 28, 0, 1)
            cmap += struct.pack(">III", start, end, 1)
            with self.assertRaisesRegex(ValueError, "cmap group"):
                fonts._characters(cmap, "f")
        segment = struct.pack(">HHHHI", 0, 1, 3, 1, 12)
        segment += struct.pack(">HHHHHHH", 4, 24, 0, 2, 0, 0, 0)
        segment += struct.pack(">HHHhH", 0x20, 0, 0x40, 0, 0)
        with self.assertRaisesRegex(ValueError, "cmap segment"):
            fonts._characters(segment, "f")


class FileTests(unittest.TestCase):
    def encode(self, fonts=None, family=None):
        return rvtfile.encode_file(
            bytes(8),
            "x",
            "X",
            {"light": (bytes(rvtfile.STYLE_BYTES), 0, 0)},
            META,
            b"Licence terms.\n",
            None,
            fonts,
            family,
        )

    @staticmethod
    def patched(data, at, value):
        """The file with `value` at `at` and its header's checksum computed again."""
        data = bytearray(data)
        data[at : at + len(value)] = value
        struct.pack_into("<I", data, 8, 0)
        end = 428 + 24 * struct.unpack_from("<H", data, 6)[0]
        struct.pack_into("<I", data, 8, zlib.crc32(data[:end]))
        return bytes(data)

    def test_fonts_follow_the_packs(self):
        regular, bold = fixtures.font(LATIN, "A"), fixtures.font(LATIN, "B") + b"x"
        data = self.encode({"regular": regular, "bold": bold})
        places = [struct.unpack_from("<5I", data, 428 + 24 * i + 4) for i in range(4)]
        at = rvtfile.align(places[0][1] + places[0][2])
        self.assertEqual(
            places[1], (1, at, len(regular), len(regular), zlib.crc32(regular))
        )
        at = rvtfile.align(at + len(regular))
        self.assertEqual(places[2], (1, at, len(bold), len(bold), zlib.crc32(bold)))
        self.assertEqual(places[3][1], rvtfile.align(at + len(bold)))
        decoded = rvtfile.decode_file(data)
        self.assertEqual(
            (decoded["regular_font"], decoded["bold_font"]), (regular, bold)
        )
        plain = rvtfile.decode_file(self.encode())
        self.assertEqual((plain["regular_font"], plain["bold_font"]), (None, None))

    def test_a_family_replaces_font_files(self):
        data = self.encode(family="inter")
        self.assertEqual(data[396:428], b"inter".ljust(32, b"\0"))
        self.assertEqual(rvtfile.decode_file(data)["font_family"], "inter")
        self.assertIsNone(rvtfile.decode_file(self.encode())["font_family"])
        with self.assertRaisesRegex(ValueError, "font family: expected"):
            self.encode(family="Inter")
        fonts = {"regular": fixtures.font(LATIN)}
        with self.assertRaisesRegex(ValueError, "without font files"):
            self.encode(fonts, "inter")
        data = self.encode(fonts)
        with self.assertRaisesRegex(ValueError, "without font files"):
            rvtfile.decode_file(self.patched(data, 396, b"inter"))

    def test_rejects_bad_font_sections(self):
        regular = fixtures.font(LATIN)
        with self.assertRaisesRegex(ValueError, "needs a regular one"):
            self.encode({"bold": regular})
        with self.assertRaisesRegex(ValueError, "expected 1 to"):
            self.encode({"regular": b""})
        data = self.encode({"regular": regular})
        with self.assertRaisesRegex(ValueError, "font-regular: CRC-32"):
            at = struct.unpack_from("<I", data, 428 + 24 + 8)[0] + 8
            rvtfile.decode_file(data[:at] + bytes([data[at] ^ 1]) + data[at + 1 :])
        bold = struct.pack("<I", rvtfile.SECTIONS["font-bold"])
        with self.assertRaisesRegex(ValueError, "needs a regular one"):
            rvtfile.decode_file(self.patched(data, 428 + 24, bold))


class ThemeTests(unittest.TestCase):
    def setUp(self):
        self.directory = tempfile.TemporaryDirectory()
        self.root = Path(self.directory.name) / "src"
        (self.root / "fonts").mkdir(parents=True)
        (self.root / "credits.toml").write_text(fixtures.CREDITS)
        (self.root / "fonts" / "R.ttf").write_bytes(fixtures.font(LATIN, "Inter"))
        (self.root / "fonts" / "B.otf").write_bytes(fixtures.font(range(0x20, 0x41)))

    def tearDown(self):
        self.directory.cleanup()

    def compile(self, table):
        (self.root / "theme.toml").write_text(THEME + table + "[light]\n")
        return compile_theme(fixtures.catalog(), self.root)

    def test_compiles_the_font_table(self):
        build = self.compile('[fonts]\nregular = "fonts/R.ttf"\nbold = "fonts/B.otf"\n')
        decoded = rvtfile.decode_file(build.data)
        self.assertEqual(
            decoded["regular_font"], (self.root / "fonts/R.ttf").read_bytes()
        )
        self.assertEqual(build.report["fonts"]["regular"]["family"], "Inter")
        self.assertEqual(build.report["fonts"]["bold"]["file"], "fonts/B.otf")
        self.assertTrue(
            any("fonts.bold: lacks" in w and "Basic Latin" in w for w in build.warnings)
        )
        self.assertTrue(
            any("fonts.regular: lacks" in n and "Greek" in n for n in build.notes)
        )
        self.assertFalse(any("hdmx" in n for n in build.notes))
        self.assertEqual(self.compile("").report["fonts"], {})
        inspection = build.inspection["fonts"]["regular"]
        self.assertEqual(
            (inspection["family"], inspection["outlines"]), ("Inter", "glyf")
        )
        regular_only = self.compile('[fonts]\nregular = "fonts/R.ttf"\n')
        text = inspector.describe(regular_only.inspection)
        self.assertIn("regular font: Inter, glyf", text)
        self.assertIn("bold font: Helvetica Bold", text)

    def test_notes_a_table_that_only_takes_memory(self):
        tables = fonts._tables(fixtures.font(LATIN), "f")
        hinted = fixtures.font(tables={**tables, "hdmx": bytes(1200)})
        (self.root / "fonts" / "R.ttf").write_bytes(hinted)
        build = self.compile('[fonts]\nregular = "fonts/R.ttf"\n')
        self.assertTrue(any("hdmx table keeps 1,200 bytes" in n for n in build.notes))

    def test_warns_about_a_fixed_width_font_with_a_wider_glyph(self):
        tables = fonts._tables(fixtures.font(LATIN), "f")
        fixed = {**tables, "post": bytes(12) + struct.pack(">I", 1) + bytes(16)}
        for widest, warned in ((1200, True), (600, False)):
            hhea = bytes(10) + struct.pack(">H", widest) + bytes(22) + b"\0\1"
            font = {**fixed, "hhea": hhea, "hmtx": struct.pack(">Hh", 600, 0)}
            (self.root / "fonts" / "R.ttf").write_bytes(fixtures.font(tables=font))
            build = self.compile('[fonts]\nregular = "fonts/R.ttf"\n')
            self.assertEqual(any("fixed-width" in w for w in build.warnings), warned)

    def test_compiles_a_family_of_the_extension(self):
        table = '[fonts]\nfamily = "inter"\n'
        with self.assertRaisesRegex(ValueError, "fonts.family: unknown font 'arial'"):
            self.compile('[fonts]\nfamily = "arial"\n')
        with self.assertRaisesRegex(ValueError, "without regular and bold"):
            self.compile(table + 'regular = "fonts/R.ttf"\n')
        build = self.compile(table)
        self.assertEqual(rvtfile.decode_file(build.data)["font_family"], "inter")
        self.assertIn("font family: inter", inspector.describe(build.inspection))

    def test_the_extension_ships_every_family(self):
        extension = Path(__file__).resolve().parents[2] / "extensions" / "appearance"
        manifest = tomllib.loads((extension / "manifest.toml").read_text())
        assets = {asset["name"]: asset for asset in manifest["asset"]}
        for name in fonts.BUNDLED:
            for suffix in ("", "-bold"):
                if name == "varelaround" and suffix:
                    self.assertNotIn(f"font-{name}{suffix}", assets)
                    continue
                asset = assets[f"font-{name}{suffix}"]
                data = (extension / asset["file"]).read_bytes()
                self.assertFalse(asset["compress"])
                info = fonts.check(data, name)
                self.assertEqual(info["outlines"], "glyf")
                if name in ("varelaround", "comfortaa", "orbitron"):
                    continue  # original files, whose names the licence reserves
                # Part of an alphabet would mix two fonts in one word.
                for script in ("Greek", "Cyrillic"):
                    missing = info["missing"].get(script, 0)
                    # Literata lacks U+0400 and U+0450.
                    self.assertTrue(missing in (0, 2, len(fonts.REPERTOIRE[script])))
                for script in (fonts.BASIC_LATIN, "Punctuation"):
                    self.assertNotIn(script, info["missing"])
        names = {name for name in assets if name.startswith("font-")}
        self.assertEqual(
            {name.removesuffix("-bold") for name in names},
            {f"font-{name}" for name in fonts.BUNDLED},
        )
        files = {asset["file"] for name, asset in assets.items() if name in names}
        shipped = (extension / "assets" / "fonts").glob("*.ttf")
        self.assertEqual({f"assets/fonts/{path.name}" for path in shipped}, files)
        # A row of the Font setting for each.
        english = tomllib.loads((extension / "translations" / "en.toml").read_text())
        self.assertLessEqual(set(fonts.BUNDLED), english["font"].keys())

    def test_the_guide_lists_what_the_families_cover(self):
        root = Path(__file__).resolve().parents[2]
        guide = (root / "themes" / "docs" / "authoring.md").read_text()
        rows = re.findall(
            r"^\| `(\w+)` \| .+? \| (yes|no) \| (yes|no) \| (yes|no) \|$", guide, re.M
        )
        self.assertEqual(tuple(row[0] for row in rows), fonts.BUNDLED)
        letters = (
            fonts.REPERTOIRE["Greek"],
            range(0x410, 0x450),
            (0x1A0, 0x1A1, 0x1AF, 0x1B0, *range(0x1EA0, 0x1EFA)),
        )
        folder = root / "extensions" / "appearance" / "assets" / "fonts"
        for name, *covers in rows:
            for path in folder.glob(f"{name}*.ttf"):
                cmap = fonts._tables(path.read_bytes(), name)["cmap"]
                covered = fonts._characters(cmap, name)
                found = ["yes" if covered >= set(part) else "no" for part in letters]
                self.assertEqual(found, covers, path.name)

    def test_rejects_bad_font_tables(self):
        cases = {
            r"fonts.regular: required": '[fonts]\nbold = "fonts/B.otf"\n',
            r"fonts.italic: unknown key": '[fonts]\nregular = "fonts/R.ttf"\nitalic = "x.ttf"\n',
            r"inside the theme folder": '[fonts]\nregular = "../R.ttf"\n',
            r"\.ttf or \.otf": '[fonts]\nregular = "credits.toml"\n',
            r"not found": '[fonts]\nregular = "fonts/none.ttf"\n',
            r"fonts.regular: is not a TrueType": '[fonts]\nregular = "fonts/X.ttf"\n',
        }
        (self.root / "fonts" / "X.ttf").write_bytes(b"not a font at all")
        shutil.copy(self.root / "fonts" / "R.ttf", Path(self.directory.name) / "R.ttf")
        for message, table in cases.items():
            with self.subTest(message), self.assertRaisesRegex(ValueError, message):
                self.compile(table)


if __name__ == "__main__":
    unittest.main()
