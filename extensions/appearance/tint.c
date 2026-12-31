/* SPDX-License-Identifier: GPL-3.0-only */

#include "tint.h"
#include "assets.h"
#include "catalog.h"
#include "ext.h"
#include "osos-2.0.5.h"
#include "pixel.h"
#include "rv_api.h"
#include "rv_libc.h"
#include "style.h"
#include <stddef.h>

/* One past the index of the bitmap whose palette holds the on-accent colour
 * between the two halves of one blit; 0 when none. */
static uint32_t highlighted;

/* The greys of the bitmaps that keep their shading: for each a header, then a byte per
 * palette entry or pixel. */
struct shades {
    uint32_t index, count; /* count is 0 in the last one */
};

static uint8_t *shades;

/* The label colours that contrast with the artwork, picked once per switch:
 * the wells, the Search field, the contrast texts, then the calendar's
 * active cell, inactive cell and page; alpha 0 where the stock colour stays. */
enum {
    CONTRAST_WELL,
    CONTRAST_FIELD = WELLS,
    CONTRAST_TEXT,
    CONTRAST_CALENDAR = CONTRAST_TEXT + CATALOG_CONTRAST_TEXTS,
    CONTRASTS = CONTRAST_CALENDAR + 3
};

static uint8_t contrast[CONTRASTS][4];

/* Palette entries and ARGB pixels are BGRA; coverage stays in the alpha byte.
 * Every palette entry is visited; clear ARGB pixels keep their bytes so stock
 * art still compares exactly. */
static void each_entry(uint8_t *entry, uint32_t colors, pixel_fn fn,
                       const uint8_t *color)
{
    for (; colors--; entry += 4)
        fn(entry, color);
}

void tint_each_pixel(uint32_t index, pixel_fn fn, const uint8_t *color)
{
    uint32_t colors, width, height, stride;
    uint8_t *entry = catalog_palette(index, &colors);
    if (entry) {
        each_entry(entry, colors, fn, color);
        return;
    }
    uint8_t *row = catalog_argb(index, &width, &height, &stride);
    if (!row)
        return;
    for (; height--; row += stride)
        for (uint8_t *p = row, *end = row + width * 4; p < end; p += 4)
            if (p[3])
                fn(p, color);
}

/* The palette entries or pixels of a bitmap: rows of `row` entries, `stride` bytes
 * apart. Returns their number, 0 for a mask and RGB565. */
static uint32_t entries_of(uint32_t index, uint8_t **first, uint32_t *row,
                           uint32_t *stride)
{
    uint32_t colors, height;
    if ((*first = catalog_palette(index, &colors))) {
        *row = colors;
        *stride = colors * 4;
        return colors;
    }
    *first = catalog_argb(index, row, &height, stride);
    return *first ? *row * height : 0;
}

static uint32_t shades_bytes(uint32_t count)
{
    return (uint32_t)sizeof(struct shades) + ((count + 3) & ~3u);
}

void tint_note_shades(const uint8_t *tints)
{
    uint8_t *entry;
    uint32_t row, stride, count, bytes = sizeof(struct shades);
    if (shades)
        rv_free(self, shades);
    shades = NULL;
    for (uint32_t i = 0; tints && i < RVT_CATALOG_MAX; i++)
        if (tints[i] >= RVT_TINT_SHADED &&
            (count = entries_of(i, &entry, &row, &stride)))
            bytes += shades_bytes(count);
    if (bytes == sizeof(struct shades) || !(shades = rv_alloc(self, bytes)))
        return;
    uint8_t *to = shades;
    for (uint32_t i = 0; i < RVT_CATALOG_MAX; i++) {
        if (tints[i] < RVT_TINT_SHADED ||
            !(count = entries_of(i, &entry, &row, &stride)))
            continue;
        struct shades *head = (void *)to;
        uint8_t *grey = to + sizeof *head;
        head->index = i;
        head->count = count;
        to += shades_bytes(count);
        for (; count; count -= row, entry += stride)
            for (uint32_t x = 0; x < row; x++)
                *grey++ = entry[x * 4];
    }
    ((struct shades *)(void *)to)->count = 0;
}

