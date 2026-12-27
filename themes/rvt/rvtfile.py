# SPDX-License-Identifier: GPL-3.0-only
"""The .rvt file: header, appearance packs, notice, licence text and fonts.

Every constant comes from rvt/data/rvt.h. The appearance extension builds
against the same header.
"""

import ast
import re
import struct
import zlib
from importlib.resources import files

HEADER_FILE = files("rvt") / "data" / "rvt.h"

ID_PATTERN = re.compile(r"[a-z0-9][a-z0-9_-]{0,30}")
# A theme version, an SPDX licence id and a repository URL.
VERSION_PATTERN = re.compile(r"[ -~]{1,31}")
LICENSE_PATTERN = re.compile(r"[A-Za-z0-9.+-]{1,31}")
REPOSITORY_PATTERN = re.compile(r"https://[!-~]{1,159}")


def _evaluate(node, names):
    if isinstance(node, ast.Expression):
        return _evaluate(node.body, names)
    if isinstance(node, ast.Constant) and isinstance(node.value, int):
        return node.value
    if isinstance(node, ast.Name):
        return names[node.id]
    if isinstance(node, ast.BinOp):
        left, right = _evaluate(node.left, names), _evaluate(node.right, names)
        operators = {
            ast.Add: lambda: left + right,
            ast.Sub: lambda: left - right,
            ast.Mult: lambda: left * right,
            ast.LShift: lambda: left << right,
            ast.BitOr: lambda: left | right,
        }
        return operators[type(node.op)]()
    raise ValueError(f"unsupported expression in rvt.h: {ast.dump(node)}")


def parse(text: str) -> tuple[dict[str, int], dict[str, list[str]], dict[str, int]]:
    """Defines (name -> int), enums (name -> ordered member names) and enum
    member values (member -> int) of rvt.h.

    Enum members count from zero, or from the integer a member is given; a
    define may use them, so the enums are read first."""
    text = re.sub(r"/\*.*?\*/", "", text, flags=re.S)
    enums = {}
    names = {}
    for name, body in re.findall(r"enum\s+(\w+)\s*\{(.*?)\}\s*;", text, re.S):
        members = []
        value = 0
        for item in body.split(","):
            if not item.strip():
                continue
            match = re.fullmatch(r"\s*(RVT_\w+)\s*(?:=\s*(\d+)\s*)?", item)
            if not match:
                raise ValueError(f"enum {name} has a member this parser cannot read")
            member, given = match.groups()
            if given is not None:
                value = int(given)
            members.append(member)
            names[member] = value
            value += 1
        enums[name] = members
    defines = {}
    for name, value in re.findall(r"^#define[ \t]+(RVT_\w+)[ \t]+(.+)$", text, re.M):
        expression = re.sub(r"\b(0[xX][0-9a-fA-F]+|\d+)[uU]?\b", r"\1", value)
        defines[name] = _evaluate(ast.parse(expression, mode="eval"), names)
        names[name] = defines[name]
    values = {member: names[member] for members in enums.values() for member in members}
    return defines, enums, values


DEFINES, ENUMS, VALUES = parse(HEADER_FILE.read_text())


def _names(enum, prefix):
    """Lower-case member names without the prefix; the last member is the count."""
    members = ENUMS[enum][:-1]
    return tuple(m.removeprefix(prefix).lower() for m in members)


def _values(enum, prefix):
    """Lower-case member name -> value, for enums that do not count from zero."""
    return {m.removeprefix(prefix).lower(): VALUES[m] for m in ENUMS[enum][:-1]}


