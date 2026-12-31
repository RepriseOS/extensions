# SPDX-License-Identifier: GPL-3.0-only
"""The .rvt header, section table and pack layout against rvt/data/rvt.h."""

import struct
import unittest
import zlib

import fixtures  # noqa: F401  (puts the package on sys.path)
from rvt import lz
from rvt import rvtfile as format

LICENSE_TEXT = b"Licence terms.\n"


def section(data, name):
    """(table entry offset, name hash, kind, codec, zero, offset, stored bytes,
    decoded bytes, CRC) of the section `name`."""
    for index in range(struct.unpack_from("<H", data, 6)[0]):
        at = 428 + 24 * index
        entry = struct.unpack_from("<IBBHIIII", data, at)
        if entry[0] == format.fnv1a(name.encode()):
            return (at, *entry)
    return None


def resealed(data):
    """The file with the checksum of its header and table computed again."""
    data = bytearray(data)
    struct.pack_into("<I", data, 8, 0)
    end = 428 + 24 * struct.unpack_from("<H", data, 6)[0]
    struct.pack_into("<I", data, 8, zlib.crc32(data[:end]))
    return bytes(data)


def patched(data, at, value):
    return resealed(data[:at] + value + data[at + len(value) :])


def encode(*args, license_text=LICENSE_TEXT, notice=None):
    return format.encode_file(*args, license_text, notice)


class HeaderTests(unittest.TestCase):
    def test_constants_come_from_the_header(self):
        defines = format.DEFINES
        self.assertEqual(format.MAGIC, b"RVT0")
        self.assertEqual(defines["RVT_MAGIC"], int.from_bytes(b"RVT0", "little"))
        self.assertEqual(
            (format.VERSION, format.HEADER_BYTES, format.PACK_HEADER_BYTES),
            (defines["RVT_VERSION"], defines["RVT_HEADER_BYTES"], 8),
        )
        self.assertEqual(format.ENUMS["rvt_role"][-1], "RVT_ROLES")
        self.assertEqual(len(format.ROLES), 16)
        self.assertEqual(format.ROLES[0], "background")
        self.assertEqual(format.ROLES[-1], "accent_wash")
        self.assertEqual(format.TINT_ROLES, format.ROLES[:15])
        self.assertEqual(len(format.ACCENTS), 10)
        self.assertEqual(format.ACCENTS[0], "blue")
        self.assertEqual(
            format.ACCENT_SLOTS,
            (
                "accent_fill",
                "accent_text",
                "selection",
                "on_accent",
                "icon_tint",
                "selection_start",
                "selection_end",
                "selection_top_line",
                "accent_wash",
            ),
        )
        self.assertEqual(
            (
                format.STYLE_COLORS,
                format.STYLE_FLAGS,
                format.STYLE_PALETTES,
                format.STYLE_TINTS,
                format.STYLE_BYTES,
            ),
            (0, 64, 68, 428, 1068),
        )
        self.assertEqual(
            format.STYLE_BYTES, 16 * 4 + 4 + 10 * 9 * 4 + format.CATALOG_MAX
        )
        self.assertEqual(
            format.HEADER_OFFSETS,
            (0, 4, 6, 8, 12, 20, 52, 100, 132, 196, 228, 396),
        )
        self.assertEqual(format.HEADER_BYTES, 428)
        self.assertEqual(format.SECTION_OFFSETS, (0, 4, 5, 6, 8, 12, 16, 20))
        self.assertEqual(format.SECTIONS_MAX, 12)
        self.assertEqual(defines["RVT_HEADER_MAX_BYTES"], 428 + 12 * 24)
        self.assertEqual(
            list(format.SECTIONS),
            [
                "light",
                "dark",
                "light-glass",
                "dark-glass",
                "font-regular",
                "font-bold",
                "notice",
                "license",
            ],
        )
        self.assertEqual(format.PACK_OFFSETS, (0, 4))
        self.assertEqual(
            format.FLAGS,
            {
                "menu_covers_off": 1,
                "flat_now_playing": 2,
                "flat_icons": 4,
                "full_width_menus": 8,
                "icons_on_accent": 16,
            },
        )
        self.assertEqual((format.TINT_NONE, format.TINT_ROLE), (0, 1))
        # The extension packs tint bytes two per byte.
        self.assertLessEqual(format.TINT_ROLE + len(format.TINT_ROLES), 16)
        self.assertIn(
            "_Static_assert(RVT_TINT_ROLE + RVT_TINT_ROLES <= 16",
            format.HEADER_FILE.read_text(),
        )
        self.assertEqual(
            format.KINDS,
            ("pixels", "recolor", "alias", "invert", "relight", "pixels_lz"),
        )
        self.assertEqual((format.LZ_WINDOW, format.LZ_MIN_MATCH), (4096, 3))
        self.assertNotIn("RVT_KIND_FROM_OTHER", defines)
        self.assertEqual(
            (
                format.EXTENSION_BITMAP_BYTES,
                format.EXTENSION_KINDS,
                format.BMAP_HEADER_BYTES,
                format.EXTENSION_BITMAPS_MAX,
                format.EXTENSION_BITMAP_MAX_BYTES,
            ),
            (24, {"bitmap": 1, "bitmap_lz": 2}, 28, 64, 65536),
        )
        self.assertEqual(format.RELIGHT_FIELDS[:2], ("t_zero", "t_full"))
        self.assertEqual(format.SCRATCH_PIXELS, 3840)
        self.assertEqual(format.VERSION, 8)
        self.assertEqual(format.FONT_MAX, 4 << 20)
        self.assertEqual(format.VALUES["RVT_EXTENSION_KINDS"], 3)
        self.assertEqual(format.VALUES["RVT_KIND_PIXELS_LZ"], 5)
        self.assertEqual(format.fnv1a(b""), 2166136261)
        self.assertEqual(format.fnv1a(b"reprise"), 0xB3F4A34D)


