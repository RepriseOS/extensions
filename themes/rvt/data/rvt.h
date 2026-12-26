/* SPDX-License-Identifier: GPL-3.0-only */

/* The theme file, /Reprise/Themes/<id>.rvt: a header, a table of sections and
 * the sections: an appearance pack for light and one for dark, either
 * optional, then the theme's fonts when it has them, its notice when it names
 * one and the text of its licence. The layout is documented in
 * themes/docs/format.md; this header is its one source of numbers, which the
 * appearance extension builds against. All integers are little-endian. A
 * reader accepts exactly RVT_VERSION, finds a section by its name and skips
 * names it does not know.
 *
 * Invariants the defines cannot say: records are in ascending catalog index
 * and padded to 4 bytes; a pixels record holds the bitmap from its data offset
 * to its end (palette, then rows); an lz record decodes to exactly that length
 * and the stream must end at the record's end; a recolour table is strictly
 * ascending by `from` read as a little-endian u32; an alias names a catalog
 * bitmap of the same size that is neither a mask nor tinted, and aliases are
 * applied after the other records of the pack; every alpha byte in the style
 * prefix is 255. The pack's extension bitmaps follow its last record,
 * ascending by owner then asset (both FNV-1a hashes, as the extension package
 * catalog keys them; the core's own assets are owned by the hash of "reprise");
 * a bitmap payload is the whole BMap as the iPod decodes it, its 28-byte header
 * raw and its rows raw or as one lz stream decoding to the header's payload
 * length, the stream at most the payload plus one flag byte per 8; a tinted
 * extension bitmap is an Indexed8 or BGRA8888 picture, never a Settings icon,
 * whose palette entries or pixels the reader paints in its role, keeping
 * their alpha. The relight arithmetic and the bounds of its words are in
 * docs/format.md under Relight. */

#ifndef RVT_H
#define RVT_H

#define RVT_MAGIC 0x30545652u /* "RVT0" */
#define RVT_VERSION 8
#define RVT_HEADER_BYTES 428
#define RVT_FINGERPRINT_BYTES 8
#define RVT_ID_BYTES 32
#define RVT_NAME_BYTES 48
#define RVT_THEME_VERSION_BYTES 32
#define RVT_AUTHOR_BYTES 64
#define RVT_LICENSE_BYTES 32
#define RVT_REPOSITORY_BYTES 168
#define RVT_NOTICE_MAX 8192         /* bytes of a notice */
#define RVT_LICENSE_TEXT_MAX 147456 /* bytes of a licence text */
#define RVT_FONT_MAX 4194304        /* bytes of a font file */
#define RVT_FONT_FAMILY_BYTES 32

/* Header field offsets. The CRC covers the header and the section table with
 * its own word as zero. The text fields are non-empty, end in a NUL and are
 * zero after it. */
#define RVT_HEADER_MAGIC 0           /* u32 */
#define RVT_HEADER_VERSION 4         /* u16 */
#define RVT_HEADER_SECTIONS 6        /* u16, 1 to RVT_SECTIONS_MAX */
#define RVT_HEADER_CRC 8             /* u32 */
#define RVT_HEADER_FINGERPRINT 12    /* RVT_FINGERPRINT_BYTES */
#define RVT_HEADER_ID 20             /* RVT_ID_BYTES, NUL-padded ASCII */
#define RVT_HEADER_NAME 52           /* RVT_NAME_BYTES, NUL-padded UTF-8 */
#define RVT_HEADER_THEME_VERSION 100 /* RVT_THEME_VERSION_BYTES, ASCII */
#define RVT_HEADER_AUTHOR 132        /* RVT_AUTHOR_BYTES, UTF-8 */
#define RVT_HEADER_LICENSE 196       /* RVT_LICENSE_BYTES, an SPDX id */
#define RVT_HEADER_REPOSITORY 228    /* RVT_REPOSITORY_BYTES, an https:// URL */
/* The id of a font that ships with the appearance extension, spelled as a
 * theme id and NUL-padded; zero without one. A file with a family has no
 * fonts of its own. A reader without that font draws Helvetica. */