MAGIC = DEFINES["RVT_MAGIC"].to_bytes(4, "little")
VERSION = DEFINES["RVT_VERSION"]
HEADER_BYTES = DEFINES["RVT_HEADER_BYTES"]
FINGERPRINT_BYTES = DEFINES["RVT_FINGERPRINT_BYTES"]
ID_BYTES = DEFINES["RVT_ID_BYTES"]
NAME_BYTES = DEFINES["RVT_NAME_BYTES"]
THEME_VERSION_BYTES = DEFINES["RVT_THEME_VERSION_BYTES"]
AUTHOR_BYTES = DEFINES["RVT_AUTHOR_BYTES"]
LICENSE_BYTES = DEFINES["RVT_LICENSE_BYTES"]
REPOSITORY_BYTES = DEFINES["RVT_REPOSITORY_BYTES"]
NOTICE_MAX = DEFINES["RVT_NOTICE_MAX"]
LICENSE_TEXT_MAX = DEFINES["RVT_LICENSE_TEXT_MAX"]
FONT_MAX = DEFINES["RVT_FONT_MAX"]
FONT_FAMILY_BYTES = DEFINES["RVT_FONT_FAMILY_BYTES"]
# The fonts in file order: the one for Helvetica, then Helvetica Bold.
FONTS = ("regular", "bold")
PACK_HEADER_BYTES = DEFINES["RVT_PACK_HEADER_BYTES"]
APPEARANCES = {
    "light": DEFINES["RVT_APPEARANCE_LIGHT"],
    "dark": DEFINES["RVT_APPEARANCE_DARK"],
}
FLAGS = {
    "menu_covers_off": DEFINES["RVT_FLAG_MENU_COVERS_OFF"],
    "flat_now_playing": DEFINES["RVT_FLAG_FLAT_NOW_PLAYING"],
    "flat_icons": DEFINES["RVT_FLAG_FLAT_ICONS"],
    "full_width_menus": DEFINES["RVT_FLAG_FULL_WIDTH_MENUS"],
    "icons_on_accent": DEFINES["RVT_FLAG_ICONS_ON_ACCENT"],
}
SELECTION_RADIUS_MAX = DEFINES["RVT_SELECTION_RADIUS_MAX"]
PLAYBACK_RADIUS_MAX = DEFINES["RVT_PLAYBACK_RADIUS_MAX"]
ARTWORK_RADIUS_MAX = DEFINES["RVT_ARTWORK_RADIUS_MAX"]
COVER_RADIUS_MAX = DEFINES["RVT_COVER_RADIUS_MAX"]
GLASS_ELEMENTS = _names("rvt_glass_element", "RVT_GLASS_")
# The bytes of a glass pane, name -> offset.
GLASS_FIELDS = _values("rvt_glass_byte", "RVT_GLASS_")
GLASS_PANE_BYTES = VALUES["RVT_GLASS_PANE_BYTES"]
GLASS_PANES = DEFINES["RVT_GLASS_PANES"]
GLASS_BYTES = DEFINES["RVT_GLASS_BYTES"]
GLASS_FLAG_ACCENT = DEFINES["RVT_GLASS_FLAG_ACCENT"]
GLASS_FLAG_FULL = DEFINES["RVT_GLASS_FLAG_FULL"]
GLASS_FLAG_SCRUBBER = DEFINES["RVT_GLASS_FLAG_SCRUBBER"]
GLASS_FLAGS_ALL = DEFINES["RVT_GLASS_FLAGS_ALL"]
GLASS_SOFTNESS_SHIFT = DEFINES["RVT_GLASS_SOFTNESS_SHIFT"]
GLASS_SOFTNESS_MAX = DEFINES["RVT_GLASS_SOFTNESS_MAX"]
GLASS_BEND_MAX = DEFINES["RVT_GLASS_BEND_MAX"]
GLASS_CLEARNESS_MAX = DEFINES["RVT_GLASS_CLEARNESS_MAX"]
GLASS_NOW_PLAYING_RADIUS_MAX = DEFINES["RVT_GLASS_NOW_PLAYING_RADIUS_MAX"]
GLASS_COVER_FLOW_RADIUS_MAX = DEFINES["RVT_GLASS_COVER_FLOW_RADIUS_MAX"]
GLASS_QUICK_SCROLL_RADIUS_MAX = DEFINES["RVT_GLASS_QUICK_SCROLL_RADIUS_MAX"]
GLASS_SEARCH_RADIUS_MAX = DEFINES["RVT_GLASS_SEARCH_RADIUS_MAX"]
GLASS_BAR_RADIUS_MAX = DEFINES["RVT_GLASS_BAR_RADIUS_MAX"]
GLASS_CONTROL_RADIUS_MAX = DEFINES["RVT_GLASS_CONTROL_RADIUS_MAX"]
GLASS_CONTROL_RADIUS_SHIFT = DEFINES["RVT_GLASS_CONTROL_RADIUS_SHIFT"]
GLASS_FIELD_RADIUS_MAX = DEFINES["RVT_GLASS_FIELD_RADIUS_MAX"]
GLASS_BAR_MIN = DEFINES["RVT_GLASS_BAR_MIN"]
GLASS_BAR_MAX = DEFINES["RVT_GLASS_BAR_MAX"]
GLASS_WIDTH_MIN = DEFINES["RVT_GLASS_WIDTH_MIN"]
GLASS_WIDTH_MAX = DEFINES["RVT_GLASS_WIDTH_MAX"]
TINT_NONE = DEFINES["RVT_TINT_NONE"]
TINT_ROLE = DEFINES["RVT_TINT_ROLE"]
TINT_DARKNESS = DEFINES["RVT_TINT_DARKNESS"]
TINT_SOLID = DEFINES["RVT_TINT_SOLID"]
TINT_SHADED = DEFINES["RVT_TINT_SHADED"]
SOLID_FLOOR = DEFINES["RVT_SOLID_FLOOR"]
CATALOG_MAX = DEFINES["RVT_CATALOG_MAX"]
STYLE_COLORS = DEFINES["RVT_STYLE_COLORS"]
STYLE_FLAGS = DEFINES["RVT_STYLE_FLAGS"]
STYLE_PALETTES = DEFINES["RVT_STYLE_PALETTES"]
STYLE_TINTS = DEFINES["RVT_STYLE_TINTS"]
STYLE_BYTES = DEFINES["RVT_STYLE_BYTES"]
RECORD_BYTES = DEFINES["RVT_RECORD_BYTES"]
RELIGHT_BYTES = DEFINES["RVT_RELIGHT_BYTES"]
SCRATCH_BYTES = DEFINES["RVT_SCRATCH_BYTES"]
RECOLOR_MAX = DEFINES["RVT_RECOLOR_MAX"]
SCRATCH_PIXELS = DEFINES["RVT_SCRATCH_PIXELS"]
ALIASES_MAX = DEFINES["RVT_ALIASES_MAX"]
EXTENSION_BITMAP_BYTES = DEFINES["RVT_EXTENSION_BITMAP_BYTES"]
# Extension bitmap kinds, name -> the kind word.
EXTENSION_KINDS = _values("rvt_extension_kind", "RVT_EXTENSION_")
BMAP_HEADER_BYTES = DEFINES["RVT_BMAP_HEADER_BYTES"]
EXTENSION_BITMAPS_MAX = DEFINES["RVT_EXTENSION_BITMAPS_MAX"]
EXTENSION_BITMAP_MAX_BYTES = DEFINES["RVT_EXTENSION_BITMAP_MAX_BYTES"]
# The largest extension bitmap table: every bitmap at the cap, padded.
EXTENSION_TABLE_MAX_BYTES = EXTENSION_BITMAPS_MAX * (
    EXTENSION_BITMAP_BYTES + EXTENSION_BITMAP_MAX_BYTES
)
# A Settings icon's rows: Mask8, stride 80, 121 rows.
MENU_ROWS_BYTES = 80 * 121
ROLES = _names("rvt_role", "RVT_ROLE_")
# The roles a tint byte can name.
TINT_ROLES = ROLES[: DEFINES["RVT_TINT_ROLES"]]
ACCENTS = _names("rvt_accent", "RVT_ACCENT_")
ACCENT_SLOTS = _names("rvt_accent_slot", "RVT_SLOT_")
KINDS = _names("rvt_kind", "RVT_KIND_")
PIXEL_KINDS = ("pixels", "pixels_lz")
LZ_WINDOW = DEFINES["RVT_LZ_WINDOW"]
LZ_MIN_MATCH = DEFINES["RVT_LZ_MIN_MATCH"]
RELIGHT_FIELDS = _names("rvt_relight", "RVT_RELIGHT_")

