/* SPDX-License-Identifier: GPL-3.0-only */

#include "font_glyphs.h"
#include "osos-2.0.5.h"
#include "outlines.h"
#include "script_table.h"

#include <stddef.h>
#include "rv_libc.h"

enum { MAX_PPEM = 64, FONT_STYLE_BOLD = 1, RASTER_FLAG_AA = 1 };

/* ScalableFont_GetGlyphMetrics fills this record. */
struct metrics {
    uint32_t reserved, width, height;
    int16_t advance, left, reserved_short, top;
};

_Static_assert(offsetof(struct metrics, width) == GlyphMetrics_width &&
                   offsetof(struct metrics, height) == GlyphMetrics_height &&
                   offsetof(struct metrics, advance) == GlyphMetrics_advance &&
                   offsetof(struct metrics, left) == GlyphMetrics_left &&
                   offsetof(struct metrics, top) == GlyphMetrics_top &&
                   sizeof(struct metrics) == GlyphMetrics_bytes,
               "glyph metrics layout changed");

/* The FreeType 2.2.1 records the smooth rasterizer reads. */
struct ft_outline {
    int16_t n_contours, n_points;
    struct outline_point *points;
    uint8_t *tags;
    int16_t *contours;
    int32_t flags;
};

struct ft_bitmap {
    int32_t rows, width, pitch;
    uint8_t *buffer;
    int16_t num_grays;
    uint8_t pixel_mode, palette_mode;
    void *palette;
};

struct ft_raster_params {
    const struct ft_bitmap *target;
    const struct ft_outline *source;
    int32_t flags;
    void *spans[4], *user;
    int32_t clip_box[4];
};

/* The firmware's 32-bit layouts; host tests build them with wider pointers. */
_Static_assert(sizeof(void *) != 4 ||
                   (offsetof(struct ft_outline, n_contours) == FT_Outline_n_contours &&
                    offsetof(struct ft_outline, n_points) == FT_Outline_n_points &&
                    offsetof(struct ft_outline, points) == FT_Outline_points &&
                    offsetof(struct ft_outline, tags) == FT_Outline_tags &&
                    offsetof(struct ft_outline, contours) == FT_Outline_contours &&
                    offsetof(struct ft_outline, flags) == FT_Outline_flags &&
                    sizeof(struct ft_outline) == FT_Outline_bytes),
               "FreeType outline layout changed");
_Static_assert(sizeof(void *) != 4 ||
                   (offsetof(struct ft_bitmap, rows) == FT_Bitmap_rows &&
                    offsetof(struct ft_bitmap, width) == FT_Bitmap_width &&
                    offsetof(struct ft_bitmap, pitch) == FT_Bitmap_pitch &&
                    offsetof(struct ft_bitmap, buffer) == FT_Bitmap_buffer &&
                    sizeof(struct ft_bitmap) == FT_Bitmap_bytes),
               "FreeType bitmap layout changed");
_Static_assert(
    sizeof(void *) != 4 ||
        (offsetof(struct ft_raster_params, target) == FT_Raster_Params_target &&
         offsetof(struct ft_raster_params, source) == FT_Raster_Params_source &&
         offsetof(struct ft_raster_params, flags) == FT_Raster_Params_flags &&
         sizeof(struct ft_raster_params) == FT_Raster_Params_bytes),
    "FreeType raster parameters layout changed");

typedef int (*raster_render_fn)(void *raster, const struct ft_raster_params *params);

/* The smooth module's raster. FreeType sets it up once at start and keeps it. */
static void *raster;
static raster_render_fn raster_render;

static int find_raster(void)
{
    if (raster_render)
        return 1;
    void *library = FontScaler_Engine;
    void *smooth = library ? FT_Get_Module(library, "smooth") : NULL;
    if (!smooth)
        return 0;
    raster = RV_FIELD(smooth, FT_Renderer_raster, void *);
    if (!raster)
        return 0;
    raster_render = RV_FIELD(smooth, FT_Renderer_raster_render, raster_render_fn);
    return raster_render != NULL;
}