#define RVT_HEADER_FONT_FAMILY 396
/* Those fonts' ids, in the order of the Font setting. */
#define RVT_FONT_FAMILIES(FONT)                                                    \
    FONT(inter) FONT(roboto) FONT(opensans) FONT(figtree) FONT(lexend)             \
    FONT(atkinson) FONT(nunito) FONT(varelaround) FONT(comfortaa) FONT(baloo2)     \
    FONT(orbitron) FONT(literata) FONT(gelasio) FONT(comicneue)

/* The section table follows the header, RVT_HEADER_SECTIONS entries in the
 * order of the file. The first 20 bytes of an entry are a catalog entry of an
 * extension package (rvx-sdk/rvx.py ENTRY) of kind data. A name occurs once. */
#define RVT_SECTION_NAME 0    /* u32, FNV-1a of the name, RVT_HASH_* */
#define RVT_SECTION_KIND 4    /* u8, RVT_SECTION_DATA */
#define RVT_SECTION_CODEC 5   /* u8, RVT_CODEC_* */
#define RVT_SECTION_ZERO 6    /* u16, 0 */
#define RVT_SECTION_OFFSET 8  /* u32, in the file, 4-byte aligned */
#define RVT_SECTION_STORED 12 /* u32, bytes in the file */
#define RVT_SECTION_SIZE 16   /* u32, bytes once decoded */
#define RVT_SECTION_CRC 20    /* u32, CRC-32 of the decoded bytes */
#define RVT_SECTION_BYTES 24
#define RVT_SECTIONS_MAX 12
#define RVT_HEADER_MAX_BYTES (RVT_HEADER_BYTES + RVT_SECTIONS_MAX * RVT_SECTION_BYTES)
#define RVT_SECTION_DATA 1
#define RVT_CODEC_RAW 0
#define RVT_CODEC_LZ 1 /* the notice and the licence text only */

/* The sections. A file has a light or a dark pack or both, and a licence
 * text. A font is a TrueType or CFF-based OpenType file as the theme ships it.
 * The regular font draws the text Apple draws in Helvetica, the bold one the
 * text in Helvetica Bold; a bold font needs a regular one. The notice and the
 * licence text are UTF-8 with line feeds and paragraphs separated by a blank
 * line. */
#define RVT_HASH_LIGHT 0xe29d1e2fu        /* "light" */
#define RVT_HASH_DARK 0xde776945u         /* "dark" */
#define RVT_HASH_FONT_REGULAR 0xf3905181u /* "font-regular" */
#define RVT_HASH_FONT_BOLD 0x0d99ed10u    /* "font-bold" */
#define RVT_HASH_NOTICE 0x9860a5b1u       /* "notice" */
#define RVT_HASH_LICENSE 0x083e3344u      /* "license" */
#define RVT_HASH_LIGHT_GLASS 0xe30d2c72u  /* "light-glass" */
#define RVT_HASH_DARK_GLASS 0xf01445e4u   /* "dark-glass" */

/* Bits of the appearances a file has. */
#define RVT_APPEARANCE_LIGHT 1
#define RVT_APPEARANCE_DARK 2

/* Pack header field offsets; the body follows. */
#define RVT_PACK_RECORDS 0           /* u32, record count */
#define RVT_PACK_EXTENSION_BITMAPS 4 /* u32, at most RVT_EXTENSION_BITMAPS_MAX */
#define RVT_PACK_HEADER_BYTES 8

/* Colour roles, in prefix order. */
enum rvt_role {
    RVT_ROLE_BACKGROUND,
    RVT_ROLE_TEXT,
    RVT_ROLE_ACCENT_FILL,
    RVT_ROLE_ACCENT_TEXT,
    RVT_ROLE_ON_ACCENT,
    RVT_ROLE_SELECTION,
    RVT_ROLE_COVER_BORDER,
    RVT_ROLE_ICON_TINT,
    RVT_ROLE_SELECTION_START,    /* the selection bar's gradient, top row */
    RVT_ROLE_SELECTION_END,      /* the gradient's bottom row */
    RVT_ROLE_SELECTION_TOP_LINE, /* the line above the gradient */
    RVT_ROLE_DIM,                /* secondary text, such as a row's detail */
    RVT_ROLE_PARAGRAPH,          /* the text of a text page */
    RVT_ROLE_FILL,               /* faint fills and grid lines on a canvas */
    RVT_ROLE_SEPARATOR,          /* lines between cells */
    RVT_ROLE_ACCENT_WASH,        /* the background tinted toward the accent */
    RVT_ROLES
};

