/* SPDX-License-Identifier: GPL-3.0-only */

/* The colours on screen: Apple's light roles, or those of Classic's pack or
 * a theme's pack, with the accent chosen on top.
 * Every colour is RGBA bytes, alpha 255. */

#ifndef STYLE_H
#define STYLE_H
#include "rvt.h"
#include <stdint.h>

/* The accent setting, in the order the list shows: Theme keeps the look's own
 * accent colours, then the named accents. */
enum accent {
    ACCENT_DEFAULT,
    ACCENT_FIRST,
    ACCENT_BLUE = ACCENT_FIRST, /* Apple's */
    ACCENTS = ACCENT_FIRST + RVT_ACCENTS,
    ACCENT_MONO = ACCENTS - 1
};

extern const rv_text_id accent_labels[ACCENTS];

/* What the modules ask of the look all the time. `main` holds it for all of them. A
 * module that asks sets style_state from main_service when it loads. */
struct style_state {
    uint8_t loaded;     /* a pack gives the colours, Classic's or a theme's */
    uint8_t from_theme; /* that pack is a theme's */
    uint8_t dark, accent;
    /* A theme's flags and corner radii, see the functions below. */
    uint8_t flags, selection_radius, playback_radius, picture_radius, cover_radius;
    /* glass_service.holds while a view can lie on glass, else NULL. */
    int (*glass_holds)(const void *view);
};
extern struct style_state *style_state;

/* 1 when a pack gives the colours, Classic's or a theme's. */
static inline int style_loaded(void)
{
    return style_state->loaded;
}

/* 1 when that pack is a theme's. */
static inline int style_from_theme(void)
{
    return style_state->from_theme;
}

static inline int style_dark(void)
{
    return style_state->dark;
}

static inline void style_set_dark(int dark)
{
    style_state->dark = !!dark;
}

static inline unsigned style_accent(void)
{
    return style_state->accent;
}

static inline void style_set_accent(unsigned accent)
{
    style_state->accent = (uint8_t)(accent < ACCENTS ? accent : ACCENT_DEFAULT);
}

/* 1 under the Mono accent. */
static inline int style_mono(void)
{
    return style_state->accent == ACCENT_MONO;
}

/* RVT_FLAG_* of the theme, 0 for the stock look. */
static inline unsigned style_flags(void)
{
    return style_state->flags;
}

/* The theme's corner radii: the selection bar in lists, Now Playing's bar,
 * the pictures in tall list rows (-1 follows the selection bar) and the covers of
 * Now Playing and Cover Flow. */
static inline int style_selection_radius(void)
{
    return style_state->selection_radius;
}

static inline int style_playback_radius(void)
{
    return style_state->playback_radius;
}

static inline int style_artwork_radius(void)
{
    return style_state->picture_radius - 1;
}

static inline int style_cover_radius(void)
{
    return style_state->cover_radius;
}

/* Whether stock accent artwork and the selection bar follow the colours:
 * under a theme always, under the stock look for accents other than Blue. */
static inline int style_accent_art_active(void)
{
    return style_state->from_theme || style_state->accent > ACCENT_BLUE;
}

/* Anything but the stock light look with its own accent. */
static inline int style_not_stock(void)
{
    return style_state->dark || style_accent_art_active();
}

/* Apple's light colours and the look's own accent. */
static inline void style_reset(void)
{
    struct style_state *s = style_state;
    s->loaded = s->from_theme = s->dark = s->accent = s->flags = 0;
    s->selection_radius = s->playback_radius = 0;
    s->picture_radius = s->cover_radius = 0;
}

/* Whether a view lies on glass, so that its colours are set there. */
static inline int glass_holds(const void *view)
{
    int (*holds)(const void *view) = style_state->glass_holds;
    return holds && holds(view);
}

/* A base role's colour in Apple's light look, which is what the stock
 * screens draw in and the draw hooks recognise. */
const uint8_t *style_stock_color(enum rvt_role role);

/* In the themed module: */

/* A role's colour under the current appearance and accent. */
const uint8_t *style_color(enum rvt_role role);
/* The style prefix of a pack (RVT_STYLE_BYTES) replaces the stock colours:
 * a theme's, or with `theme` 0 Classic's from the classic asset. */
void style_set(const uint8_t *prefix, int theme);
/* Whether a catalog bitmap is tinted, and the colour of the role it is
 * tinted with; ask only for tinted ones. */
int style_tinted(unsigned asset);
const uint8_t *style_tint_color(unsigned asset);
/* Gradient start, gradient end and top line of the selection bar; 0 keeps
 * the stock bar. */
int style_selection_bar(uint8_t out[3][4]);

/* Weighted brightness scaled by 256 (black 0, white 255 * 256), and whether a
 * colour reads as a dark surface. */
static inline int color_brightness(const uint8_t *color)
{
    return 54 * color[0] + 183 * color[1] + 19 * color[2];
}

static inline int color_dark(const uint8_t *color)
{
    return color_brightness(color) < 128 * 256;
}

/* Each channel of `from` moved toward `to` by weight / 255; `out` is opaque. */
void color_mix(uint8_t out[4], const uint8_t *from, const uint8_t *to, unsigned weight);

#endif
