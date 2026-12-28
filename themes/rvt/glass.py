# SPDX-License-Identifier: GPL-3.0-only
"""[light.glass] and [dark.glass]: the options of the glass elements, and the
section of the file they become. The compiler writes every value, so the iPod
needs no defaults. docs/authoring.md describes the keys."""

from rvt import rvtfile
from rvt.errors import fail

ELEMENTS = rvtfile.GLASS_ELEMENTS
NOW_PLAYING, COVER_FLOW, SELECTION_BAR, QUICK_SCROLL, SEARCH = ELEMENTS
# The elements the values directly in [<appearance>.glass] apply to. The
# selection bar is an opaque bar with light on it, so its values are its own.
PANES = (NOW_PLAYING, COVER_FLOW, QUICK_SCROLL, SEARCH)
ACCENT = "accent"
TINT = "tint"
# Percent keys of a pane, their byte in the file, and the greatest percentage.
# 100 percent is 255, or the unit given.
PERCENT = {
    "tint_top": ("tint_top", 100, 255),
    "tint_bottom": ("tint_bottom", 100, 255),
    "clearness": ("clearness", 100, rvtfile.GLASS_CLEARNESS_MAX),
    "saturation": ("saturation", 200, 128),
    "light_top": ("light_top", 100, 255),
    "light_side": ("light_side", 100, 255),
    "light_bottom": ("light_bottom", 100, 255),
    "edge_reflection": ("edge_reflection", 100, 255),
    "edge_spill": ("edge_spill", 100, 255),
    "edge_min_brightness": ("edge_min_brightness", 100, 255),
    "edge_shade": ("edge_shade", 100, 255),
    "shadow": ("shadow", 100, 255),
}
BEND = "bend"
SOFTNESS = "softness"
RADIUS = "corner_radius"
SHARED = (TINT, *PERCENT, SOFTNESS, BEND)
RADIUS_MAX = {
    NOW_PLAYING: rvtfile.GLASS_NOW_PLAYING_RADIUS_MAX,
    COVER_FLOW: rvtfile.GLASS_COVER_FLOW_RADIUS_MAX,
    QUICK_SCROLL: rvtfile.GLASS_QUICK_SCROLL_RADIUS_MAX,
    SEARCH: rvtfile.GLASS_SEARCH_RADIUS_MAX,
}
FIT, SCRUBBER = "fit_controls", "round_scrubber"
BAR_HEIGHT, GROOVE_COLOR, GROOVE_OPACITY = (
    "bar_height",
    "groove_color",
    "groove_opacity",
)
WIDTH_MIN, WIDTH_MAX = "min_width", "max_width"
FIELD_COLOR, FIELD_OPACITY = "field_color", "field_opacity"
BAR_RADIUS, CONTROL_RADIUS = "bar_corner_radius", "control_corner_radius"
FIELD_RADIUS = "field_corner_radius"
# The radii of what lies on a pane, with their greatest values.
INNER_RADIUS_MAX = {
    BAR_RADIUS: rvtfile.GLASS_BAR_RADIUS_MAX,
    CONTROL_RADIUS: rvtfile.GLASS_CONTROL_RADIUS_MAX,
    FIELD_RADIUS: rvtfile.GLASS_FIELD_RADIUS_MAX,
}
KEYS = {
    NOW_PLAYING: (
        *SHARED,
        RADIUS,
        FIT,
        SCRUBBER,
        BAR_HEIGHT,
        BAR_RADIUS,
        CONTROL_RADIUS,
        GROOVE_COLOR,
        GROOVE_OPACITY,
    ),
    COVER_FLOW: (*SHARED, RADIUS, WIDTH_MIN, WIDTH_MAX),
    SELECTION_BAR: (
        TINT,
        "tint_top",
        "tint_bottom",
        "light_top",
        "light_side",
        "light_bottom",
        "edge_shade",
    ),
    QUICK_SCROLL: (*SHARED, RADIUS),
    SEARCH: (*SHARED, RADIUS, FIELD_COLOR, FIELD_OPACITY, FIELD_RADIUS),
}

