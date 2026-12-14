/* SPDX-License-Identifier: GPL-3.0-only */

#include "font_glyphs.h"
#include "glyph_pack.h"
#include "osos-2.0.5.h"
#include "script_table.h"

#include <stddef.h>

enum { MAX_PPEM = 64, FONT_STYLE_BOLD = 1 };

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

static int is_bold(const void *font)
{
    return RV_FIELD(font, Font_style, uint8_t) & FONT_STYLE_BOLD;
}

/* The glyph behind a pack glyph index, with its script and face. */
static const struct glyph *indexed(uint32_t index, int *script, int *bold)
{
    for (int s = 0; s < SCRIPT_COUNT; s++) {
        uint32_t span = scripts[s].last - scripts[s].first + 1u;
        if (index < scripts[s].index || index >= scripts[s].index + 2 * span)
            continue;
        uint32_t offset = index - scripts[s].index;
        *script = s;
        *bold = offset >= span;
        return glyph_pack_lookup(s, scripts[s].first + offset % span, *bold);
    }
    return NULL;
}

static int scaled(int value, unsigned ppem)
{
    unsigned magnitude = value < 0 ? -value : value;
    int pixels = (magnitude * ppem + GLYPH_PPEM / 2) / GLYPH_PPEM;
    return value < 0 ? -pixels : pixels;
}

static unsigned extent(unsigned value, unsigned ppem)
{
    unsigned pixels = scaled(value, ppem);
    return value && !pixels ? 1 : pixels;
}

static int calculate_metrics(const void *font, const struct glyph *glyph,
                             struct metrics *out)
{
    if (RV_FIELD(font, ScalableFont_file_slot, int32_t) == -1)
        return 0;
    const void *size = RV_FIELD(font, ScalableFont_size, const void *);
    if (!size)
        return 0;
    unsigned x_ppem = RV_FIELD(size, FT_Size_x_ppem, uint16_t);
    unsigned y_ppem = RV_FIELD(size, FT_Size_y_ppem, uint16_t);
    if (!x_ppem || !y_ppem || x_ppem > MAX_PPEM || y_ppem > MAX_PPEM)
        return 0;
    int left = scaled(glyph->left, x_ppem);
    unsigned width = extent(glyph->width, x_ppem);
    if (!glyph->advance)
        left -= (int)width;

    int height = extent(glyph->height, y_ppem);
    int top = -scaled(glyph->top, y_ppem);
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
    *out = (struct metrics){
        .width = width,
        .height = height,
        .advance = extent(glyph->advance, x_ppem),
        .left = left,
        .top = top,
    };
    return 1;
}

uint32_t font_glyph_index(const void *font, uint32_t codepoint)
{
    int s = script_of(codepoint);
    if (s < 0 || !glyph_pack_lookup(s, codepoint, 0))
        return 0;
    uint32_t offset = codepoint - scripts[s].first;
    if (is_bold(font) && glyph_pack_lookup(s, codepoint, 1))
        offset += scripts[s].last - scripts[s].first + 1u;
    return scripts[s].index + offset;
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
    int script, bold;
    const struct glyph *glyph = indexed(index, &script, &bold);
    if (!glyph)
        return rv_hook_next(next, font, index, out, 0, 0, 0);
    return calculate_metrics((const void *)(uintptr_t)font, glyph,
                             (struct metrics *)(uintptr_t)out);
}

static unsigned overlap(unsigned from, unsigned to, unsigned cell, unsigned unit)
{
    unsigned start = cell * unit, end = start + unit;
    return (end < to ? end : to) - (start > from ? start : from);
}

static void render_scaled(const struct glyph *glyph, const uint8_t *source,
                          unsigned width, unsigned height, uint8_t *destination,
                          unsigned stride)
{
    /* In this integer grid, each output pixel covers glyph->width by glyph->height
     * units. Weight each intersecting source pixel by the area it contributes. */
    unsigned area = glyph->width * glyph->height;
    for (unsigned y = 0; y < height; ++y) {
        unsigned top = y * glyph->height, bottom = top + glyph->height;
        for (unsigned x = 0; x < width; ++x) {
            unsigned left = x * glyph->width, right = left + glyph->width;
            unsigned coverage = 0;
            for (unsigned row = top / height; row * height < bottom; ++row) {
                unsigned weight_y = overlap(top, bottom, row, height);
                for (unsigned column = left / width; column * width < right; ++column) {
                    unsigned weight_x = overlap(left, right, column, width);
                    coverage +=
                        source[row * glyph->width + column] * weight_x * weight_y;
                }
            }
            destination[x] = (coverage * 17 + area / 2) / area;
        }
        destination += stride;
    }
}

int font_glyph_render(const void *font, uint32_t index, uint8_t *dest, unsigned stride)
{
    int script, bold;
    const struct glyph *glyph = indexed(index, &script, &bold);
    if (!glyph)
        return -1;

    struct metrics metrics;
    if (!calculate_metrics(font, glyph, &metrics) || stride < metrics.width)
        return 0;
    /* GlyphCache_Build renders into rows for the font's line box. */
    int ascent = RV_FIELD(font, Font_ascent, int16_t);
    int descent = RV_FIELD(font, Font_descent, int16_t);
    if ((int)metrics.height > ascent + descent + 1)
        return 0;
    if (!metrics.width || !metrics.height)
        return 1;
    uint8_t source[GLYPH_MAX_PIXELS];
    if (!glyph_pack_unpack(script, glyph, bold, source, sizeof(source)))
        return 0;
    render_scaled(glyph, source, metrics.width, metrics.height, dest, stride);
    return 1;
}

uint32_t font_glyphs_render(uint32_t font, uint32_t unused, uint32_t index,
                            uint32_t dest, const void *next, uint32_t stride)
{
    int drawn = font_glyph_render((const void *)(uintptr_t)font, index,
                                  (uint8_t *)(uintptr_t)dest, stride);
    return drawn >= 0 ? (uint32_t)drawn
                      : rv_hook_next(next, font, unused, index, dest, stride, 0);
}