static int is_bold(const void *font)
{
    return RV_FIELD(font, Font_style, uint8_t) & FONT_STYLE_BOLD;
}

/* The script and glyph behind an index of font_glyph_index. */
static int indexed(uint32_t index, int *script, int *glyph)
{
    for (int s = 0; s < SCRIPT_COUNT; s++) {
        uint32_t span = scripts[s].last - scripts[s].first + 1u;
        if (index < scripts[s].index || index >= scripts[s].index + span)
            continue;
        *script = s;
        *glyph = outlines_glyph(s, scripts[s].first + (index - scripts[s].index));
        return *glyph >= 0;
    }
    return 0;
}

/* FreeType's scales for the font's FT_Set_Char_Size request. */
static int font_scale(const void *font, unsigned units_per_em, int32_t *x_scale,
                      int32_t *y_scale, unsigned *x_ppem)
{
    if (RV_FIELD(font, ScalableFont_file_slot, int32_t) == -1)
        return 0;
    const void *size = RV_FIELD(font, ScalableFont_size, const void *);
    if (!size)
        return 0;
    *x_ppem = RV_FIELD(size, FT_Size_x_ppem, uint16_t);
    unsigned y_ppem = RV_FIELD(size, FT_Size_y_ppem, uint16_t);
    if (!*x_ppem || !y_ppem || *x_ppem > MAX_PPEM || y_ppem > MAX_PPEM)
        return 0;
    int32_t width = RV_FIELD(font, ScalableFont_char_width, int32_t);
    int32_t height = RV_FIELD(font, ScalableFont_char_height, int32_t);
    uint32_t hres = RV_FIELD(font, ScalableFont_hres, uint32_t);
    uint32_t vres = RV_FIELD(font, ScalableFont_vres, uint32_t);
    if (!width)
        width = height;
    else if (!height)
        height = width;
    width = width < 64 ? 64 : width;
    height = height < 64 ? 64 : height;
    hres = hres ? hres : 72;
    vres = vres ? vres : 72;
    *x_scale =
        outlines_div_fix((int32_t)((width * hres + 36) / 72), (int32_t)units_per_em);
    *y_scale =
        outlines_div_fix((int32_t)((height * vres + 36) / 72), (int32_t)units_per_em);
    return 1;
}

/* a / b, toward zero. Unsigned division keeps libgcc's signed one out. */
static int32_t divide(int32_t a, int32_t b)
{
    uint32_t q = (uint32_t)(a < 0 ? -a : a) / (uint32_t)(b < 0 ? -b : b);
    return (a < 0) != (b < 0) ? -(int32_t)q : (int32_t)q;
}

/* Turns `v` into a 16.16 unit vector; returns its length, 0 for a zero vector. */
static int32_t normalize(struct outline_point *v)
{
    uint32_t square = (uint32_t)(v->x * v->x + v->y * v->y), length = 0;
    for (uint32_t bit = 1u << 30; bit; bit >>= 2) {
        if (square >= length + bit) {
            square -= length + bit;
            length = (length >> 1) + bit;
        } else {
            length >>= 1;
        }
    }
    if (!length)
        return 0;
    v->x = divide(v->x * 65536, (int32_t)length);
    v->y = divide(v->y * 65536, (int32_t)length);
    return (int32_t)length;
}

/* Adapted from FreeType 2.13.3, src/base/ftoutln.c, FT_Outline_EmboldenXY.
 * Copyright (C) 1996-2024 David Turner, Robert Wilhelm, and Werner Lemberg.
 * Grows the outline by `strength` (26.6) to the right and up, keeping its
 * left and bottom edges. Assumes TrueType (clockwise) outlines. */
