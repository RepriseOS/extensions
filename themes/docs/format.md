# File format

A theme is one file, `/Reprise/Themes/<id>.rvt`: a header, a section table and the sections. The sections are the light and dark appearance packs, their glass, the theme's fonts, its Notice page and its Licence page. [`rvt/data/rvt.h`](../rvt/data/rvt.h) is the contract. The Appearance extension builds against it, and `rvt/rvtfile.py` parses every `RVT_*` value from it. Integers are little-endian.

## Header

The offsets are the `RVT_HEADER_*` defines.

| Offset | Size | Field |
|---|---|---|
| 0 | 4 | `"RVT0"` |
| 4 | u16 | Version, `RVT_VERSION` (8); a reader accepts exactly this value |
| 6 | u16 | Section count, 1 to `RVT_SECTIONS_MAX` (12) |
| 8 | u32 | CRC-32 of the header and the section table with this word as zero |
| 12 | 8 | Catalog fingerprint, see [Catalog](catalog.md) |
| 20 | 32 | Id, `[a-z0-9][a-z0-9_-]{0,30}`, NUL-padded; the file's stem |
| 52 | 48 | Name, UTF-8, NUL-padded |
| 100 | 32 | Theme version, 1 to 31 printable ASCII characters, NUL-padded |
| 132 | 64 | Author, UTF-8 without control characters, NUL-padded |
| 196 | 32 | Licence, an SPDX id or LicenseRef of `[A-Za-z0-9.+-]`, NUL-padded; `[package] license` of `credits.toml` |
| 228 | 168 | Repository, `https://` and up to 159 printable ASCII characters, NUL-padded |
| 396 | 32 | Font family: the id of a font that ships with the Appearance extension, NUL-padded; all 0 without one |

## Section table

The table follows the header at `RVT_HEADER_BYTES` (428), one entry of `RVT_SECTION_BYTES` (24) per section. The first 20 bytes of an entry have the layout of a catalog entry in an extension package. The offsets are the `RVT_SECTION_*` defines.

| Offset | Size | Field |
|---|---|---|
| 0 | u32 | FNV-1a hash of the section's name, `RVT_HASH_*` |
| 4 | u8 | Kind, 1 (data) |
| 5 | u8 | Codec: 0 raw, 1 lz |
| 6 | u16 | 0 |
| 8 | u32 | Offset in the file |
| 12 | u32 | Bytes in the file |
| 16 | u32 | Bytes once decoded |
| 20 | u32 | CRC-32 of the decoded bytes |

