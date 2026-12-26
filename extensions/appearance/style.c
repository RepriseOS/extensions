/* SPDX-License-Identifier: GPL-3.0-only */

#include "style.h"
#include "pixel.h"
#include "rv_libc.h"

#define RGB(r, g, b) {r, g, b, 255}

/* Apple's colours for the base roles, background to icon_tint. The stock
 * screens draw in these colours, so the draw hooks recognise a stock draw by
 * them. They are the colours while no pack is loaded. */
static const uint8_t stock[RVT_ROLE_ICON_TINT + 1][4] = {
    RGB(255, 255, 255), RGB(0, 0, 0),      RGB(35, 108, 197),  RGB(49, 133, 208),
    RGB(255, 255, 255), RGB(35, 108, 197), RGB(126, 129, 131), RGB(49, 133, 208),
};
#undef RGB

const rv_text_id accent_labels[ACCENTS] = {
    RV_TEXT(theme),          RV_TEXT(accent, blue),
    RV_TEXT(accent, teal),   RV_TEXT(accent, green),
    RV_TEXT(accent, yellow), RV_TEXT(accent, orange),
    RV_TEXT(accent, red),    RV_TEXT(accent, pink),
    RV_TEXT(accent, purple), RV_TEXT(accent, graphite),
    RV_TEXT(accent, mono),
};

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
    uint8_t flags, selection_radius, playback_radius, artwork_radius, cover_radius;
    uint8_t accents[RVT_ACCENTS][RVT_ACCENT_SLOTS][4];
    uint8_t tint[RVT_CATALOG_MAX / 2];
} pack;

/* Where the colours come from: Apple's stock row, Classic's pack or a theme's pack. */
static enum { PACK_NONE, PACK_CLASSIC, PACK_THEME } pack_from;

static int dark;
static unsigned accent; /* enum accent */

static unsigned palette(void)
{
    return palette_of[accent - ACCENT_FIRST];
}

void color_mix(uint8_t out[4], const uint8_t *from, const uint8_t *to, unsigned weight)
{
    for (unsigned i = 0; i < 3; i++)
        out[i] = (uint8_t)div255(from[i] * (255 - weight) + to[i] * weight + 127);
    out[3] = 255;
}

const uint8_t *style_color(enum rvt_role role)
{
    if ((unsigned)role >= RVT_ROLES)
        role = RVT_ROLE_TEXT;
    if (pack_from == PACK_NONE)
        return style_stock_color(role);
    unsigned slot = accent_slot[role];
    return accent && slot ? pack.accents[palette()][slot - 1] : pack.colors[role];
}

/* The derived roles have no stock colour of their own; they read as text. */
const uint8_t *style_stock_color(enum rvt_role role)
{
    return stock[(unsigned)role <= RVT_ROLE_ICON_TINT ? role : RVT_ROLE_TEXT];
}

void style_set(const uint8_t *prefix, int theme)
{
    const uint8_t *tint = prefix + RVT_STYLE_TINTS;
    memcpy(pack.colors, prefix + RVT_STYLE_COLORS, sizeof pack.colors);
    pack.flags = prefix[RVT_STYLE_FLAGS];
    pack.selection_radius = prefix[RVT_STYLE_BAR_RADII] & RVT_SELECTION_RADIUS_MASK;
    pack.playback_radius = prefix[RVT_STYLE_BAR_RADII] >> RVT_PLAYBACK_RADIUS_SHIFT;
    pack.artwork_radius = prefix[RVT_STYLE_ARTWORK_RADIUS];
    pack.cover_radius = prefix[RVT_STYLE_COVER_RADIUS];
    memcpy(pack.accents, prefix + RVT_STYLE_PALETTES, sizeof pack.accents);
    for (unsigned i = 0; i < RVT_CATALOG_MAX; i += 2)
        pack.tint[i / 2] = (uint8_t)((tint[i] & 15) | (tint[i + 1] << 4));
    pack_from = theme ? PACK_THEME : PACK_CLASSIC;
}

void style_reset(void)
{
    pack_from = PACK_NONE;
    dark = 0;
    accent = ACCENT_DEFAULT;
}

int style_loaded(void)
{
    return pack_from != PACK_NONE;
}

int style_from_theme(void)
{
    return pack_from == PACK_THEME;
}

void style_set_dark(int value)
{
    dark = !!value;
}

int style_dark(void)
{
    return dark;
}

void style_set_accent(unsigned value)
{
    accent = value < ACCENTS ? value : ACCENT_DEFAULT;
}

unsigned style_accent(void)
{
    return accent;
}

int style_mono(void)
{
    return accent && palette() == RVT_ACCENT_MONO;
}

int style_not_stock(void)
{
    return dark || style_from_theme() || style_accent_art_active();
}

unsigned style_flags(void)
{
    return style_from_theme() ? pack.flags : 0;
}

int style_selection_radius(void)
{
    return style_from_theme() ? pack.selection_radius : 0;
}

int style_playback_radius(void)
{
    return style_from_theme() ? pack.playback_radius : 0;
}

int style_artwork_radius(void)
{
    return style_from_theme() ? pack.artwork_radius - 1 : -1;
}

int style_cover_radius(void)
{
    return style_from_theme() ? pack.cover_radius : 0;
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

int style_accent_art_active(void)
{
    return style_from_theme() || (accent && palette() != RVT_ACCENT_BLUE);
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