static void embolden(struct outline *o, int32_t strength)
{
    int32_t half = strength / 2;
    struct outline_point *points = o->points;
    int first, last = -1;
    for (int c = 0; c < o->contour_count; c++) {
        struct outline_point in = {0, 0}, out, anchor = {0, 0}, shift;
        int32_t l_in = 0, l_out, l_anchor = 0;
        first = last + 1;
        last = o->contours[c];
        /* j cycles through the points; i advances only when points move;
         * k marks the first moved point. */
        for (int i = last, j = first, k = -1; j != i && i != k;
             j = j < last ? j + 1 : first) {
            if (j != k) {
                out = (struct outline_point){points[j].x - points[i].x,
                                             points[j].y - points[i].y};
                l_out = normalize(&out);
                if (!l_out)
                    continue;
            } else {
                out = anchor;
                l_out = l_anchor;
            }
            if (l_in) {
                if (k < 0) {
                    k = i;
                    anchor = in;
                    l_anchor = l_in;
                }
                int32_t d =
                    outlines_mul_fix(in.x, out.x) + outlines_mul_fix(in.y, out.y);
                /* Shift only for a turn of less than about 160 degrees. */
                if (d > -0xf000) {
                    d += 0x10000;
                    shift = (struct outline_point){-(in.y + out.y), in.x + out.x};
                    int32_t q =
                        outlines_mul_fix(out.y, in.x) - outlines_mul_fix(out.x, in.y);
                    int32_t l = l_in < l_out ? l_in : l_out;
                    /* Limit the shift where segments collapse. */
                    if (outlines_mul_fix(half, q) <= outlines_mul_fix(l, d)) {
                        shift.x = divide(shift.x * half, d);
                        shift.y = divide(shift.y * half, d);
                    } else {
                        shift.x = divide(shift.x * l, q);
                        shift.y = divide(shift.y * l, q);
                    }
                } else {
                    shift = (struct outline_point){0, 0};
                }
                for (; i != j; i = i < last ? i + 1 : first) {
                    points[i].x += half + shift.x;
                    points[i].y += half + shift.y;
                }
            } else {
                i = j;
            }
            in = out;
            l_in = l_out;
        }
    }
}

struct box {
    int32_t left, bottom, right, top; /* 26.6, on whole pixels */
};

/* Loads glyph `index` at `font`'s size: the outline and its pixel box. */
static int load(const void *font, uint32_t index, struct outline *o, struct box *box)
{
    int script, glyph;
    int32_t x_scale, y_scale;
    unsigned x_ppem;
    if (!indexed(index, &script, &glyph) ||
        !font_scale(font, outlines_units_per_em(script), &x_scale, &y_scale, &x_ppem) ||
        !outlines_scale(script, glyph, x_scale, y_scale, o))
        return 0;
    if (is_bold(font)) {
        /* FreeType's FT_GlyphSlot_Embolden strength, 1/24 em. */
        int32_t strength = (int32_t)(x_ppem * 0x0aaa >> 10);
        embolden(o, strength);
        if (o->advance)
            o->advance += strength;
    }
    *box = (struct box){0, 0, 0, 0};
    for (int i = 0; i < o->point_count; i++) {
        const struct outline_point *p = &o->points[i];
        if (!i || p->x < box->left)
            box->left = p->x;
        if (!i || p->x > box->right)
            box->right = p->x;
        if (!i || p->y < box->bottom)
            box->bottom = p->y;
        if (!i || p->y > box->top)
            box->top = p->y;
    }
    box->left &= ~63;
    box->bottom &= ~63;
    box->right = (box->right + 63) & ~63;
    box->top = (box->top + 63) & ~63;
    return 1;
}