# What a theme gets that only turns an element on.
_LIGHT = {
    TINT: "#c8c8c8",
    "tint_top": 40,
    "tint_bottom": 40,
    "clearness": 50,
    "saturation": 141,
    SOFTNESS: 3,
    BEND: 9,
    "light_top": 100,
    "light_side": 80,
    "light_bottom": 90,
    "edge_reflection": 90,
    "edge_min_brightness": 100,
    "edge_shade": 0,
    "shadow": 12,
}
_DARK = {
    TINT: "#ffffff",
    "tint_top": 4,
    "tint_bottom": 1,
    "clearness": 50,
    "saturation": 125,
    SOFTNESS: 3,
    BEND: 9,
    "light_top": 55,
    "light_side": 16,
    "light_bottom": 31,
    "edge_reflection": 90,
    "edge_min_brightness": 35,
    "edge_shade": 0,
    "shadow": 0,
}
_NOW_PLAYING = {
    "edge_spill": 26,
    RADIUS: 15,
    FIT: True,
    SCRUBBER: False,
    BAR_HEIGHT: 5,
    BAR_RADIUS: rvtfile.GLASS_BAR_RADIUS_MAX,
    CONTROL_RADIUS: rvtfile.GLASS_CONTROL_RADIUS_MAX,
}
_COVER_FLOW = {"edge_spill": 39, RADIUS: 22, WIDTH_MIN: 170, WIDTH_MAX: 300}
_QUICK_SCROLL = {"edge_spill": 26, RADIUS: 18}
# Less shows through where a row of letters is read.
_SEARCH = {
    "edge_spill": 26,
    "clearness": 34,
    RADIUS: rvtfile.GLASS_SEARCH_RADIUS_MAX,
    FIELD_COLOR: "#ffffff",
    FIELD_RADIUS: rvtfile.GLASS_FIELD_RADIUS_MAX,
}
_SELECTION_BAR = {
    TINT: ACCENT,
    "tint_top": 78,
    "tint_bottom": 90,
    "light_top": 90,
    "light_side": 35,
    "light_bottom": 55,
    "edge_shade": 4,
}
DEFAULTS = {
    "light": {
        NOW_PLAYING: _LIGHT
        | _NOW_PLAYING
        | {GROOVE_COLOR: "#000000", GROOVE_OPACITY: 15},
        COVER_FLOW: _LIGHT | _COVER_FLOW,
        SELECTION_BAR: _SELECTION_BAR,
        QUICK_SCROLL: _LIGHT | _QUICK_SCROLL,
        SEARCH: _LIGHT | _SEARCH | {FIELD_OPACITY: 92},
    },
    "dark": {
        NOW_PLAYING: _DARK
        | _NOW_PLAYING
        | {GROOVE_COLOR: "#ffffff", GROOVE_OPACITY: 20},
        COVER_FLOW: _DARK | _COVER_FLOW,
        SELECTION_BAR: _SELECTION_BAR,
        QUICK_SCROLL: _DARK | _QUICK_SCROLL,
        SEARCH: _DARK | _SEARCH | {FIELD_OPACITY: 24},
    },
}


def _whole(value, low: int, high: int, where: str) -> int:
    if type(value) is not int or not low <= value <= high:
        fail(where, f"expected a whole number from {low} to {high}")
    return value