/* Named accents a listener picks, in palette order. */
enum rvt_accent {
    RVT_ACCENT_BLUE,
    RVT_ACCENT_PURPLE,
    RVT_ACCENT_PINK,
    RVT_ACCENT_RED,
    RVT_ACCENT_ORANGE,
    RVT_ACCENT_GREEN,
    RVT_ACCENT_TEAL,
    RVT_ACCENT_YELLOW,
    RVT_ACCENT_GRAPHITE,
    RVT_ACCENT_MONO, /* the text colour, with the background as on_accent */
    RVT_ACCENTS
};

/* The slots of an accent palette, each replacing the role of its name. */
enum rvt_accent_slot {
    RVT_SLOT_ACCENT_FILL,
    RVT_SLOT_ACCENT_TEXT,
    RVT_SLOT_SELECTION,
    RVT_SLOT_ON_ACCENT,
    RVT_SLOT_ICON_TINT,
    RVT_SLOT_SELECTION_START,
    RVT_SLOT_SELECTION_END,
    RVT_SLOT_SELECTION_TOP_LINE,
    RVT_SLOT_ACCENT_WASH,
    RVT_ACCENT_SLOTS
};

#define RVT_FLAG_MENU_COVERS_OFF 1
#define RVT_FLAG_FLAT_NOW_PLAYING 2
#define RVT_FLAG_FLAT_ICONS 4 /* Settings icons without art in the pack lose their reflection */
#define RVT_FLAG_FULL_WIDTH_MENUS 8
#define RVT_FLAG_ICONS_ON_ACCENT 16 /* extension Settings icons take on_accent */
#define RVT_FLAGS_ALL 31

/* The largest corner radii of the three bytes after the flags. */
#define RVT_SELECTION_RADIUS_MAX 11
#define RVT_PLAYBACK_RADIUS_MAX 14
#define RVT_ARTWORK_RADIUS_MAX 22
#define RVT_COVER_RADIUS_MAX 64

/* The glass of an appearance, a section of RVT_GLASS_BYTES or more, of which a
 * reader uses the first: u8 with bit 1 << rvt_glass_element for each element that is
 * glass, three zero bytes, then a pane of RVT_GLASS_PANE_BYTES per element. An
 * appearance without the section has none. */
enum rvt_glass_element {
    RVT_GLASS_NOW_PLAYING,   /* behind the controls below the cover */
    RVT_GLASS_COVER_FLOW,    /* behind the album's title and artist */
    RVT_GLASS_SELECTION_BAR, /* of lists; its corners are RVT_STYLE_BAR_RADII */
    RVT_GLASS_QUICK_SCROLL,  /* behind the letter while a list scrolls fast */
    RVT_GLASS_SEARCH,        /* behind the text and the letters of Search */
    RVT_GLASS_ELEMENTS
};
/* The bytes of a pane. Strengths are of 255. */
enum rvt_glass_byte {
    RVT_GLASS_TINT_RED,
    RVT_GLASS_TINT_GREEN,
    RVT_GLASS_TINT_BLUE,
    RVT_GLASS_TINT_TOP, /* strength of the tint in the first and the last row */
    RVT_GLASS_TINT_BOTTOM,
    RVT_GLASS_LIGHT_TOP, /* the light on the edge */
    RVT_GLASS_LIGHT_SIDE,
    RVT_GLASS_LIGHT_BOTTOM,
    RVT_GLASS_EDGE_SHADE, /* the dark ring inside the edge */
    RVT_GLASS_SHADOW,     /* around the pane */
    RVT_GLASS_BEND,       /* pixels, at most RVT_GLASS_BEND_MAX */
    RVT_GLASS_SATURATION, /* of what is behind, 128 leaves it */
    RVT_GLASS_CLEARNESS,  /* the part of the sharp picture, of 32 */
    RVT_GLASS_EDGE_REFLECTION, /* how far the light takes the colours around the pane */
    RVT_GLASS_EDGE_SPILL,      /* how far these colours run into the pane */
    RVT_GLASS_EDGE_MIN_BRIGHTNESS, /* the least brightness of these colours */
    RVT_GLASS_RADIUS,              /* of the corners, in pixels */
    RVT_GLASS_FLAGS,               /* RVT_GLASS_FLAG_* */
    /* Now Playing: the height of the bar in pixels, the RGBA of its groove, the empty
     * part, and the radii of the bar's corners (low four bits) and of those of the
     * shuffle choice and the slider of Genius. Cover Flow: the least and the greatest
     * width in units of 2 pixels, then zeros. Search: the RGBA of the text field and
     * the radius of its corners. Radii above half the height mean round ends. */
    RVT_GLASS_EXTRA,
    RVT_GLASS_PANE_BYTES = 24
};
#define RVT_GLASS_FLAG_ACCENT 1 /* the tint is the accent; the colour above is unused */
#define RVT_GLASS_FLAG_FULL 2   /* Now Playing: every control on a pane of one size */
#define RVT_GLASS_FLAG_SCRUBBER 4 /* Now Playing: a round scrubber, not the art */
#define RVT_GLASS_FLAGS_ALL 7
#define RVT_GLASS_SOFTNESS_SHIFT 4 /* two more bits of the flags: how far the clear part
                                    * is out of focus */