static void fill_metrics(const void *font, const struct outline *o,
                         const struct box *box, struct metrics *out)
{
    int height = (box->top - box->bottom) >> 6;
    int top = box->top >> 6;
    int ascent = RV_FIELD(font, Font_ascent, int16_t);
    int descent = RV_FIELD(font, Font_descent, int16_t);
    /* Static labels and marquee caches both use the stock face's line box.
     * Move outlying marks into that box while preserving their bitmap size. */
    if (ascent > 0 && descent >= 0 && height <= ascent + descent) {
        if (top > ascent)
            top = ascent;
        if (height - top > descent)
            top = height - descent;
    }
    int width = (box->right - box->left) >> 6;
    /* Back a combining mark up over the preceding letter. */
    int left = (box->left >> 6) - (o->advance ? 0 : width);
    *out = (struct metrics){
        .width = (uint32_t)width,
        .height = (uint32_t)height,
        .advance = (int16_t)((o->advance + 32) >> 6),
        .left = (int16_t)left,
        .top = (int16_t)top,
    };
}

uint32_t font_glyph_index(const void *font, uint32_t codepoint)
{
    (void)font;
    int s = script_of(codepoint);
    if (s < 0 || outlines_glyph(s, codepoint) < 0)
        return 0;
    return scripts[s].index + (codepoint - scripts[s].first);
}

uint32_t font_glyphs_index(uint32_t font, uint32_t codepoint, const void *next)
{
    uint32_t original = rv_hook_next(next, font, codepoint, 0, 0, 0, 0);
    return original ? original
                    : font_glyph_index((const void *)(uintptr_t)font, codepoint);
}

uint32_t font_glyphs_metrics(uint32_t font, uint32_t index, uint32_t out,
                             const void *next)
{
    int script, glyph;
    if (!indexed(index, &script, &glyph))
        return rv_hook_next(next, font, index, out, 0, 0, 0);
    struct outline outline;
    struct box box;
    if (!load((const void *)(uintptr_t)font, index, &outline, &box))
        return 0;
    fill_metrics((const void *)(uintptr_t)font, &outline, &box,
                 (struct metrics *)(uintptr_t)out);
    return 1;
}

int font_glyph_render(const void *font, uint32_t index, uint8_t *dest, unsigned stride)
{
    int script, glyph;
    if (!indexed(index, &script, &glyph))
        return -1;

    struct outline outline;
    struct box box;
    if (!load(font, index, &outline, &box))
        return 0;
    struct metrics metrics;
    fill_metrics(font, &outline, &box, &metrics);
    /* GlyphCache_Build renders into rows for the font's line box. */
    int ascent = RV_FIELD(font, Font_ascent, int16_t);
    int descent = RV_FIELD(font, Font_descent, int16_t);
    if (stride < metrics.width || (int)metrics.height > ascent + descent + 1)
        return 0;
    if (!metrics.width || !metrics.height)
        return 1;
    if (!find_raster())
        return 0;

    /* As ft_smooth_render: the box starts at 0, 0. The rasterizer writes
     * only covered spans, so the rows start cleared. */
    for (int i = 0; i < outline.point_count; i++) {
        outline.points[i].x -= box.left;
        outline.points[i].y -= box.bottom;
    }
    for (unsigned row = 0; row < metrics.height; row++)
        memset(dest + row * stride, 0, metrics.width);
    struct ft_outline source = {outline.contour_count, outline.point_count,
                                outline.points,        outline.tags,
                                outline.contours,      0};
    struct ft_bitmap target = {(int32_t)metrics.height, (int32_t)metrics.width,
                               (int32_t)stride, dest};
    struct ft_raster_params params = {&target, &source, RASTER_FLAG_AA};
    return raster_render(raster, &params) == 0;
}

uint32_t font_glyphs_render(uint32_t font, uint32_t unused, uint32_t index,
                            uint32_t dest, const void *next, uint32_t stride)
{
    int drawn = font_glyph_render((const void *)(uintptr_t)font, index,
                                  (uint8_t *)(uintptr_t)dest, stride);
    return drawn >= 0 ? (uint32_t)drawn
                      : rv_hook_next(next, font, unused, index, dest, stride, 0);
}