# Every metadata field, as each theme carries them.
META = {
    "version": "1.0",
    "author": "Tester",
    "license": "CC0-1.0",
    "repository": "https://example.com/test",
}


class FileTests(unittest.TestCase):
    fingerprint = bytes(range(8))

    def packs(self):
        return {
            "light": (bytes(format.STYLE_BYTES), 0, 0),
            "dark": (
                bytes(format.STYLE_BYTES) + format.RECORD.pack(1, 28, 3) + b"abc\0",
                1,
                0,
            ),
        }

    def test_header_layout_matches_the_documented_offsets(self):
        metadata = {
            "version": "2.1 beta",
            "author": "Someone",
            "license": "CC-BY-4.0",
            "repository": "https://example.com/theme",
        }
        notice = b"Art by Someone.\n"
        data = encode(
            self.fingerprint, "my-theme", "Mine", self.packs(), metadata, notice=notice
        )
        light = format.PACK_HEADER_BYTES + format.STYLE_BYTES
        dark = light + 16
        self.assertEqual(data[0:4], b"RVT0")
        self.assertEqual(struct.unpack_from("<HH", data, 4), (format.VERSION, 4))
        self.assertEqual(data, resealed(data))
        self.assertEqual(data[12:20], self.fingerprint)
        self.assertEqual(data[20:52], b"my-theme".ljust(32, b"\0"))
        self.assertEqual(data[52:100], b"Mine".ljust(48, b"\0"))
        self.assertEqual(data[100:132], b"2.1 beta".ljust(32, b"\0"))
        self.assertEqual(data[132:196], b"Someone".ljust(64, b"\0"))
        self.assertEqual(data[196:228], b"CC-BY-4.0".ljust(32, b"\0"))
        self.assertEqual(data[228:396], b"https://example.com/theme".ljust(168, b"\0"))
        self.assertEqual(data[396:428], bytes(32))
        start = 428 + 4 * 24
        texts = start + light + dark
        places = (
            ("light", start, light),
            ("dark", start + light, dark),
            ("notice", texts, len(notice)),
            ("license", texts + 16, len(LICENSE_TEXT)),
        )
        for index, (name, offset, size) in enumerate(places):
            content = data[offset : offset + size]
            self.assertEqual(
                section(data, name),
                (428 + 24 * index, format.fnv1a(name.encode()), 1, 0, 0)
                + (offset, size, size, zlib.crc32(content)),
            )
        self.assertEqual(data[texts : texts + 16], notice)
        self.assertEqual(data[texts + 16 :], LICENSE_TEXT + bytes(1))
        self.assertEqual(struct.unpack_from("<II", data, start + light), (1, 0))
        # The extension bitmap count is the second pack word and is bounded.
        packs = self.packs()
        packs["light"] = (packs["light"][0], 0, 2)
        data = encode(self.fingerprint, "x", "X", packs, META)
        self.assertEqual(struct.unpack_from("<I", data, 428 + 3 * 24 + 4)[0], 2)
        self.assertEqual(format.decode_file(data)["packs"]["light"], packs["light"])
        packs["light"] = (packs["light"][0], 0, 65)
        with self.assertRaisesRegex(ValueError, "65 extension bitmaps"):
            format.decode_file(encode(self.fingerprint, "x", "X", packs, META))

    def test_texts_are_stored_as_lz_where_that_is_smaller(self):
        licence = b"The same words again. " * 40
        data = encode(
            self.fingerprint, "x", "X", self.packs(), META, license_text=licence
        )
        _, _, _, codec, _, offset, stored, size, crc = section(data, "license")
        self.assertEqual((codec, size, crc), (1, len(licence), zlib.crc32(licence)))
        self.assertLess(stored, size)
        self.assertEqual(lz.lz_decode(data[offset : offset + stored], size), licence)
        self.assertEqual(format.decode_file(data)["license_text"], licence)
        self.assertEqual(section(data, "light")[3], 0)

    def test_round_trip(self):
        data = encode(self.fingerprint, "x", "é" * 23 + "x", self.packs(), META)
        decoded = format.decode_file(data)
        self.assertEqual(decoded["id"], "x")
        self.assertEqual(decoded["name"], "é" * 23 + "x")
        self.assertEqual(decoded["fingerprint"], self.fingerprint)
        self.assertEqual(decoded["packs"], self.packs())
        self.assertEqual({key: decoded[key] for key in format.METADATA}, META)
        self.assertEqual(
            (decoded["notice"], decoded["license_text"]), (None, LICENSE_TEXT)
        )
        with_notice = format.decode_file(
            encode(self.fingerprint, "x", "X", self.packs(), META, notice=b"N\n")
        )
        self.assertEqual(
            (with_notice["notice"], with_notice["license_text"]), (b"N\n", LICENSE_TEXT)
        )
        metadata = {
            "version": "1.2.3",
            "author": "é" * 31 + "x",
            "license": "GPL-3.0-or-later",
            "repository": "https://" + "a" * 159,
        }
        decoded = format.decode_file(
            encode(self.fingerprint, "x", "X", self.packs(), metadata)
        )
        self.assertEqual({key: decoded[key] for key in format.METADATA}, metadata)
        only_dark = encode(
            self.fingerprint, "x", "X", {"dark": self.packs()["dark"]}, META
        )
        self.assertIsNone(section(only_dark, "light"))
        self.assertEqual(list(format.decode_file(only_dark)["packs"]), ["dark"])

    def test_skips_a_section_of_an_unknown_name(self):
        data = encode(self.fingerprint, "x", "X", self.packs(), META)
        known = format.decode_file(data)
        count, end = struct.unpack_from("<H", data, 6)[0], len(data)
        table = bytearray(data[:6] + struct.pack("<H", count + 1) + data[8:])
        for index in range(count):
            at = 428 + 24 * index + 8
            struct.pack_into(
                "<I", table, at, struct.unpack_from("<I", table, at)[0] + 24
            )
        at = 428 + 24 * count
        entry = struct.pack(
            "<IBBHIIII", 7, 1, 0, 0, end + 24, 4, 4, zlib.crc32(b"more")
        )
        larger = resealed(table[:at] + entry + table[at:] + b"more")
        self.assertEqual(format.decode_file(larger), known)
        with self.assertRaisesRegex(ValueError, "0x00000007: CRC-32"):
            format.decode_file(larger[:-1] + b"E")
        # Another kind, codec, reserved word and size are a later compiler's.
        later = patched(larger, at + 4, struct.pack("<BBH", 9, 8, 7))
        later = patched(later, at + 16, struct.pack("<I", 5))
        self.assertEqual(format.decode_file(later), known)
        with self.assertRaisesRegex(ValueError, "0x00000007: is misplaced"):
            format.decode_file(patched(later, at + 12, struct.pack("<I", 8)))

    def test_rejects_invalid_input(self):
        for identifier in ("", "Test", "-a", "a" * 32, "a b", "é"):
            with self.assertRaisesRegex(ValueError, "^id:"):
                encode(self.fingerprint, identifier, "X", self.packs(), META)
        with self.assertRaisesRegex(ValueError, "exceeds 47"):
            encode(self.fingerprint, "x", "n" * 48, self.packs(), META)
        with self.assertRaisesRegex(ValueError, "light or dark"):
            encode(self.fingerprint, "x", "X", {}, META)
        for key, value in (
            ("version", "v" * 32),
            ("version", "1.0\n"),
            ("version", "1.0é"),
            ("author", "a" * 64),
            ("author", "a\tb"),
            ("license", "GPL 3"),
            ("license", "L" * 32),
            ("repository", "http://example.com"),
            ("repository", "https://example.com/a b"),
            ("repository", "https://" + "a" * 160),
            ("homepage", "https://example.com"),
        ):
            with self.subTest(key=key, value=value), self.assertRaises(ValueError):
                encode(self.fingerprint, "x", "X", self.packs(), {**META, key: value})
        for key in META:
            missing = {k: v for k, v in META.items() if k != key}
            with self.assertRaisesRegex(ValueError, f"^{key}: required"):
                encode(self.fingerprint, "x", "X", self.packs(), missing)
        with self.assertRaisesRegex(ValueError, "^notice: expected 1 to 8192"):
            encode(self.fingerprint, "x", "X", self.packs(), META, notice=b"")
        with self.assertRaisesRegex(ValueError, "^notice: expected 1 to 8192"):
            encode(self.fingerprint, "x", "X", self.packs(), META, notice=bytes(8193))
        with self.assertRaisesRegex(ValueError, "^license: expected 1 to 147456"):
            encode(self.fingerprint, "x", "X", self.packs(), META, license_text=b"")
        with self.assertRaisesRegex(ValueError, "^license: expected 1 to 147456"):
            encode(
                self.fingerprint,
                "x",
                "X",
                self.packs(),
                META,
                license_text=bytes(147457),
            )
        with self.assertRaisesRegex(ValueError, "multiple of 4"):
            format.encode_pack(bytes(format.STYLE_BYTES + 1), 0)

    def test_rejects_malformed_files(self):
        data = encode(self.fingerprint, "x", "X", self.packs(), META, notice=b"N\n")
        light, dark, notice, licence = (
            section(data, name)[0] for name in ("light", "dark", "notice", "license")
        )
        text = section(data, "notice")[5]
        self.assertEqual(data[text : text + 4], b"N\n\0\0")

        def word(value):
            return struct.pack("<I", value)

        def without(name):
            """The file with the section renamed to one no reader knows."""
            return patched(data, section(data, name)[0], word(7))

        cases = {
            "bad magic": b"RVT1" + data[4:],
            "is not 8": patched(data, 4, struct.pack("<H", format.VERSION + 1)),
            "version 7 is not": patched(data, 4, struct.pack("<H", 7)),
            "0 sections": patched(data, 6, b"\0\0"),
            "13 sections": patched(data, 6, struct.pack("<H", 13)),
            "table is cut off": data[:450],
            "header: CRC-32": data[:8] + bytes(4) + data[12:],
            "occurs twice": patched(data, dark, data[light : light + 4]),
            "light: bad kind": patched(data, light + 4, b"\2"),
            "notice: bad kind": patched(data, notice + 5, b"\2"),
            "dark: bad kind": patched(data, dark + 6, b"\1"),
            "light: is not stored raw": patched(data, light + 5, b"\1"),
            "notice: bad size": patched(data, notice + 16, word(3)),
            "light: is misplaced": patched(data, light + 8, word(428)),
            "notice: is misplaced": patched(data, notice + 8, word(text + 4)),
            "notice: expected 1 to 8192": patched(
                data, notice + 12, word(8193) + word(8193)
            ),
            "license: expected 1 to 147456": patched(
                data, licence + 12, word(147457) + word(147457)
            ),
            "license: is misplaced": data[:-4],
            "file: expected": data + bytes(4),
            "dark: CRC-32": data[: text - 1] + b"\1" + data[text:],
            "notice: CRC-32": data[:text] + b"n" + data[text + 1 :],
            "notice: padding": data[: text + 3] + b"\1" + data[text + 4 :],
            "license: CRC-32": data[:-4] + bytes([data[-4] ^ 1]) + data[-3:],
            "no licence text": without("license"),
            "header id": patched(data, 20, b"Bad\0"),
            "header name": patched(data, 52, b"n" * 48),
            "header version": patched(data, 100, bytes(32)),
            "header author: control": patched(data, 132, b"a\x01" + bytes(62)),
            "header author: invalid utf-8": patched(data, 132, b"\xff\0" + bytes(62)),
            "header author: missing": patched(data, 132, b"a" * 64),
            "header license": patched(data, 196, b"a b\0" + bytes(28)),
            "header repository": patched(data, 228, b"ftp:\0" + bytes(163)),
        }
        for message, bad in cases.items():
            with self.subTest(message), self.assertRaisesRegex(ValueError, message):
                format.decode_file(bad)
        only = encode(self.fingerprint, "x", "X", {"dark": self.packs()["dark"]}, META)
        with self.assertRaisesRegex(ValueError, "no light or dark pack"):
            format.decode_file(patched(only, section(only, "dark")[0], word(7)))


if __name__ == "__main__":
    unittest.main()