# The header fields in RVT_HEADER_* order.
HEADER = struct.Struct(
    f"<4sHHI{FINGERPRINT_BYTES}s{ID_BYTES}s{NAME_BYTES}s"
    f"{THEME_VERSION_BYTES}s{AUTHOR_BYTES}s{LICENSE_BYTES}s{REPOSITORY_BYTES}s"
    f"{FONT_FAMILY_BYTES}s"
)
HEADER_OFFSETS = (
    DEFINES["RVT_HEADER_MAGIC"],
    DEFINES["RVT_HEADER_VERSION"],
    DEFINES["RVT_HEADER_SECTIONS"],
    DEFINES["RVT_HEADER_CRC"],
    DEFINES["RVT_HEADER_FINGERPRINT"],
    DEFINES["RVT_HEADER_ID"],
    DEFINES["RVT_HEADER_NAME"],
    DEFINES["RVT_HEADER_THEME_VERSION"],
    DEFINES["RVT_HEADER_AUTHOR"],
    DEFINES["RVT_HEADER_LICENSE"],
    DEFINES["RVT_HEADER_REPOSITORY"],
    DEFINES["RVT_HEADER_FONT_FAMILY"],
)
CRC_OFFSET = DEFINES["RVT_HEADER_CRC"]
# An entry of the section table in RVT_SECTION_* order: name hash, kind, codec,
# zero, offset, stored bytes, decoded bytes, CRC-32 of the decoded bytes.
SECTION = struct.Struct("<IBBHIIII")
SECTION_OFFSETS = (
    DEFINES["RVT_SECTION_NAME"],
    DEFINES["RVT_SECTION_KIND"],
    DEFINES["RVT_SECTION_CODEC"],
    DEFINES["RVT_SECTION_ZERO"],
    DEFINES["RVT_SECTION_OFFSET"],
    DEFINES["RVT_SECTION_STORED"],
    DEFINES["RVT_SECTION_SIZE"],
    DEFINES["RVT_SECTION_CRC"],
)
SECTIONS_MAX = DEFINES["RVT_SECTIONS_MAX"]
SECTION_DATA = DEFINES["RVT_SECTION_DATA"]
RAW, LZ = DEFINES["RVT_CODEC_RAW"], DEFINES["RVT_CODEC_LZ"]
# The sections in the order of the file, name -> name hash.
SECTIONS = {
    "light": DEFINES["RVT_HASH_LIGHT"],
    "dark": DEFINES["RVT_HASH_DARK"],
    "light-glass": DEFINES["RVT_HASH_LIGHT_GLASS"],
    "dark-glass": DEFINES["RVT_HASH_DARK_GLASS"],
    "font-regular": DEFINES["RVT_HASH_FONT_REGULAR"],
    "font-bold": DEFINES["RVT_HASH_FONT_BOLD"],
    "notice": DEFINES["RVT_HASH_NOTICE"],
    "license": DEFINES["RVT_HASH_LICENSE"],
}
# The most bytes of each section but the packs, and the ones lz may store.
SECTION_LIMITS = {
    "light-glass": GLASS_BYTES,
    "dark-glass": GLASS_BYTES,
    "font-regular": FONT_MAX,
    "font-bold": FONT_MAX,
    "notice": NOTICE_MAX,
    "license": LICENSE_TEXT_MAX,
}
TEXTS = ("notice", "license")
# A pack header in RVT_PACK_* order: record count, extension bitmap count.
PACK = struct.Struct("<II")
PACK_OFFSETS = (
    DEFINES["RVT_PACK_RECORDS"],
    DEFINES["RVT_PACK_EXTENSION_BITMAPS"],
)
# A record: catalog index, kind, payload bytes.
RECORD = struct.Struct("<III")
# An extension bitmap: owner hash, asset hash, kind, stored bytes, decoded
# bytes, tint byte (TINT_NONE or TINT_ROLE plus a tint role, no coverage bits).
EXTENSION_BITMAP = struct.Struct("<IIIIII")
PAIR = struct.Struct("<4s4s")
RELIGHT = struct.Struct(f"<{len(RELIGHT_FIELDS)}i")