/* A tinted bitmap in `color`, or in shades of it. */
static void paint(uint32_t index, const uint8_t *color)
{
    static const uint8_t white[4] = {255, 255, 255, 255}, black[4] = {0, 0, 0, 255};
    const struct shades *head = (const void *)shades;
    while (head && head->count && head->index != index)
        head = (const void *)((const uint8_t *)head + shades_bytes(head->count));
    if (!head || !head->count) {
        tint_each_pixel(index, paint_bgra, color);
        return;
    }
    const uint8_t *grey = (const uint8_t *)(head + 1);
    uint8_t *entry, out[4];
    uint32_t row, stride, count = entries_of(index, &entry, &row, &stride);
    for (; count; count -= row, entry += stride)
        for (uint32_t x = 0; x < row; x++) {
            unsigned shade = *grey++;
            if (!entry[x * 4 + 3])
                continue;
            if (shade < 128)
                color_mix(out, color, black, 255 - shade * 255 / 128);
            else
                color_mix(out, color, white, (shade - 128) * 255 / 127);
            paint_bgra(entry + x * 4, out);
        }
}

int tint_bmap(void *bmap, uint32_t bytes, const uint8_t *color)
{
    uint8_t *b = bmap;
    uint32_t format = le16(b + BMap_format), stride = le16(b + BMap_stride);
    const uint8_t *bounds = b + BMap_bounds;
    uint32_t height = le32(bounds + 8) - le32(bounds),
             width = le32(bounds + 12) - le32(bounds + 4);
    uint8_t *rows = b + BMap_payload;
    if (bytes < BMap_payload || le32(b + BMap_payload_bytes) > bytes - BMap_payload)
        return 0;
    if (format == BMapFormat_Indexed8) {
        uint32_t colors = le32(b + BMap_colors);
        if (le32(b + BMap_payload_bytes) < 4 + colors * 4)
            return 0;
        each_entry(b + BMap_palette, colors, paint_bgra, color);
        return 1;
    }
    if (format != BMapFormat_BGRA8888 || le16(b + BMap_depth) != 32 ||
        width * 4 > stride || height * stride > le32(b + BMap_payload_bytes))
        return 0;
    for (; height--; rows += stride)
        for (uint8_t *p = rows, *end = rows + width * 4; p < end; p += 4)
            if (p[3])
                paint_bgra(p, color);
    return 1;
}

/* The pixel data of a bitmap context's bitmap, or NULL. */
static const uint8_t *context_pixels(const void *context)
{
    const uint8_t *bitmap =
        context ? RV_FIELD(context, GraphicsContext_bitmap, const uint8_t *) : NULL;
    return bitmap ? RV_FIELD(bitmap, Bitmap_pixels, const uint8_t *) : NULL;
}

/* The colour of an extension's icon. */
static const uint8_t *icon_color(const void *context)
{
    const uint8_t *bitmap = RV_FIELD(context, GraphicsContext_bitmap, const uint8_t *);
    const int32_t *size = (const int32_t *)(bitmap + Bitmap_bounds);
    int on_tile = (style_flags() & RVT_FLAG_ICONS_ON_ACCENT) &&
                  size[2] - size[0] == ICON_HEIGHT && size[3] - size[1] == ICON_WIDTH;
    return style_color(on_tile ? RVT_ROLE_ON_ACCENT : RVT_ROLE_ICON_TINT);
}

const uint8_t *tint_mask_color(const void *view)
{
    uint32_t index;
    const void *context = RV_FIELD(view, BitmapView_context, const void *);
    const uint8_t *pixels = context_pixels(context);
    const uint8_t *color = NULL;
    if (!pixels || !style_from_theme())
        return NULL;
    if (!catalog_from_pixels(pixels, &index))
        color = icon_color(context);
    else if (style_tinted(index))
        color = style_tint_color(index);
    if (color && (RV_FIELD(view, View_flags, uint32_t) & ViewFlags_Highlighted))
        return style_color(RVT_ROLE_ON_ACCENT);
    return color;
}

/* A tinted paletted bitmap: its palette takes the on-accent colour until the
 * end call. ARGB art would need every pixel rewritten twice per blit. A blit
 * inside another's two halves leaves the first one's bitmap the highlighted
 * one. */
static void highlight(const void *context)
{
    uint32_t index, colors;
    const uint8_t *pixels = context_pixels(context);
    if (highlighted || !pixels || !catalog_from_pixels(pixels, &index) ||
        !style_tinted(index) || !catalog_palette(index, &colors))
        return;
    paint(index, style_color(RVT_ROLE_ON_ACCENT));
    highlighted = index + 1;
}

void tint_highlight_begin(const void *view, const void *context)
{
    if (style_from_theme() &&
        (RV_FIELD(view, View_flags, uint32_t) & ViewFlags_Highlighted))
        highlight(context);
}

