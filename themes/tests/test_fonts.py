# SPDX-License-Identifier: GPL-3.0-only
"""Theme fonts: the file checks, the font sections of the .rvt and [font] in
theme.toml."""

import shutil
import struct
import tempfile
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
            "lacks the tables .*hhea": fixtures.font(tables={"cmap": b"", "glyf": b""}),
            "runs past the end": good[:-8],
        }
        for message, data in cases.items():
            with self.subTest(message), self.assertRaisesRegex(ValueError, message):
                fonts.check(data, "f")
        with self.assertRaisesRegex(ValueError, "expected 1 to"):
            fonts.check(b"", "f")
        large = fixtures.font(LATIN, glyphs=fonts.GLYPHS_MAX + 1)
        with self.assertRaisesRegex(ValueError, "16,385 glyphs"):
            fonts.check(large, "f")
        with self.assertRaisesRegex(ValueError, "truncated cmap"):
            fonts._characters(b"\x00\x00", "f")


class FileTests(unittest.TestCase):
    def encode(self, fonts=None):
        return rvtfile.encode_file(
            bytes(8),
            "x",
            "X",
            {"light": (bytes(rvtfile.STYLE_BYTES), 0, 0)},
            META,
            b"Licence terms.\n",
            None,
            fonts,
        )

    def test_fonts_follow_the_licence_text(self):
        regular, bold = fixtures.font(LATIN, "A"), fixtures.font(LATIN, "B") + b"x"
        data = self.encode({"regular": regular, "bold": bold})
        text_offset, text_bytes = struct.unpack_from("<II", data, 428)
        at = rvtfile.align(text_offset + text_bytes)
        self.assertEqual(
            struct.unpack_from("<III", data, 440),
            (at, len(regular), zlib.crc32(regular)),
        )
        bold_at = rvtfile.align(at + len(regular))
        self.assertEqual(struct.unpack_from("<II", data, 452), (bold_at, len(bold)))
        self.assertEqual(len(data), rvtfile.align(bold_at + len(bold)))
        decoded = rvtfile.decode_file(data)
        self.assertEqual(
            (decoded["regular_font"], decoded["bold_font"]), (regular, bold)
        )
        plain = rvtfile.decode_file(self.encode())
        self.assertEqual((plain["regular_font"], plain["bold_font"]), (None, None))
        self.assertEqual(struct.unpack_from("<6I", self.encode(), 440), (0,) * 6)

    def test_rejects_bad_font_sections(self):
        regular = fixtures.font(LATIN)
        with self.assertRaisesRegex(ValueError, "needs a regular one"):
            self.encode({"bold": regular})
        with self.assertRaisesRegex(ValueError, "expected 1 to"):
            self.encode({"regular": b""})
        data = self.encode({"regular": regular})
        with self.assertRaisesRegex(ValueError, "regular font: CRC-32"):
            rvtfile.decode_file(data[:-8] + bytes([data[-8] ^ 1]) + data[-7:])
        header = bytearray(data[:464])
        header[452:464] = header[440:452]
        header[440:452] = bytes(12)
        struct.pack_into("<I", header, 36, 0)
        struct.pack_into("<I", header, 36, zlib.crc32(header))
        with self.assertRaises(ValueError):
            rvtfile.decode_file(bytes(header) + data[464:])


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
        build = self.compile('[font]\nregular = "fonts/R.ttf"\nbold = "fonts/B.otf"\n')
        decoded = rvtfile.decode_file(build.data)
        self.assertEqual(
            decoded["regular_font"], (self.root / "fonts/R.ttf").read_bytes()
        )
        self.assertEqual(build.report["fonts"]["regular"]["family"], "Inter")
        self.assertEqual(build.report["fonts"]["bold"]["file"], "fonts/B.otf")
        self.assertTrue(
            any("font.bold: lacks" in w and "Basic Latin" in w for w in build.warnings)
        )
        self.assertTrue(
            any("font.regular: lacks" in n and "Greek" in n for n in build.notes)
        )
        self.assertEqual(self.compile("").report["fonts"], {})
        inspection = build.inspection["fonts"]["regular"]
        self.assertEqual(
            (inspection["family"], inspection["outlines"]), ("Inter", "glyf")
        )
        regular_only = self.compile('[font]\nregular = "fonts/R.ttf"\n')
        text = inspector.describe(regular_only.inspection)
        self.assertIn("regular font: Inter, glyf", text)
        self.assertIn("bold font: Helvetica Bold", text)

    def test_rejects_bad_font_tables(self):
        cases = {
            r"font.regular: required": '[font]\nbold = "fonts/B.otf"\n',
            r"font.italic: unknown key": '[font]\nregular = "fonts/R.ttf"\nitalic = "x.ttf"\n',
            r"inside the theme folder": '[font]\nregular = "../R.ttf"\n',
            r"\.ttf or \.otf": '[font]\nregular = "credits.toml"\n',
            r"not found": '[font]\nregular = "fonts/none.ttf"\n',
            r"font.regular: is not a TrueType": '[font]\nregular = "fonts/X.ttf"\n',
        }
        (self.root / "fonts" / "X.ttf").write_bytes(b"not a font at all")
        shutil.copy(self.root / "fonts" / "R.ttf", Path(self.directory.name) / "R.ttf")
        for message, table in cases.items():
            with self.subTest(message), self.assertRaisesRegex(ValueError, message):
                self.compile(table)


if __name__ == "__main__":
    unittest.main()