def fnv1a(data: bytes) -> int:
    """FNV-1a, the hash the core keys extension ids and asset names with."""
    value = 2166136261
    for byte in data:
        value = (value ^ byte) * 16777619 & 0xFFFFFFFF
    return value


def _field_offsets(layout: struct.Struct) -> tuple[int, ...]:
    """Where each field of a little-endian layout starts; a counted `s` is
    one field, a counted number is that many."""
    offsets = []
    at = 0
    for count, code in re.findall(r"(\d*)([a-zA-Z])", layout.format):
        fields = [count + code] if code == "s" else [code] * int(count or 1)
        for field in fields:
            offsets.append(at)
            at += struct.calcsize(field)
    return tuple(offsets)


if (
    MAGIC != b"RVT0"
    or HEADER.size != HEADER_BYTES
    or _field_offsets(HEADER) != HEADER_OFFSETS
    or SECTION.size != DEFINES["RVT_SECTION_BYTES"]
    or _field_offsets(SECTION) != SECTION_OFFSETS
    or any(fnv1a(name.encode()) != value for name, value in SECTIONS.items())
    or PACK.size != PACK_HEADER_BYTES
    or _field_offsets(PACK) != PACK_OFFSETS
    or RECORD.size != RECORD_BYTES
    or EXTENSION_BITMAP.size != EXTENSION_BITMAP_BYTES
    or EXTENSION_KINDS != {"bitmap": 1, "bitmap_lz": 2}
    or BMAP_HEADER_BYTES != 28
    or GLASS_ELEMENTS
    != ("now_playing", "cover_flow", "selection_bar", "quick_scroll", "search")
    or GLASS_FIELDS["extra"] + 6 > GLASS_PANE_BYTES
    or EXTENSION_BITMAP_MAX_BYTES < BMAP_HEADER_BYTES + MENU_ROWS_BYTES
    or STYLE_COLORS != 0
    or STYLE_FLAGS != len(ROLES) * 4
    or STYLE_PALETTES != STYLE_FLAGS + 4
    or STYLE_TINTS != STYLE_PALETTES + len(ACCENTS) * len(ACCENT_SLOTS) * 4
    or STYLE_BYTES != STYLE_TINTS + CATALOG_MAX
    or RELIGHT.size != RELIGHT_BYTES
    or KINDS != ("pixels", "recolor", "alias", "invert", "relight", "pixels_lz")
    or LZ_WINDOW != 4096
    or LZ_MIN_MATCH != 3
    or TINT_ROLE + len(TINT_ROLES) > 16
    or TINT_DARKNESS < 16
    or TINT_SOLID < 16
    or TINT_DARKNESS & TINT_SOLID
    or TINT_SHADED != TINT_DARKNESS | TINT_SOLID
    or not 0 < SOLID_FLOOR <= 255
    or RECOLOR_MAX * PAIR.size > SCRATCH_BYTES
    or SCRATCH_PIXELS + 256 > SCRATCH_BYTES
):
    raise ValueError("rvt/data/rvt.h does not match the layout this module encodes")


