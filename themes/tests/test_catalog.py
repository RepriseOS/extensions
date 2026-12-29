# SPDX-License-Identifier: GPL-3.0-only
"""Catalog loading, lookup and the fingerprint."""

import hashlib
import json
import os
import re
import sys
import unittest
from pathlib import Path

import fixtures
from rvt import catalog
from rvt import rvtfile as format

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
from tools import bitmaps_doc  # noqa: E402

HEADER = (
    Path(os.environ.get("SDK", ROOT.parents[1] / "repriseos" / "rvx-sdk"))
    / "osos-2.0.5.h"
)
# Catalog names, from Apple's resource name table, whose ids the header names
# differently. Theme files use the catalog names.
HEADER_NAMES = {
    "System_Submenu_Image": "RES_Menu_Chevron_Bitmap",
    "Background_LightBlue_Image": "RES_ExtrasPreview_Background_Image",
    "Extras_Games_Preview_Image": "RES_ExtrasPreview_Games_Image",
    "AddressViewer_Preview_Image": "RES_ExtrasPreview_Contacts_Image",
    "Alarms_Clock_Static_Image": "RES_ExtrasPreview_Alarms_Image",
    "Settings_DateTime_Calendar_Image": "RES_ExtrasPreview_Calendars_Image",
    "WorldClock_Map_Image": "RES_ExtrasPreview_Clocks_Overlay_Image",
    "Podcasts_new_item_video_white_Image": "RES_MediaStatus_VideoSelected_Bitmap",
    "Podcasts_new_item_video_Image": "RES_MediaStatus_Video_Bitmap",
    "Podcasts_new_item_white_Image": "RES_MediaStatus_AudioSelected_Bitmap",
    "Podcasts_new_item_Image": "RES_MediaStatus_Audio_Bitmap",
    "Media_NowPlayingIcon_Black_Image": "RES_Menu_Playing_Bitmap",
    "Media_NowPlayingIcon_White_Image": "RES_Menu_PlayingSelected_Bitmap",
    "Notes_Preview_Image": "RES_ExtrasPreview_Notes_Image",
    "Radio_Signal_Indicator_Dark_Image": "RES_MainMenuPreview_Radio_Badge_Image",
    "Radio_Icon_Image": "RES_MainMenuPreview_Radio_Image",
    "Settings_About_Band_Image": "RES_About_Band_Image",
    "Settings_About_Capacity_AudioLegend_Image": "RES_Capacity_Audio_Swatch_Bitmap",
    "Settings_About_Capacity_VideoLegend_Image": "RES_Capacity_Video_Swatch_Bitmap",
    "Settings_About_Capacity_PhotosLegend_Image": "RES_Capacity_Photos_Swatch_Bitmap",
    "Settings_About_Capacity_OtherLegend_Image": "RES_Capacity_Other_Swatch_Bitmap",
    "CapacityView_Detailed_EmptyLeft_Image": "RES_Capacity_Free_Segment",
    "CapacityView_Detailed_AudioLeft_Image": "RES_Capacity_Audio_Segment",
    "CapacityView_Detailed_VideoLeft_Image": "RES_Capacity_Video_Segment",
    "CapacityView_Detailed_PhotosLeft_Image": "RES_Capacity_Photos_Segment",
    "CapacityView_Detailed_OtherLeft_Image": "RES_Capacity_Other_Segment",
    "Settings_BasePanel_Image": "RES_SettingsPreview_Background_Image",
    "Settings_MainMenu_CheckmarkBlack_Image": "RES_Menu_Checked_Bitmap",
    "Settings_MainMenu_CheckmarkWhite_Image": "RES_Menu_CheckedSelected_Bitmap",
}


def header_values():
    return {
        name: int(value, 0)
        for name, value in re.findall(
            r"^#define (\w+) (0x[0-9a-fA-F]+|\d+)$", HEADER.read_text(), re.M
        )
    }


