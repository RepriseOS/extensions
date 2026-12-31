#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Write catalog.inc and, beside it, catalog_bank.inc and catalog_switch.inc from the
Apple bitmap catalog, themes/rvt/data/osos-2.0.5.json. catalog.inc has each
bitmap's offset in the bank with its padding in the low two bits, the catalog
fingerprint, and the indices of the assets the extension treats specially.
catalog_bank.inc has the bank's place in memory.
catalog_switch.inc has the bank's file offset, the low 16 bits of each stock
checksum and the accent artwork.

    python3 tools/catalog_inc.py ../../themes/rvt/data/osos-2.0.5.json build/catalog.inc
    python3 tools/catalog_inc.py ../../themes/rvt/data/osos-2.0.5.json --check build/classic.rvt

The second form checks that a theme file carries the catalog's fingerprint.
"""

import json
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "themes"))
from rvt import rvtfile  # noqa: E402

# Stock blue artwork and the role it is recoloured with. Blue that marks content
# (capacity legends, playlist kinds) is not listed. The on-accent group is the
# white art of highlighted rows, painted only while on_accent is not white. The
# accent-text group is art Classic dark paints in its accent text colour. There
# it takes the picked accent's. The ACCENT_HUE group is art tinted toward the
# stock blue. It takes the hue of accent_fill and keeps its lightness. The
# ACCENT_PLAYBACK group is the play and pause icons. Classic dark swaps in white
# glyphs, painted in the accent text colour for every accent but Mono.
ACCENT_ART = {
    "RVT_ROLE_SELECTION": (
        "OptionBar_White_Thumb_LeftCap_Image",
        "OptionBar_White_Thumb_Center_Image",
        "OptionBar_White_Thumb_RightCap_Image",
        "OptionBar_Black_Thumb_LeftCap_Image",
        "OptionBar_Black_Thumb_Center_Image",
        "OptionBar_Black_Thumb_RightCap_Image",
        "System_ActiveButtonLeftCap_Image",
        "System_ActiveButtonRightCap_Image",
        "System_ActiveButtonFill_Image",
        "DateTimePicker_Selection",
        "Alarms_Timer_Time_Panel_Focus",
        "Settings_DateTime_Capsule_Hilite",
        "Calendar_Hilite_Cell",
        "LockScreen_TumblerFocus_Image",
        "Settings_MainMenu_CheckmarkWhite_Image",
    ),
    "RVT_ROLE_ACCENT_FILL": (
        "NowPlaying_ProgressBar_Active_Fill_Image",
        "NowPlaying_ProgressBar_Scrub_Image",
        "Genius_Slider_Endcap_Image",
        "Genius_Slider_Fill_Image",
        "Podcasts_new_item_Image",
        "Podcasts_new_item_video_Image",
        "NowPlaying_Blue_Dot_Image",
        "NowPlaying_Blue_Star_Image",
        "NowPlaying_Large_Blue_Star_Image",
        "StatusBarWhite_PlayStatus_Image",
        "NowPlaying_White_FF_Image",
        "NowPlaying_White_Rew_Image",
        "Radio_Preset_Image",
        "Radio_Signal_Indicator_Light_Image",
    ),
    "ACCENT_PLAYBACK": (
        "NowPlaying_White_Play_Image",
        "NowPlaying_White_Pause_Image",
    ),
    "RVT_ROLE_ON_ACCENT": (
        "System_Submenu_Image",
        "Media_NowPlayingIcon_White_Image",
        "Media_NowPlayingIcon_Playlist_White_Image",
        "Media_VideoStatusIcon_White_Image",
        "Media_Genius_Refresh_Hi_Image",
        "Podcasts_new_item_white_Image",
        "Podcasts_new_item_video_white_Image",
        "Podcasts_video_white_solo_Image",
        "Settings_MainMenu_CheckmarkWhite_Image",
        "Media_Genius_Selected_Image",
        "Playlist_Genius_Icon_Hi",
        "Genius_Slider_Icon_Image",
    ),
    "RVT_ROLE_ACCENT_TEXT": ("Settings_MainMenu_CheckmarkBlack_Image",),
    "ACCENT_HUE": ("Calendar_Active_Cell",),
}
# BMapFormat_Indexed8, BMapFormat_Indexed16 and BMapFormat_BGRA8888.
RECOLORABLE_FORMATS = (0x64, 0x65, 0x1888)

# Stock labels drawn in a fixed colour over art a theme may replace, by the
# first view of a run of consecutive ids, the run's length and the asset behind
# them: they take the text or background role, whichever contrasts more with
# that art.
CONTRAST_TEXT = (
    ("RES_StatusBar_Title_Text", 1, "NowPlaying_StatusBar_Image"),
    ("RES_LockScreen_TumblerDigit0_View", 4, "LockScreen_TumblerBgnd_Image"),
    ("RES_VolumeLimitLockScreen_TumblerDigit0_View", 4, "LockScreen_TumblerBgnd_Image"),
    ("RES_DateTimePicker_Value1", 3, "DateTimePicker_Well"),
    ("RES_CoverFlow_Backside_AlbumTitle_Text", 2, "CoverFlow_Backside_Top_Image"),
)
WELLS = (
    "OptionBar_White_Well_Center_Image",
    "OptionBar_Black_Well_Center_Image",
    "OptionBar_NowPlaying_Well_Center_Image",
)
FIELD = "System_Input_Field_Middle_Image"
CELLS = ("Calendar_Active_Cell", "Calendar_Inactive_Cell", "Calendar_Hilite_Cell")
FINGERPRINT_AT = rvtfile.DEFINES["RVT_HEADER_FINGERPRINT"]


def check(catalog, rvt):
    stored = bytes.fromhex(catalog["fingerprint"])
    found = rvt.read_bytes()[FINGERPRINT_AT : FINGERPRINT_AT + len(stored)]
    if found != stored:
        raise SystemExit(f"{rvt} was compiled against another catalog")


def write(catalog, out):
    bitmaps = sorted(catalog["bitmaps"], key=lambda b: b["address"])
    index = {b["name"]: i for i, b in enumerate(bitmaps)}
    if len(index) != len(bitmaps):
        raise SystemExit("catalog names are not unique")
    base = bitmaps[0]["address"]
    if base % 4 or bitmaps[0]["offset"] % 4:
        raise SystemExit("the bank does not start on a word")
    at = base
    offsets = []
    for b in bitmaps:
        if b["address"] != at:
            raise SystemExit(f"{b['name']} does not follow the previous bitmap")
        padding = -b["bytes"] & 3
        offsets.append(at - base | padding)
        at += b["bytes"] + padding
    offsets.append(at - base)
    for name in (name for names in ACCENT_ART.values() for name in names):
        if bitmaps[index[name]]["format"] not in RECOLORABLE_FORMATS:
            raise SystemExit(f"{name} is not paletted or ARGB")
    digest = bytes.fromhex(catalog["fingerprint"])
    lines = [
        "/* Generated by tools/catalog_inc.py from osos-2.0.5.json; do not edit. */",
        f"#define CATALOG_COUNT {len(bitmaps)}",
        "static const uint8_t fingerprint[RVT_FINGERPRINT_BYTES] = {"
        + ", ".join(f"{b:#04x}" for b in digest)
        + "};",
        "static const uint32_t catalog_offsets[CATALOG_COUNT + 1] = {",
        *(f"    {o}u," for o in offsets),
        "};",
        "static const uint16_t well_centers[3] = {"
        + ", ".join(str(index[n]) for n in WELLS)
        + "};",
        f"static const uint16_t field_center = {index[FIELD]};",
        "static const uint16_t calendar_cells[3] = {"
        + ", ".join(str(index[n]) for n in CELLS)
        + "};",
        "static const struct contrast_text contrast_text[] = {",
        *(
            f"    {{{first}, {count}, {index[name]}}},"
            for first, count, name in CONTRAST_TEXT
        ),
        "};",
        "",
    ]
    bank = [
        lines[0],
        f"#define CATALOG_BASE {base:#x}u /* first bitmap in RAM */",
        f"#define CATALOG_BANK_BYTES {at - base}u",
        "",
    ]
    switch = [
        lines[0],
        f"#define CATALOG_FILE_OFFSET {bitmaps[0]['offset']:#x}u"
        " /* the first bitmap in the firmware file */",
        "static const uint16_t catalog_crcs[] = {",
        *(f"    {b['crc32'] & 0xFFFF:#06x}," for b in bitmaps),
        "};",
        "static const struct accent_art accent_art[] = {",
        *(
            f"    {{{index[name]}, {role}}},"
            for role, names in ACCENT_ART.items()
            for name in names
        ),
        "};",
        "",
    ]
    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_text("\n".join(lines))
    out.with_name("catalog_bank.inc").write_text("\n".join(bank))
    out.with_name("catalog_switch.inc").write_text("\n".join(switch))


def main():
    catalog = json.loads(Path(sys.argv[1]).read_text())
    if sys.argv[2] == "--check":
        check(catalog, Path(sys.argv[3]))
    else:
        write(catalog, Path(sys.argv[2]))


if __name__ == "__main__":
    main()