def align(size: int) -> int:
    return size + -size % 4


def check_id(value: str, where: str = "id") -> str:
    if not isinstance(value, str) or not ID_PATTERN.fullmatch(value):
        raise ValueError(f"{where}: expected [a-z0-9][a-z0-9_-]{{0,30}}")
    return value


def check_text(value: str, where: str, limit: int) -> str:
    """A non-empty string without control characters of at most `limit`
    UTF-8 bytes."""
    if not isinstance(value, str) or not value:
        raise ValueError(f"{where}: expected a non-empty string")
    if any(ord(c) < 32 or ord(c) == 127 for c in value):
        raise ValueError(f"{where}: control characters are not allowed")
    if len(value.encode()) > limit:
        raise ValueError(f"{where}: exceeds {limit} UTF-8 bytes")
    return value


def check_name(value: str, where: str = "name") -> str:
    return check_text(value, where, NAME_BYTES - 1)


def check_version(value: str, where: str = "version") -> str:
    if not isinstance(value, str) or not VERSION_PATTERN.fullmatch(value):
        raise ValueError(f"{where}: expected 1 to 31 printable ASCII characters")
    return value


def check_author(value: str, where: str = "author") -> str:
    return check_text(value, where, AUTHOR_BYTES - 1)


def check_license(value: str, where: str = "license") -> str:
    if not isinstance(value, str) or not LICENSE_PATTERN.fullmatch(value):
        raise ValueError(f"{where}: expected an SPDX id of at most 31 characters")
    return value