void tint_marker_highlight_begin(const void *cell, const void *context)
{
    uint32_t index;
    const uint8_t *art =
        context_pixels(RV_FIELD(cell, CalendarDayCell_art, const void *));
    if (style_from_theme() && art && catalog_from_pixels(art, &index) &&
        index == catalog_calendar_cell(CALENDAR_HILITE))
        highlight(context);
}

void tint_highlight_end(void)
{
    if (!highlighted)
        return;
    paint(highlighted - 1, style_tint_color(highlighted - 1));
    highlighted = 0;
}

/* The text or background role, whichever differs more in brightness from `art`. */
static const uint8_t *contrast_with(const uint8_t *art)
{
    const uint8_t *text = style_color(RVT_ROLE_TEXT),
                  *background = style_color(RVT_ROLE_BACKGROUND);
    int reference = color_brightness(art);
    int text_gap = color_brightness(text) - reference;
    int background_gap = color_brightness(background) - reference;
    if (text_gap < 0)
        text_gap = -text_gap;
    if (background_gap < 0)
        background_gap = -background_gap;
    return text_gap >= background_gap ? text : background;
}

/* Entry `slot` of `contrast`: the role against the centre pixel of `index`,
 * or nothing when the art is clear. */
static void pick_contrast(unsigned slot, uint32_t index)
{
    uint8_t art[4];
    if (catalog_center_pixel(index, art))
        memcpy(contrast[slot], contrast_with(art), 4);
    else
        memset(contrast[slot], 0, 4);
}

static void pick_contrasts(void)
{
    uint8_t art[4];
    const uint8_t *background = style_color(RVT_ROLE_BACKGROUND);
    for (unsigned well = 0; well < WELLS; well++)
        pick_contrast(CONTRAST_WELL + well, catalog_well_center(well));
    pick_contrast(CONTRAST_FIELD, catalog_field_center());
    for (unsigned entry = 0; entry < CATALOG_CONTRAST_TEXTS; entry++)
        pick_contrast(CONTRAST_TEXT + entry, catalog_contrast_art(entry));
    /* A clear cell counts as the page: the role that contrasts with the
     * background, mixed halfway toward it for days of other months. */
    for (unsigned place = CALENDAR_ACTIVE; place <= CALENDAR_INACTIVE; place++) {
        const uint8_t *behind =
            catalog_center_pixel(catalog_calendar_cell(place), art) ? art : background;
        const uint8_t *color = contrast_with(behind);
        if (place == CALENDAR_ACTIVE)
            memcpy(contrast[CONTRAST_CALENDAR + place], color, 4);
        else
            color_mix(contrast[CONTRAST_CALENDAR + place], color, behind, 128);
    }
    color_mix(contrast[CONTRAST_CALENDAR + 2], contrast_with(background), background,
              128);
}

void tint_refresh(void)
{
    if (style_from_theme())
        for (uint32_t i = 0; i < RVT_CATALOG_MAX; i++)
            if (style_tinted(i))
                paint(i, style_tint_color(i));
    pick_contrasts();
}

static const uint8_t *picked(unsigned slot)
{
    return style_from_theme() && contrast[slot][3] ? contrast[slot] : NULL;
}

const uint8_t *tint_well_letter_color(unsigned well)
{
    /* Classic dark repaints the Now Playing well. */
    if (well == WELL_NOW_PLAYING && style_dark() && contrast[CONTRAST_WELL + well][3])
        return contrast[CONTRAST_WELL + well];
    return well < WELLS ? picked(CONTRAST_WELL + well) : NULL;
}

const uint8_t *tint_field_text_color(void)
{
    return picked(CONTRAST_FIELD);
}

const uint8_t *tint_contrast_text_color(uint32_t view)
{
    int entry = style_from_theme() ? catalog_contrast_text(view) : -1;
    return entry < 0 ? NULL : picked(CONTRAST_TEXT + (unsigned)entry);
}

const uint8_t *tint_calendar_text_color(unsigned place, uint8_t out[4])
{
    unsigned slot = place == CALENDAR_HEADER ? 2 : place;
    /* Dark repaints the day cells. Their numbers follow the contrast rule there. */
    int dark_cell = place != CALENDAR_HEADER && style_dark();
    if (place == CALENDAR_HILITE || place > CALENDAR_HEADER ||
        !(dark_cell || picked(CONTRAST_CALENDAR + slot)))
        return NULL;
    if (place == CALENDAR_ACTIVE)
        return contrast[CONTRAST_CALENDAR];
    memcpy(out, contrast[CONTRAST_CALENDAR + slot], 4);
    return out;
}
