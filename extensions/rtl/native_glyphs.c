/* SPDX-License-Identifier: GPL-3.0-only */

#include "metadata_draw.h"
#include "native_glyphs.h"

/* Apple 2.0.5 uses 16-bit indices. All four stock scalable faces end below
 * 0x4300, leaving separate index ranges for the Hebrew regular and bold atlases. */
enum {
    ATLAS_INDEX = 0x6000,
    ATLAS_BOLD_INDEX = 0x6100,
    ATLAS_PPEM = 18,
    MAX_PPEM = 64,
    FONT_ASCENT = 0x52,
    FONT_DESCENT = 0x54,
    SCALABLE_FONT_SLOT = 0x64,
    SCALABLE_FONT_SIZE = 0x68,
    FREETYPE_SIZE_PPEM = 0x0c,
    FREETYPE_FACE_STYLE_FLAGS = 0x0c,
    FREETYPE_STYLE_FLAG_BOLD = 2,
};

struct native_metrics {
    uint32_t reserved, width, height;
    int16_t advance, left, reserved_short, top;
};

extern int ScalableFont_RenderGlyph(void *font, uint32_t flags, uint32_t index,
                                    uint8_t *destination, unsigned stride);

static const struct glyph *atlas_glyph(uint32_t index, int bold)
{
    uint32_t offset = index - (bold ? ATLAS_BOLD_INDEX : ATLAS_INDEX);
    if (offset > HEBREW_LAST - HEBREW_FIRST)
        return NULL;
    return hebrew_glyph_lookup(offset + HEBREW_FIRST, bold);
}

static const uint8_t *font_size(const void *font)
{
    return *(const uint8_t *const *)((const uint8_t *)font + SCALABLE_FONT_SIZE);
}

/* The first word of FT_Size is its FT_Face. The native face carries the
 * weight even when a bold and a regular text view share the same ppem. */
static int face_is_bold(const void *font)
{
    const uint8_t *size = font_size(font);
    const uint8_t *face = size ? *(const uint8_t *const *)size : NULL;
    return face && (*(const uint32_t *)(face + FREETYPE_FACE_STYLE_FLAGS) &
                    FREETYPE_STYLE_FLAG_BOLD);
}

static int scaled(int value, unsigned ppem)
{
    unsigned magnitude = value < 0 ? -value : value;
    int pixels = (magnitude * ppem + ATLAS_PPEM / 2) / ATLAS_PPEM;
    return value < 0 ? -pixels : pixels;
}

static unsigned extent(unsigned value, unsigned ppem)
{
    unsigned pixels = scaled(value, ppem);
    return value && !pixels ? 1 : pixels;
}

static int calculate_metrics(const void *font, const struct glyph *glyph,
                             struct native_metrics *out)
{
    const uint8_t *bytes = font;
    if (*(const uint32_t *)(bytes + SCALABLE_FONT_SLOT) == UINT32_MAX)
        return 0;
    const uint8_t *size = font_size(font);
    if (!size)
        return 0;
    const uint16_t *ppem = (const uint16_t *)(size + FREETYPE_SIZE_PPEM);
    if (!ppem[0] || !ppem[1] || ppem[0] > MAX_PPEM || ppem[1] > MAX_PPEM)
        return 0;
    int left = scaled(glyph->left, ppem[0]);
    unsigned width = extent(glyph->width, ppem[0]);
    if (!glyph->advance)
        left -= (int)width;

    int height = extent(glyph->height, ppem[1]);
    int top = -scaled(glyph->top, ppem[1]);
    int ascent = *(const int16_t *)(bytes + FONT_ASCENT);
    int descent = *(const int16_t *)(bytes + FONT_DESCENT);
    /* Static labels and marquee caches both use the stock face's line box.
     * Move outlying marks into that box while preserving their bitmap size. */
    if (ascent > 0 && descent >= 0 && height <= ascent + descent) {
        if (top > ascent)
            top = ascent;
        if (height - top > descent)
            top = height - descent;
    }
    *out = (struct native_metrics){
        .width = width, .height = height,
        .advance = extent(glyph->advance, ppem[0]), .left = left,
        .top = top,
    };
    return 1;
}

static uint32_t fallback_index(const void *font, uint32_t codepoint)
{
    if (!hebrew_glyph_lookup(codepoint, 0))
        return 0;
    uint32_t offset = codepoint - HEBREW_FIRST;
    if (face_is_bold(font) && hebrew_glyph_lookup(codepoint, 1))
        return ATLAS_BOLD_INDEX + offset;
    return ATLAS_INDEX + offset;
}

uint32_t native_glyph_index(uint32_t font, uint32_t codepoint, const void *next)
{
    uint32_t original = rv_hook_next(next, font, codepoint, 0, 0, 0, 0);
    return original ? original : fallback_index((const void *)(uintptr_t)font, codepoint);
}

uint32_t native_glyph_metrics(uint32_t font, uint32_t index, uint32_t output,
                              const void *next)
{
    const struct glyph *glyph = atlas_glyph(index, index >= ATLAS_BOLD_INDEX);
    if (!glyph)
        return rv_hook_next(next, font, index, output, 0, 0, 0);
    return calculate_metrics((const void *)(uintptr_t)font, glyph,
                             (struct native_metrics *)(uintptr_t)output);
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
                    coverage += source[row * glyph->width + column] * weight_x * weight_y;
                }
            }
            destination[x] = (coverage * 17 + area / 2) / area;
        }
        destination += stride;
    }
}

/* This vtable method has a fifth argument (stride). The named word binding
 * preserves the complete native calling convention, including that argument. */
RV_ARM int native_glyph_render(void *font, uint32_t flags, uint32_t index,
                               uint8_t *destination, unsigned stride)
{
    int bold = index >= ATLAS_BOLD_INDEX;
    const struct glyph *glyph = atlas_glyph(index, bold);
    if (!glyph)
        return ScalableFont_RenderGlyph(font, flags, index, destination, stride);

    struct native_metrics metrics;
    if (!calculate_metrics(font, glyph, &metrics) || stride < metrics.width)
        return 0;
    if (!metrics.width || !metrics.height)
        return 1;
    uint8_t source[HEBREW_MAX_PIXELS];
    if (!hebrew_glyph_unpack(glyph, bold, source, sizeof(source)))
        return 0;
    render_scaled(glyph, source, metrics.width, metrics.height, destination, stride);
    return 1;
}