def check_repository(value: str, where: str = "repository") -> str:
    if not isinstance(value, str) or not REPOSITORY_PATTERN.fullmatch(value):
        raise ValueError(f"{where}: expected an https:// URL of at most 167 characters")
    return value


# The metadata keys of the header, each required, with its check. theme.toml
# gives all but the licence, which credits.toml gives.
METADATA = {
    "version": check_version,
    "author": check_author,
    "license": check_license,
    "repository": check_repository,
}


def check_metadata(metadata: dict) -> dict:
    """The four metadata strings, each checked."""
    unknown = metadata.keys() - METADATA.keys()
    if unknown:
        raise ValueError(f"metadata: unknown key {sorted(unknown)[0]!r}")
    for key, check in METADATA.items():
        if key not in metadata:
            raise ValueError(f"{key}: required")
        check(metadata[key])
    return {key: metadata[key] for key in METADATA}


def encode_pack(body: bytes, count: int, bitmaps: int = 0) -> bytes:
    """Pack header and body; the body is the style prefix, the padded records
    and the `bitmaps` extension bitmaps after them."""
    if len(body) % 4:
        raise ValueError("pack body is not a multiple of 4 bytes")
    return PACK.pack(count, bitmaps) + body


def encode_file(
    fingerprint: bytes,
    identifier: str,
    name: str,
    packs: dict[str, tuple[bytes, int, int]],
    metadata: dict,
    license_text: bytes,
    notice: bytes | None = None,
    fonts: dict[str, bytes] | None = None,
    font_family: str | None = None,
    glass: dict[str, bytes] | None = None,
) -> bytes:
    """A complete .rvt: packs maps an appearance name to (body, record count,
    extension bitmap count), metadata a key of METADATA to its string, fonts a
    name of FONTS to the file's bytes. font_family, the id of a font that
    ships with the appearance extension, goes without fonts. glass maps an
    appearance name to its glass section. The notice and the licence text are
    stored as lz where that is smaller."""
    from rvt import lz  # lz takes its constants from this module

    if len(fingerprint) != FINGERPRINT_BYTES:
        raise ValueError(f"fingerprint must be {FINGERPRINT_BYTES} bytes")
    check_id(identifier)
    check_name(name)
    metadata = check_metadata(metadata)
    if not packs:
        raise ValueError("a theme needs a light or dark appearance")
    fonts = fonts or {}
    if fonts.keys() - set(FONTS):
        raise ValueError(
            f"fonts: unknown font {sorted(fonts.keys() - set(FONTS))[0]!r}"
        )
    if "bold" in fonts and "regular" not in fonts:
        raise ValueError("fonts: a bold font needs a regular one")
    if font_family is not None:
        check_id(font_family, "font family")
        if fonts:
            raise ValueError("fonts: a font family goes without font files")
    sections = {key: encode_pack(*packs[key]) for key in APPEARANCES if key in packs}
    for key, content in sorted((glass or {}).items(), reverse=True):
        if key not in packs:
            raise ValueError(f"{key}-glass: the theme has no {key} appearance")
        sections[f"{key}-glass"] = content
    sections |= {f"font-{key}": fonts[key] for key in FONTS if key in fonts}
    if notice is not None:
        sections["notice"] = notice
    sections["license"] = license_text
    for key, limit in SECTION_LIMITS.items():
        if key in sections and not 0 < len(sections[key]) <= limit:
            raise ValueError(f"{key}: expected 1 to {limit} bytes")
    table = bytearray()
    data = bytearray()
    start = HEADER_BYTES + len(sections) * SECTION.size
    for key, content in sections.items():
        stored, codec = content, RAW
        if key in TEXTS and len(stream := lz.lz_encode(content)) < len(content):
            stored, codec = stream, LZ
        table += SECTION.pack(
            SECTIONS[key],
            SECTION_DATA,
            codec,
            0,
            start + len(data),
            len(stored),
            len(content),
            zlib.crc32(content),
        )
        data += stored + bytes(-len(stored) % 4)
    header = bytearray(
        HEADER.pack(
            MAGIC,
            VERSION,
            len(sections),
            0,
            fingerprint,
            identifier.encode("ascii"),
            name.encode(),
            *(metadata[key].encode() for key in METADATA),
            (font_family or "").encode("ascii"),
        )
        + table
    )
    struct.pack_into("<I", header, CRC_OFFSET, zlib.crc32(header))
    return bytes(header) + bytes(data)