def check(key: str, value, element: str | None, where: str):
    """The value of a key, checked; element is None for a shared one."""
    from rvt import theme  # theme takes its glass table from this module

    if key == TINT:
        return value if value == ACCENT else theme.color(value, where)
    if key in (GROOVE_COLOR, FIELD_COLOR):
        return theme.color(value, where)
    if key in PERCENT:
        return _whole(value, 0, PERCENT[key][1], where)
    if key in (GROOVE_OPACITY, FIELD_OPACITY):
        return _whole(value, 0, 100, where)
    if key == BEND:
        return _whole(value, 0, rvtfile.GLASS_BEND_MAX, where)
    if key == SOFTNESS:
        return _whole(value, 0, rvtfile.GLASS_SOFTNESS_MAX, where)
    if key == RADIUS:
        return _whole(value, 0, RADIUS_MAX[element], where)
    if key in INNER_RADIUS_MAX:
        return _whole(value, 0, INNER_RADIUS_MAX[key], where)
    if key == BAR_HEIGHT:
        return _whole(value, rvtfile.GLASS_BAR_MIN, rvtfile.GLASS_BAR_MAX, where)
    if key in (WIDTH_MIN, WIDTH_MAX):
        return _whole(value, rvtfile.GLASS_WIDTH_MIN, rvtfile.GLASS_WIDTH_MAX, where)
    if not isinstance(value, bool):
        fail(where, "expected true or false")
    return value


def resolve(appearance: str, table) -> dict | None:
    """Element -> every option, for the elements that are glass; None without
    any. `table` is [<appearance>.glass] or None. An element is true, false or a
    table. One left out is on, but for the selection bar."""
    if table is None:
        return None
    where = f"{appearance}.glass"
    if not isinstance(table, dict):
        fail(where, "expected a table")
    shared = {}
    for key in sorted(table.keys() - set(ELEMENTS)):
        if key not in SHARED:
            known = ", ".join(sorted([*SHARED, *ELEMENTS]))
            fail(f"{where}.{key}", f"unknown key; known: {known}")
        shared[key] = check(key, table[key], None, f"{where}.{key}")
    result = {}
    for element in ELEMENTS:
        at = f"{where}.{element}"
        own = table.get(element, element in PANES)
        if own is False:
            continue
        if own is True:
            own = {}
        if not isinstance(own, dict):
            fail(at, "expected true, false or a table")
        for key in sorted(own):
            if key not in KEYS[element]:
                known = ", ".join(sorted(KEYS[element]))
                fail(f"{at}.{key}", f"unknown key; known: {known}")
        values = dict(DEFAULTS[appearance][element])
        if element in PANES:
            values |= shared
        values |= {k: check(k, v, element, f"{at}.{k}") for k, v in own.items()}
        if element == COVER_FLOW and values[WIDTH_MIN] > values[WIDTH_MAX]:
            fail(f"{at}.{WIDTH_MIN}", f"is greater than {WIDTH_MAX}")
        result[element] = values
    return result or None