#define RVT_GLASS_SOFTNESS_MAX 3
#define RVT_GLASS_BEND_MAX 10
#define RVT_GLASS_CLEARNESS_MAX 32
#define RVT_GLASS_NOW_PLAYING_RADIUS_MAX 15
#define RVT_GLASS_COVER_FLOW_RADIUS_MAX 22
#define RVT_GLASS_QUICK_SCROLL_RADIUS_MAX 33
#define RVT_GLASS_SEARCH_RADIUS_MAX 21
#define RVT_GLASS_BAR_RADIUS_MAX 5
#define RVT_GLASS_CONTROL_RADIUS_MAX 12
#define RVT_GLASS_CONTROL_RADIUS_SHIFT 4
#define RVT_GLASS_FIELD_RADIUS_MAX 13
#define RVT_GLASS_BAR_MIN 2 /* height of Now Playing's bar */
#define RVT_GLASS_BAR_MAX 9
#define RVT_GLASS_WIDTH_MIN 60 /* of the pane in Cover Flow, in pixels */
#define RVT_GLASS_WIDTH_MAX 300
#define RVT_GLASS_PANES 4
#define RVT_GLASS_BYTES (RVT_GLASS_PANES + RVT_GLASS_ELEMENTS * RVT_GLASS_PANE_BYTES)

/* Tint bytes: RVT_TINT_ROLE plus one of the first RVT_TINT_ROLES roles. A
 * reader packs them two per byte, so they stay below 16. One coverage bit may
 * be or-ed into the byte. */
#define RVT_TINT_NONE 0
#define RVT_TINT_ROLE 1
#define RVT_TINT_ROLES (16 - RVT_TINT_ROLE)
#define RVT_TINT_DARKNESS 0x80 /* coverage from darkness */
#define RVT_TINT_SOLID 0x40    /* coverage at or above RVT_SOLID_FLOOR becomes full */
/* Both bits: the greys of a pixels record become shades of the role. 128 is the role's
 * colour. 255 is white. 0 is black. Paletted and BGRA8888 only. */
#define RVT_TINT_SHADED 0xc0
#define RVT_SOLID_FLOOR 150    /* of 255; a 4-bit mask level at or above 150 x 15 / 255 */

/* Catalog bitmaps a pack can address: records and tint bytes index them. */
#define RVT_CATALOG_MAX 640

/* Style prefix offsets. */
#define RVT_STYLE_COLORS 0 /* RVT_ROLES x RGBA */
#define RVT_STYLE_FLAGS (RVT_ROLES * 4) /* u8, RVT_FLAG_* */
/* u8: the selection bar's radius in the low four bits, the radius of Now Playing's
 * bar in the high four. 0 is square. */
#define RVT_STYLE_BAR_RADII (RVT_STYLE_FLAGS + 1)
#define RVT_SELECTION_RADIUS_MASK 15
#define RVT_PLAYBACK_RADIUS_SHIFT 4
/* u8: the radius of the pictures in tall list rows plus one. 0 takes it from the
 * selection radius, and is the only value beside a square bar. */
