/* SPDX-License-Identifier: GPL-3.0-only */

/* The colours of the pack on the screen, in the themed module. */

#include "rv_libc.h"
#include "style.h"

/* The palette each listed accent is, in rvt_accent order. */
static const uint8_t palette_of[ACCENTS - ACCENT_FIRST] = {
    RVT_ACCENT_BLUE,     RVT_ACCENT_TEAL, RVT_ACCENT_GREEN, RVT_ACCENT_YELLOW,
    RVT_ACCENT_ORANGE,   RVT_ACCENT_RED,  RVT_ACCENT_PINK,  RVT_ACCENT_PURPLE,
    RVT_ACCENT_GRAPHITE, RVT_ACCENT_MONO,
};

/* Which palette slot of an accent replaces a role, plus one; 0 keeps the role. */
static const uint8_t accent_slot[RVT_ROLES] = {
    [RVT_ROLE_ACCENT_FILL] = RVT_SLOT_ACCENT_FILL + 1,
    [RVT_ROLE_ACCENT_TEXT] = RVT_SLOT_ACCENT_TEXT + 1,
    [RVT_ROLE_SELECTION] = RVT_SLOT_SELECTION + 1,
    [RVT_ROLE_ON_ACCENT] = RVT_SLOT_ON_ACCENT + 1,
    [RVT_ROLE_ICON_TINT] = RVT_SLOT_ICON_TINT + 1,
    [RVT_ROLE_SELECTION_START] = RVT_SLOT_SELECTION_START + 1,
    [RVT_ROLE_SELECTION_END] = RVT_SLOT_SELECTION_END + 1,
    [RVT_ROLE_SELECTION_TOP_LINE] = RVT_SLOT_SELECTION_TOP_LINE + 1,
    [RVT_ROLE_ACCENT_WASH] = RVT_SLOT_ACCENT_WASH + 1,
};

/* The pack's style prefix, tint roles packed two per byte. */
static struct {
    uint8_t colors[RVT_ROLES][4];
    uint8_t accents[RVT_ACCENTS][RVT_ACCENT_SLOTS][4];
    uint8_t tint[RVT_CATALOG_MAX / 2];
} pack;

static unsigned palette(void)
{
    return palette_of[style_state->accent - ACCENT_FIRST];
}

const uint8_t *style_color(enum rvt_role role)
{
    if ((unsigned)role >= RVT_ROLES)
        role = RVT_ROLE_TEXT;
    if (!style_state->loaded)
        return style_stock_color(role);
    unsigned slot = accent_slot[role];
    return style_state->accent && slot ? pack.accents[palette()][slot - 1]
                                       : pack.colors[role];
}

void style_set(const uint8_t *prefix, int theme)
{
    struct style_state *s = style_state;
    const uint8_t *tint = prefix + RVT_STYLE_TINTS;
    memcpy(pack.colors, prefix + RVT_STYLE_COLORS, sizeof pack.colors);
    memcpy(pack.accents, prefix + RVT_STYLE_PALETTES, sizeof pack.accents);
    for (unsigned i = 0; i < RVT_CATALOG_MAX; i += 2)
        pack.tint[i / 2] = (uint8_t)((tint[i] & 15) | (tint[i + 1] << 4));
    s->loaded = 1;
    s->from_theme = (uint8_t)theme;
    s->flags = s->selection_radius = s->playback_radius = 0;
    s->picture_radius = s->cover_radius = 0;
    if (!theme)
        return;
    s->flags = prefix[RVT_STYLE_FLAGS];
    s->selection_radius = prefix[RVT_STYLE_BAR_RADII] & RVT_SELECTION_RADIUS_MASK;
    s->playback_radius = prefix[RVT_STYLE_BAR_RADII] >> RVT_PLAYBACK_RADIUS_SHIFT;
    s->picture_radius = prefix[RVT_STYLE_ARTWORK_RADIUS];
    s->cover_radius = prefix[RVT_STYLE_COVER_RADIUS];
}

static unsigned tint_role(unsigned asset)
{
    if (!style_from_theme() || asset >= RVT_CATALOG_MAX)
        return RVT_TINT_NONE;
    return (pack.tint[asset / 2] >> (asset % 2 * 4)) & 15;
}

int style_tinted(unsigned asset)
{
    return tint_role(asset) != RVT_TINT_NONE;
}

const uint8_t *style_tint_color(unsigned asset)
{
    return style_color((enum rvt_role)(tint_role(asset) - RVT_TINT_ROLE));
}

int style_selection_bar(uint8_t out[3][4])
{
    if (!style_accent_art_active())
        return 0;
    memcpy(out[0], style_color(RVT_ROLE_SELECTION_START), 4);
    memcpy(out[1], style_color(RVT_ROLE_SELECTION_END), 4);
    memcpy(out[2], style_color(RVT_ROLE_SELECTION_TOP_LINE), 4);
    return 1;
}