def scaled(percent: int, full: int) -> int:
    return min(255, (percent * full + 50) // 100)


def encode(elements: dict) -> bytes:
    """The section of an appearance from resolve()'s values."""
    data = bytearray(rvtfile.GLASS_BYTES)
    byte = rvtfile.GLASS_FIELDS
    for index, element in enumerate(ELEMENTS):
        if element not in elements:
            continue
        values = elements[element]
        data[0] |= 1 << index
        pane = bytearray(rvtfile.GLASS_PANE_BYTES)
        if values[TINT] == ACCENT:
            pane[byte["flags"]] |= rvtfile.GLASS_FLAG_ACCENT
        else:
            pane[:3] = bytes.fromhex(values[TINT][1:])
        for key, (name, _, full) in PERCENT.items():
            if key in values:
                pane[byte[name]] = scaled(values[key], full)
        pane[byte["bend"]] = values.get(BEND, 0)
        pane[byte["flags"]] |= values.get(SOFTNESS, 0) << rvtfile.GLASS_SOFTNESS_SHIFT
        pane[byte["radius"]] = values.get(RADIUS, 0)
        extra = byte["extra"]
        if element == NOW_PLAYING:
            if not values[FIT]:
                pane[byte["flags"]] |= rvtfile.GLASS_FLAG_FULL
            if values[SCRUBBER]:
                pane[byte["flags"]] |= rvtfile.GLASS_FLAG_SCRUBBER
            pane[extra] = values[BAR_HEIGHT]
            pane[extra + 1 : extra + 4] = bytes.fromhex(values[GROOVE_COLOR][1:])
            pane[extra + 4] = scaled(values[GROOVE_OPACITY], 255)
            pane[extra + 5] = (
                values[BAR_RADIUS]
                | values[CONTROL_RADIUS] << rvtfile.GLASS_CONTROL_RADIUS_SHIFT
            )
        elif element == COVER_FLOW:
            pane[extra] = values[WIDTH_MIN] // 2
            pane[extra + 1] = values[WIDTH_MAX] // 2
        elif element == SEARCH:
            pane[extra : extra + 3] = bytes.fromhex(values[FIELD_COLOR][1:])
            pane[extra + 3] = scaled(values[FIELD_OPACITY], 255)
            pane[extra + 4] = values[FIELD_RADIUS]
        at = rvtfile.GLASS_PANES + index * rvtfile.GLASS_PANE_BYTES
        data[at : at + len(pane)] = pane
    return bytes(data)


def decode(data: bytes, where: str) -> dict[str, dict[str, int]]:
    """Element -> the bytes of its pane by name, for the elements that are
    glass; ValueError for values the iPod refuses."""
    if len(data) < rvtfile.GLASS_BYTES:
        raise ValueError(f"{where}: {len(data)} bytes, expected {rvtfile.GLASS_BYTES}")
    if not data[0] or data[0] >> len(ELEMENTS) or any(data[1 : rvtfile.GLASS_PANES]):
        raise ValueError(f"{where}: names unknown glass elements")
    result = {}
    byte = rvtfile.GLASS_FIELDS
    for index, element in enumerate(ELEMENTS):
        at = rvtfile.GLASS_PANES + index * rvtfile.GLASS_PANE_BYTES
        pane = data[at : at + rvtfile.GLASS_PANE_BYTES]
        if not data[0] & 1 << index:
            continue
        values = {name: pane[offset] for name, offset in byte.items()}
        extra = pane[byte["extra"] :]
        softness = values["flags"] >> rvtfile.GLASS_SOFTNESS_SHIFT
        values["flags"] &= (1 << rvtfile.GLASS_SOFTNESS_SHIFT) - 1
        values[SOFTNESS] = softness
        del values["extra"]
        if element == NOW_PLAYING:
            values |= {
                "bar_height": extra[0],
                "groove_color": extra[1:5].hex(),
                BAR_RADIUS: extra[5] & (1 << rvtfile.GLASS_CONTROL_RADIUS_SHIFT) - 1,
                CONTROL_RADIUS: extra[5] >> rvtfile.GLASS_CONTROL_RADIUS_SHIFT,
            }
        elif element == COVER_FLOW:
            values |= {"min_width": 2 * extra[0], "max_width": 2 * extra[1]}
        elif element == SEARCH:
            values |= {FIELD_COLOR: extra[:4].hex(), FIELD_RADIUS: extra[4]}
        if (
            values["bend"] > rvtfile.GLASS_BEND_MAX
            or values["clearness"] > rvtfile.GLASS_CLEARNESS_MAX
            or softness > rvtfile.GLASS_SOFTNESS_MAX
            or values["flags"] & ~rvtfile.GLASS_FLAGS_ALL
            or values["radius"] > RADIUS_MAX.get(element, 0)
            or any(values.get(k, 0) > most for k, most in INNER_RADIUS_MAX.items())
            or not rvtfile.GLASS_BAR_MIN
            <= values.get("bar_height", rvtfile.GLASS_BAR_MIN)
            <= rvtfile.GLASS_BAR_MAX
            or not rvtfile.GLASS_WIDTH_MIN
            <= values.get("min_width", rvtfile.GLASS_WIDTH_MIN)
            <= values.get("max_width", rvtfile.GLASS_WIDTH_MAX)
            <= rvtfile.GLASS_WIDTH_MAX
        ):
            raise ValueError(f"{where}: {element} is out of range")
        result[element] = values
    return result
