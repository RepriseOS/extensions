/* SPDX-License-Identifier: GPL-3.0-only */

#include "metadata_draw.h"

#include <stddef.h>
#include "rv_libc.h"

#define HEBREW_ASSET "hebrew-glyphs"
#define MAX_GLYPHS 87

_Static_assert(sizeof(struct glyph) == 10, "glyph asset layout changed");
_Static_assert(offsetof(struct glyph, pixels) == 8, "glyph asset alignment changed");

static uint8_t *asset_data;
static const struct glyph *glyphs;
static const struct glyph *bold_glyphs;
static const uint8_t *regular_pixels;
static const uint8_t *bold_pixels;
static unsigned glyph_count, bold_glyph_count;
static uint32_t regular_pixel_count, bold_pixel_count;

static uint16_t read_u16(const uint8_t *p)
{
    return (uint16_t)(p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t read_u32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static int decode_face(const uint8_t **cursor, uint32_t *remaining,
                       const struct glyph **face, unsigned *count,
                       const uint8_t **pixels, uint32_t *pixel_count)
{
    if (*remaining < 8)
        return 0;
    uint16_t n = read_u16(*cursor);
    uint32_t pixel_len = read_u32(*cursor + 4);
    uint32_t packed_len = pixel_len / 2u + pixel_len % 2u;
    *cursor += 8;
    *remaining -= 8;
    if (n != MAX_GLYPHS || (uint32_t)n * sizeof(struct glyph) > *remaining ||
        packed_len > *remaining - (uint32_t)n * sizeof(struct glyph) ||
        ((uintptr_t)*cursor % _Alignof(struct glyph)) != 0)
        return 0;
    const struct glyph *records = (const struct glyph *)*cursor;
    for (unsigned i = 0; i < n; ++i) {
        const struct glyph *g = &records[i];
        if ((uint32_t)g->pixels + (uint32_t)g->width * g->height > pixel_len ||
            (i && records[i - 1].codepoint >= g->codepoint))
            return 0;
    }
    *cursor += (uint32_t)n * sizeof(struct glyph);
    *pixels = *cursor;
    *pixel_count = pixel_len;
    *cursor += packed_len;
    *remaining -= (uint32_t)n * sizeof(struct glyph) + packed_len;
    *face = records;
    *count = n;
    return 1;
}

int metadata_load_hebrew(rv_extension_handle self)
{
    if (asset_data)
        return 1;
    uint32_t bytes = 0;
    uint8_t *data = rv_asset_load(self, HEBREW_ASSET, &bytes);
    if (!data)
        return 0;
    if (bytes < 4 || memcmp(data, "HGL2", 4)) {
        rv_free(self, data);
        return 0;
    }
    const uint8_t *cursor = data + 4;
    uint32_t remaining = bytes - 4;
    if (!decode_face(&cursor, &remaining, &glyphs, &glyph_count,
                     &regular_pixels, &regular_pixel_count))
        goto invalid;
    if (remaining && (uintptr_t)cursor % _Alignof(struct glyph)) {
        if (*cursor++ != 0)
            goto invalid;
        --remaining;
    }
    if (!decode_face(&cursor, &remaining, &bold_glyphs, &bold_glyph_count,
                     &bold_pixels, &bold_pixel_count) || remaining)
        goto invalid;
    asset_data = data;
    return 1;

invalid:
    glyphs = bold_glyphs = NULL;
    regular_pixels = bold_pixels = NULL;
    glyph_count = bold_glyph_count = 0;
    regular_pixel_count = bold_pixel_count = 0;
    rv_free(self, data);
    return 0;
}

const struct glyph *hebrew_glyph_lookup(uint32_t codepoint, int bold)
{
    if (!asset_data || codepoint < HEBREW_FIRST || codepoint > HEBREW_LAST)
        return NULL;
    const struct glyph *face = bold ? bold_glyphs : glyphs;
    unsigned low = 0, high = bold ? bold_glyph_count : glyph_count;
    while (low < high) {
        unsigned mid = low + (high - low) / 2;
        if (codepoint == face[mid].codepoint)
            return &face[mid];
        if (codepoint < face[mid].codepoint)
            high = mid;
        else
            low = mid + 1;
    }
    return NULL;
}

int hebrew_glyph_unpack(const struct glyph *glyph, int bold, uint8_t *out,
                        unsigned capacity)
{
    if (!asset_data || !glyph || !out)
        return 0;
    const struct glyph *face = bold ? bold_glyphs : glyphs;
    unsigned count = bold ? bold_glyph_count : glyph_count;
    uint32_t pixel_count = bold ? bold_pixel_count : regular_pixel_count;
    const uint8_t *packed = bold ? bold_pixels : regular_pixels;
    uintptr_t address = (uintptr_t)glyph;
    uintptr_t start = (uintptr_t)face;
    uintptr_t end = start + (uintptr_t)count * sizeof(*face);
    unsigned samples = (unsigned)glyph->width * glyph->height;
    if (address < start || address >= end || samples > capacity ||
        (uint32_t)glyph->pixels + samples > pixel_count)
        return 0;
    for (unsigned i = 0; i < samples; ++i) {
        unsigned at = (unsigned)glyph->pixels + i;
        uint8_t byte = packed[at >> 1];
        out[i] = (uint8_t)((byte >> ((at & 1) * 4)) & 0x0f);
    }
    return 1;
}