def _cstring(field, where, encoding):
    end = field.find(b"\0")
    if end < 0:
        raise ValueError(f"{where}: missing NUL terminator")
    if any(field[end:]):
        raise ValueError(f"{where}: bytes after the NUL terminator must be zero")
    try:
        return field[:end].decode(encoding)
    except UnicodeDecodeError:
        raise ValueError(f"{where}: invalid {encoding}") from None


def decode_sections(data: bytes, count: int) -> dict[str, bytes]:
    """The decoded sections of a file by name, after checking the table, that
    the sections follow it without gaps, and their CRCs. A section of an
    unknown name is left out, whatever its kind and codec: a later compiler may
    write it. Its place is checked, and its CRC when the codec is known."""
    from rvt import lz  # lz takes its constants from this module

    names = {value: key for key, value in SECTIONS.items()}
    sections = {}
    seen = set()
    expected = HEADER_BYTES + count * SECTION.size
    for index in range(count):
        value, kind, codec, zero, offset, stored, size, crc = SECTION.unpack_from(
            data, HEADER_BYTES + index * SECTION.size
        )
        key = names.get(value)
        where = f"section {key or f'{value:#010x}'}"
        if value in seen:
            raise ValueError(f"{where}: occurs twice")
        seen.add(value)
        if key is not None:
            if kind != SECTION_DATA or zero or codec not in (RAW, LZ):
                raise ValueError(f"{where}: bad kind or codec")
            if codec == LZ and key not in TEXTS:
                raise ValueError(f"{where}: is not stored raw")
            if not stored or (codec == RAW and stored != size):
                raise ValueError(f"{where}: bad size")
        if key in SECTION_LIMITS and not 0 < size <= SECTION_LIMITS[key]:
            raise ValueError(f"{where}: expected 1 to {SECTION_LIMITS[key]} bytes")
        if offset != expected or offset + stored > len(data):
            raise ValueError(f"{where}: is misplaced")
        content = bytes(data[offset : offset + stored])
        expected = align(offset + stored)
        if any(data[offset + stored : expected]):
            raise ValueError(f"{where}: padding must be zero")
        if codec == LZ:
            content = lz.lz_decode(content, size)
        if codec in (RAW, LZ) and zlib.crc32(content) != crc:
            raise ValueError(f"{where}: CRC-32 mismatch")
        if key is not None:
            sections[key] = content
    if len(data) != expected:
        raise ValueError(f"file: expected {expected} bytes, got {len(data)}")
    return sections