class CatalogTests(unittest.TestCase):
    def test_fingerprint_is_the_sha256_prefix_of_the_canonical_entries(self):
        entries = fixtures.catalog_document()["bitmaps"]
        canonical = json.dumps(entries, sort_keys=True, separators=(",", ":")).encode()
        self.assertEqual(
            catalog.fingerprint(entries), hashlib.sha256(canonical).digest()[:8]
        )
        self.assertEqual(len(catalog.fingerprint(entries)), format.FINGERPRINT_BYTES)
        changed = json.loads(json.dumps(entries))
        changed[0]["crc32"] ^= 1
        self.assertNotEqual(catalog.fingerprint(entries), catalog.fingerprint(changed))

    def test_pinned_catalog(self):
        document = json.loads(catalog.DEFAULT.read_text())
        loaded = catalog.Catalog(document)
        self.assertEqual(len(loaded.assets), 599)
        self.assertEqual(loaded.fingerprint.hex(), document["fingerprint"])
        self.assertEqual(document["runtime_file_offset"], 0xB798)
        self.assertEqual(document["runtime_base"], 0x08000000)
        self.assertFalse(any(a["name"].startswith("CFW_") for a in loaded.assets))
        self.assertTrue(all(a["name"] for a in loaded.assets))
        for asset in loaded.assets:
            self.assertEqual(asset["address"], 0x08000000 + asset["offset"] - 0xB798)
        index = loaded.resolve("Background_LightBlue_Image", "x")
        self.assertEqual(loaded.resolve("0x0DAD012D", "x"), index)

    def test_pinned_catalog_matches_the_firmware_header(self):
        if not HEADER.is_file():
            self.skipTest("set SDK to the RVX SDK checkout")
        values = header_values()
        document = json.loads(catalog.DEFAULT.read_text())
        self.assertEqual(document["runtime_base"], values["OSOS_RUNTIME_BASE"])
        self.assertEqual(
            document["runtime_file_offset"], values["OSOS_RUNTIME_FILE_OFFSET"]
        )
        self.assertEqual(
            min(a["address"] for a in document["bitmaps"]),
            values["BMapPayloads_address"],
        )
        for asset in document["bitmaps"]:
            with self.subTest(bitmap=asset["name"]):
                name = HEADER_NAMES.get(asset["name"], "RES_" + asset["name"])
                self.assertEqual(values.get(name), asset["id"])

    def test_bitmaps_page_is_the_generator_output(self):
        page = ROOT / "docs" / "bitmaps.md"
        self.assertEqual(page.read_text(), bitmaps_doc.current(page))
        appears = bitmaps_doc.appears_from(
            "| `Alpha` | 4x1 | indexed8 | 2 | yes | Settings > About |\n"
        )
        self.assertEqual(appears, {"Alpha": "Settings > About"})
        document = fixtures.catalog_document()["bitmaps"]
        text = bitmaps_doc.page(document, appears)
        self.assertIn("## Other", text)
        self.assertEqual(
            bitmaps_doc.group_of("No_Content_Music_Preview_Image"), "No_Content"
        )
        self.assertEqual(bitmaps_doc.group_of("Notes_Preview_Image"), "Notes")
        self.assertIn("| `Alpha` | 4x1 | indexed8 | 2 | yes | Settings > About |", text)
        self.assertIn("| `Delta` | 4x1 | mask8 | - | yes |  |", text)
        self.assertIn("| `Zeta` | 4x1 | rgb565 | - | no |  |", text)

    def test_lookup_and_validation(self):
        loaded = fixtures.catalog()
        self.assertEqual(loaded.resolve("Alpha", "x"), 0)
        self.assertEqual(loaded.resolve("0x20", "x"), 1)
        # The largest payload is a relight's 48 bytes, except Iota (8 palette
        # entries, a 68-byte recolour) and Kappa (12 pixels, 100 bytes).
        self.assertEqual(loaded.max_body(), 1068 + 11 * 12 + 9 * 48 + 68 + 100)
        with self.assertRaisesRegex(ValueError, "not a catalog bitmap name"):
            loaded.resolve("Nope", "x")
        with self.assertRaisesRegex(ValueError, "0x00000099 is not a catalog bitmap"):
            loaded.resolve("0x99", "x")
        with self.assertRaisesRegex(ValueError, "ambiguous; use one of 0x00000020"):
            fixtures.catalog(duplicate_name=True).resolve("Beta", "x")
        document = fixtures.catalog_document()
        document["bitmaps"][0]["address"] += 1
        with self.assertRaisesRegex(ValueError, "address"):
            catalog.Catalog(document)
        document = fixtures.catalog_document()
        document["fingerprint"] = "00" * 8
        with self.assertRaisesRegex(ValueError, "stored fingerprint"):
            catalog.Catalog(document)
        document = fixtures.catalog_document()
        document["bitmaps"][1]["id"] = 0x10
        with self.assertRaisesRegex(ValueError, "duplicate bitmap id"):
            catalog.Catalog(document)
        document = fixtures.catalog_document()
        del document["runtime_base"]
        with self.assertRaisesRegex(ValueError, "runtime_base"):
            catalog.Catalog(document)


if __name__ == "__main__":
    unittest.main()