| Name | Section | Codec |
|---|---|---|
| `light` | Light [pack](#pack) | raw |
| `dark` | Dark pack | raw |
| `font-regular` | Regular [font](#fonts) | raw |
| `font-bold` | Bold font | raw |
| `notice` | [Notice](#notice-and-licence) | raw or lz |
| `license` | Licence text | raw or lz |

The compiler writes the sections after the table in this order without gaps, each zero-padded to 4 bytes. Readers find a section by its name. Each name occurs at most once. A file has a light or a dark pack, or both, and a licence text. The other sections are optional. A reader skips a section whose name it does not know, whatever its kind and codec.

Each section has its own CRC-32, so the iPod checks a pack without reading the fonts. It does not add up a font. It uses the font's CRC-32 to notice that a file on the disk has another font than before.

## Glass

A pack's glass, `RVT_GLASS_BYTES` (124) long. The iPod uses the first 124 bytes of a longer section. An appearance without the section has no glass. A reader that does not know the section draws the appearance without glass.

| Offset | Size | Field |
|---|---|---|
| 0 | u8 | Bit `1 << rvt_glass_element` for each element that is glass: Now Playing, Cover Flow, the selection bar, the letter of fast scrolling, Search. At least one is set |
| 1 | 3 | 0 |
| 4 | 5 x 24 | One pane per element, in the order of `enum rvt_glass_element`. The pane of an element that is not glass is 0 |

`enum rvt_glass_byte` in `rvt.h` describes the bytes of a pane. Strengths are of 255. The compiler writes a value for every key, so a reader needs no defaults. The selection bar's corner radius is the one in the [style prefix](#style-prefix), and must not be 0 when the bar is glass. The iPod refuses a section with a value outside its limits. It ignores flags that it does not know.

## Fonts

Each is a TrueType or CFF-based OpenType file as the theme ships it, 1 to `RVT_FONT_MAX` (4,194,304) bytes. The regular font draws the text the iPod draws in Helvetica. The bold font draws the text in Helvetica Bold. A file with a bold font has a regular one. Without a bold font, bold text stays Helvetica Bold.

A file with a font family has no font sections. A reader without that font draws Helvetica.

## Notice and licence

The compiler generates both from `credits.toml` ([Authoring](authoring.md#creditstoml)): the notice is the Notice page and the licence text is the Licence page. It always writes both, each as an [lz stream](#records) when that is smaller.

Both are UTF-8 with line feeds, paragraphs separated by a blank line. The notice is 1 to `RVT_NOTICE_MAX` (8,192) bytes. The licence text is 1 to `RVT_LICENSE_TEXT_MAX` (147,456) bytes. A form feed separates the Licence page's parts, at most six of 24,000 bytes; the reader cuts the page there.

## Pack

The offsets are the `RVT_PACK_*` defines.

| Offset | Size | Field |
|---|---|---|
| 0 | u32 | Record count |
| 4 | u32 | Extension bitmap count, at most `RVT_EXTENSION_BITMAPS_MAX` (64) |
| 8 | | Body: the style prefix, the records, then the extension bitmaps |

A pack is at least `RVT_PACK_HEADER_BYTES` (8) plus `RVT_STYLE_BYTES` long.

## Style prefix

`RVT_STYLE_BYTES` (1068), at the `RVT_STYLE_*` offsets. Every colour is R, G, B, A with A = 255.

| Offset | Size | Field |
|---|---|---|
| 0 | 16 x 4 | Colour roles in `enum rvt_role` order: background, text, accent fill, accent text, on accent, selection, cover border, icon tint, selection start, selection end, selection top line, dim, paragraph, fill, separator, accent wash |
| 64 | u8 | Rendering flags: `RVT_FLAG_MENU_COVERS_OFF`, `RVT_FLAG_FLAT_NOW_PLAYING`, `RVT_FLAG_FLAT_ICONS`, `RVT_FLAG_FULL_WIDTH_MENUS`, `RVT_FLAG_ICONS_ON_ACCENT` |
| 65 | u8 | Low four bits: corner radius of the selection bar in pixels, at most `RVT_SELECTION_RADIUS_MAX` (11); 0 is the square bar. High four bits: corner radius of the bar in Now Playing, at most `RVT_PLAYBACK_RADIUS_MAX` (14); 0 is square |
| 66 | u8 | Corner radius of the pictures in tall list rows plus 1, at most `RVT_ARTWORK_RADIUS_MAX` (22) plus 1; 0 follows the selection bar, and must be 0 with the square bar |
| 67 | u8 | Corner radius of the covers in Now Playing and Cover Flow, in pixels of a cover 128 pixels wide, at most `RVT_COVER_RADIUS_MAX` (64); 0 is square |
| 68 | 10 x 9 x 4 | One palette per accent in `enum rvt_accent` order, each in `enum rvt_accent_slot` order: accent fill, accent text, selection, on accent, icon tint, selection start, selection end, selection top line, accent wash; a slot replaces the role of its name while that accent is picked |
| 428 | `RVT_CATALOG_MAX` | One tint byte per catalog index: `RVT_TINT_NONE`, or `RVT_TINT_ROLE` plus one of the first `RVT_TINT_ROLES` roles, or-ed with `RVT_TINT_DARKNESS` when the coverage comes from darkness or with `RVT_TINT_SOLID` when every level from `RVT_SOLID_FLOOR` up is full. Both bits together are `RVT_TINT_SHADED`: the greys of the record become shades of the role. A reader packs the roles two per byte, so `RVT_TINT_ROLE + RVT_TINT_ROLES` stays at most 16 |

## Records

Records follow in ascending catalog index, each index at most once:

| Size | Field |
|---|---|
| u32 | Catalog index |
| u32 | Kind, `enum rvt_kind` |
| u32 | Payload bytes |
| bytes | Payload, zero-padded to 4 |

| Kind | Payload | The iPod writes |
|---|---|---|
| `pixels` | The native bytes from `data_offset` to the end: palette and rows | them in place |
| `pixels_lz` | The same bytes as an lz stream; the payload bytes are the stream's size | them in place while decoding |
| `recolor` | u32 count, then count × (`from` RGBA, `to` RGBA), strictly ascending by `from` as a little-endian u32, no `from` equal to its `to`; count 1..`RVT_RECOLOR_MAX` | each palette entry, BGRA8888 pixel or RGB565 word equal to a `from` as its `to` |
| `alias` | u32 source catalog index | the source's bytes after its header when the layouts are equal, else its pixels re-encoded in this bitmap's format; after every other record of the pack |
| `invert` | none | RGB inverted, alpha kept |
| `relight` | `RVT_RELIGHT_WORDS` × i32, 8.8 fixed point, `enum rvt_relight` order | grays per [Relight](#relight) below, a palette of the distinct grays in ascending order with zeros after it, and the rows re-indexed |

The pixel kinds replace the stock bytes. The other kinds are computed from them, so the iPod restores a bitmap from its firmware before deriving it. The compiler writes `pixels_lz` when the stream is smaller than the raw bytes.

**lz stream.** The layout is the one of extension packages. The core reads it in `core/runtime/loader/compression.c`, the SDK writes it in `rvx-sdk/rvx.py`, and `rvt.h` summarises it. Each group is a flag byte and up to 8 items, bit 0 first. A clear bit is a literal byte. A set bit is a two-byte match `LLLLDDDD DDDDDDDD` copying L + 3 bytes from D + 1 bytes back in the output; when L = 15, following bytes are added to the length while they are 255, plus the first that is not. Matches copy from the output itself. The stream has no length field: a decoder stops after the bitmap's bytes (catalog size minus `data_offset`), and the stream must end exactly at the record's end. For a notice or licence text, the section table gives the decoded bytes and the stream's end. A stream that ends early, overruns the output or copies from before its start makes the record or section invalid. The pack CRC applies to the stored bytes. The palette indices are checked after decoding.

**Tint bytes.** On a paletted or BGRA8888 bitmap without a record, a tint byte tints the stock bitmap with the coverage its `RVT_TINT_DARKNESS` or `RVT_TINT_SOLID` bit names. With a pixel record, the coverage is the record's alpha. `RVT_TINT_SHADED` needs a pixel record of greys on a paletted or BGRA8888 bitmap: 128 becomes the role's colour, 255 white and 0 black. A tint byte on a derived bitmap is invalid. On a mask, a tint byte needs no record and keeps the stock levels unless it carries `RVT_TINT_SOLID`, which rewrites them (a 4-bit level counts as level x 17). RGB565 bitmaps take no tint.

**Derived records.** `recolor` on RGB565 uses opaque, 5-6-5-exact colours. `invert` and `alias` are not for masks. `relight` needs a paletted bitmap of at most `RVT_SCRATCH_PIXELS` pixels with a palette of at least `icon_hi − bg_lo + 1` entries. A pack has at most `RVT_ALIASES_MAX` aliases, and an alias source is neither an alias nor tinted. An alias between equal layouts is a byte copy. Between differing layouts the iPod re-encodes the source's pixels, for bitmaps of at most `RVT_SCRATCH_PIXELS` pixels. If the source has more colours than a paletted target holds, the alias fails and the stock bitmap stays.

## Relight

Every word is 8.8 fixed point; `luma = (77 r + 150 g + 29 b) >> 8`. The iPod rejects the record unless `0 <= t_zero < t_full <= 255`, `0 <= bg_lo <= bg_hi <= icon_lo <= icon_hi <= 255`, `|bg_base|` and `|icon_base|` are at most 1024, `|bg_ref|`, `|icon_luma|` and `|icon_row|` at most 255, and `|bg_slope|` at most 16, in pixel units before scaling.

For each row, the stock pixel in column 0 is the background `bg`. A pixel's offset `o` is its largest channel difference from `bg`, and `t = clamp((o - t_zero) / (t_full - t_zero), 0, 1)` is how much of it is icon. A pixel with `0 < t < 1` and no 8-neighbour at `t = 1` is a drop shadow and takes `t = 0`. Then:

- `bg_dark = clamp(bg_base + (luma(bg) - bg_ref) * bg_slope, bg_lo, bg_hi)`
- `icon_dark = clamp(icon_base + icon_luma * luma(c) + icon_row * y, icon_lo, icon_hi)`
- the pixel is `bg_dark + (icon_dark - bg_dark) * t`, rounded, opaque.

The palette becomes the distinct grays in ascending order with zeros after them, and the rows are re-indexed. `rvt.derive` is the reference; the iPod's division must match it byte for byte.

`from_other` art ([Authoring](authoring.md#derived-art)) is computed by the compiler and stored as a pixel record. One pack never refers into the other.

## Extension bitmaps

The extension bitmaps ([Authoring](authoring.md#extension-bitmaps)) follow the last record, ascending by owner then asset, each pair once, at most `RVT_EXTENSION_BITMAPS_MAX` (64) per pack. Each has a `RVT_EXTENSION_BITMAP_BYTES` (24) header:

| Size | Field |
|---|---|
| u32 | Owner: FNV-1a of the extension id; the core's own bitmaps are owned by the hash of `reprise`, the reserved owner id of the core in the theme format |
| u32 | Asset: FNV-1a of the asset name |
| u32 | Kind, `enum rvt_extension_kind`: `RVT_EXTENSION_BITMAP` (1) the bitmap raw, `RVT_EXTENSION_BITMAP_LZ` (2) the bitmap as one lz stream |
| u32 | Stored bytes: the payload's length |
| u32 | Decoded bytes: the bitmap's length |
| u32 | Tint: `RVT_TINT_NONE` (0), or a tint byte without coverage bits for a picture the reader paints in that role |
| bytes | Payload, zero-padded to 4 |

A bitmap is the whole BMap as the iPod decodes it: the `RVT_BMAP_HEADER_BYTES` (28) header (format, reserved, stride, depth, bounds top, left, bottom, right, payload bytes), then the palette and rows. The payload is the bitmap raw (stored equals decoded) or one lz stream that decodes to exactly the decoded bytes and is at most those plus one flag byte per 8. The lz stream is the same as in `pixels_lz`, and the compiler uses it when it is smaller.

The decoded bytes are at most `RVT_EXTENSION_BITMAP_MAX_BYTES` (65,536) and equal the header plus its payload bytes. A reader checks the header as the core does and rejects the bitmap unless the bounds are in order and within 16 bits, the depth is at most 32, a row fits the stride, and an Indexed8 palette of at most 256 entries and the rows fit the payload.

A Settings icon has the menu header: Mask8 (8), stride 80, depth 8, bounds 0, 0, 121, 78, 9,680 payload bytes. A tinted bitmap is an Indexed8 or BGRA8888 picture, never a Settings icon. Its palette entries or pixels carry the coverage in their alpha with a placeholder colour, which the reader replaces with the role's colour at each decode.

The hashes are the core's FNV-1a of the extension id and asset name (`rvx-sdk/rvx.py`, `fnv1a`). The pack CRC covers the extension bitmaps with the records.