def decode_pack(pack: bytes, where: str) -> tuple[bytes, int, int]:
    """(body, record count, extension bitmap count) of a pack section."""
    if len(pack) < PACK_HEADER_BYTES + STYLE_BYTES or len(pack) % 4:
        raise ValueError(f"section {where}: a pack of {len(pack)} bytes")
    count, bitmaps = PACK.unpack_from(pack)
    if bitmaps > EXTENSION_BITMAPS_MAX:
        raise ValueError(f"section {where}: {bitmaps} extension bitmaps")
    return pack[PACK_HEADER_BYTES:], count, bitmaps


def decode_file(data: bytes) -> dict:
    """The header fields, the fonts and texts (None for an absent one) and the
    packs as appearance -> (body, record count, extension bitmap count)."""
    if len(data) < HEADER_BYTES:
        raise ValueError(f"header: expected {HEADER_BYTES} bytes, got {len(data)}")
    magic, version, count, crc, fingerprint, raw_id, raw_name, *rest = (
        HEADER.unpack_from(data)
    )
    *raw_metadata, raw_family = rest
    if magic != MAGIC:
        raise ValueError(f"header: bad magic {magic!r}")
    if version != VERSION:
        raise ValueError(f"header: version {version} is not {VERSION}")
    if not 0 < count <= SECTIONS_MAX:
        raise ValueError(f"header: {count} sections, expected 1 to {SECTIONS_MAX}")
    if len(data) < HEADER_BYTES + count * SECTION.size:
        raise ValueError("header: the section table is cut off")
    sealed = bytearray(data[: HEADER_BYTES + count * SECTION.size])
    struct.pack_into("<I", sealed, CRC_OFFSET, 0)
    if zlib.crc32(sealed) != crc:
        raise ValueError("header: CRC-32 mismatch")
    sections = decode_sections(data, count)
    packs = {
        key: decode_pack(sections[key], key) for key in APPEARANCES if key in sections
    }
    if not packs:
        raise ValueError("file: has no light or dark pack")
    if "license" not in sections:
        raise ValueError("file: has no licence text")
    for key in APPEARANCES:
        if f"{key}-glass" in sections and key not in sections:
            raise ValueError(f"file: has {key} glass and no {key} pack")
    if "font-bold" in sections and "font-regular" not in sections:
        raise ValueError("file: a bold font needs a regular one")
    family = _cstring(raw_family, "header font family", "ascii") or None
    if family is not None:
        check_id(family, "header font family")
        if "font-regular" in sections:
            raise ValueError("header: a font family goes without font files")
    metadata = {
        key: check(_cstring(raw, f"header {key}", "utf-8"), f"header {key}")
        for (key, check), raw in zip(METADATA.items(), raw_metadata)
    }
    return {
        "format": version,
        "fingerprint": bytes(fingerprint),
        "id": check_id(_cstring(raw_id, "header id", "ascii"), "header id"),
        "name": check_name(_cstring(raw_name, "header name", "utf-8"), "header name"),
        **metadata,
        **{f"{key}_font": sections.get(f"font-{key}") for key in FONTS},
        "font_family": family,
        "notice": sections.get("notice"),
        "license_text": sections["license"],
        "packs": packs,
        "glass": {
            key: sections[f"{key}-glass"]
            for key in APPEARANCES
            if f"{key}-glass" in sections
        },
    }