#define RVT_STYLE_ARTWORK_RADIUS (RVT_STYLE_FLAGS + 2)
#define RVT_STYLE_COVER_RADIUS (RVT_STYLE_FLAGS + 3) /* u8, 0 is square */
#define RVT_STYLE_PALETTES (RVT_STYLE_FLAGS + 4) /* RVT_ACCENTS x RVT_ACCENT_SLOTS x RGBA */
#define RVT_STYLE_TINTS (RVT_STYLE_PALETTES + RVT_ACCENTS * RVT_ACCENT_SLOTS * 4)
#define RVT_STYLE_BYTES (RVT_STYLE_TINTS + RVT_CATALOG_MAX)
#define RVT_RECORD_BYTES 12

/* Record kinds, the second record word. Every kind but the two pixel kinds is
 * computed on the iPod from the bitmap's stock bytes. */
enum rvt_kind {
    RVT_KIND_PIXELS,    /* the bitmap's bytes from its data offset to its end */
    RVT_KIND_RECOLOR,   /* u32 count, count x {u8 from[4], u8 to[4]} RGBA */
    RVT_KIND_ALIAS,     /* u32 source catalog index: its pixels as the pack leaves them */
    RVT_KIND_INVERT,    /* no payload: RGB inverted, alpha kept */
    RVT_KIND_RELIGHT,   /* RVT_RELIGHT_WORDS x i32 8.8, enum rvt_relight order */
    RVT_KIND_PIXELS_LZ, /* RVT_KIND_PIXELS compressed as RVT_LZ describes */
    RVT_KINDS
};

/* RVT_LZ: groups of a flag byte and up to 8 items, bit 0 first. A clear bit is
 * a literal byte. A set bit is a match of two bytes, LLLLDDDD DDDDDDDD: it
 * copies L + 3 bytes from D + 1 bytes back in the output; L = 15 adds the
 * following bytes to the length while they are 255, and the first that is not.
 * Matches copy from the output itself, so a decoder needs no window. */
#define RVT_LZ_WINDOW 4096
#define RVT_LZ_MIN_MATCH 3

/* Relight words, in payload order. */
enum rvt_relight {
    RVT_RELIGHT_T_ZERO,
    RVT_RELIGHT_T_FULL,
    RVT_RELIGHT_BG_BASE,
    RVT_RELIGHT_BG_REF,
    RVT_RELIGHT_BG_SLOPE,
    RVT_RELIGHT_BG_LO,
    RVT_RELIGHT_BG_HI,
    RVT_RELIGHT_ICON_BASE,
    RVT_RELIGHT_ICON_LUMA,
    RVT_RELIGHT_ICON_ROW,
    RVT_RELIGHT_ICON_LO,
    RVT_RELIGHT_ICON_HI,
    RVT_RELIGHT_WORDS
};
#define RVT_RELIGHT_BYTES (RVT_RELIGHT_WORDS * 4)

/* Limits the reader's one scratch block per switch imposes: a recolour table
 * of RVT_RECOLOR_MAX pairs, or the per-pixel grays of a relight or a
 * re-encoded alias plus a 256-byte gray map. */
#define RVT_SCRATCH_BYTES 4096
#define RVT_RECOLOR_MAX 512
#define RVT_SCRATCH_PIXELS 3840
/* Alias records are applied after the other records of a pack. */
#define RVT_ALIASES_MAX 16

/* Extension bitmaps: {u32 owner, u32 asset, u32 kind, u32 stored, u32 decoded,
 * u32 tint} then the payload, 4-byte padded: the whole BMap, header and rows,
 * raw or as one lz stream of `stored` bytes that decodes to `decoded`. The
 * tint word is RVT_TINT_NONE, or a tint byte without
 * coverage bits for a picture drawn in that role. */
#define RVT_EXTENSION_BITMAP_BYTES 24
#define RVT_BMAP_HEADER_BYTES 28
enum rvt_extension_kind {
    RVT_EXTENSION_BITMAP = 1,
    RVT_EXTENSION_BITMAP_LZ,
    RVT_EXTENSION_KINDS
};
#define RVT_EXTENSION_BITMAPS_MAX 64
#define RVT_EXTENSION_BITMAP_MAX_BYTES 65536 /* header and rows, decoded */

_Static_assert(RVT_TINT_ROLE + RVT_TINT_ROLES <= 16, "tint bytes are packed in nibbles");
_Static_assert(RVT_TINT_ROLES <= RVT_ROLES, "tints name roles");

#endif
