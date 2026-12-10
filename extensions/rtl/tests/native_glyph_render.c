/* SPDX-License-Identifier: GPL-3.0-only */

#include "metadata_draw.h"
#include <assert.h>
#include <stddef.h>
#include <string.h>

/* Run the real rasterizer on the host, where ARM interworking is unnecessary. */
#undef RV_ARM
#define RV_ARM
#include "native_glyphs.c"
#include "hebrew_glyphs.inc"
#include "hebrew_bold_glyphs.inc"

static const struct glyph dot = {0x0590, 0, 0, 3, 3, 3, 0};
enum { GLYPH_COUNT = sizeof(glyphs) / sizeof(*glyphs) };

const struct glyph *hebrew_glyph_lookup(uint32_t codepoint, int bold)
{
    if (codepoint == dot.codepoint && !bold)
        return &dot;
    const struct glyph *atlas = bold ? bold_glyphs : glyphs;
    for (unsigned i = 0; i < GLYPH_COUNT; ++i)
        if (atlas[i].codepoint == codepoint)
            return &atlas[i];
    return NULL;
}

int hebrew_glyph_unpack(const struct glyph *glyph, int bold, uint8_t *out, unsigned capacity)
{
    unsigned count = (unsigned)glyph->width * glyph->height;
    if (count > capacity) return 0;
    if (glyph == &dot) {
        static const uint8_t pixels[9] = {0, 0, 0, 0, 15, 0, 0, 0, 0};
        memcpy(out, pixels, sizeof(pixels));
        return 1;
    }
    const uint8_t *source = (bold ? bold_glyph_pixels : glyph_pixels) + glyph->pixels;
    memcpy(out, source, count);
    return 1;
}

uint32_t rv_hook_next(const void *next, uint32_t a, uint32_t b, uint32_t c, uint32_t d,
                      uint32_t e, uint32_t f)
{
    return 0;
}

int ScalableFont_RenderGlyph(void *font, uint32_t flags, uint32_t index,
                             uint8_t *destination, unsigned stride)
{
    return 0;
}

static void check_atlas(const void *font, unsigned ppem, int ascent, int descent, int bold)
{
    enum { STRIDE = 33 };
    for (unsigned i = 0; i < GLYPH_COUNT; ++i) {
        const struct glyph *glyph = bold ? &bold_glyphs[i] : &glyphs[i];
        struct native_metrics metrics;
        assert(calculate_metrics(font, glyph, &metrics));
        assert(metrics.width == (glyph->width * ppem + 9) / 18);
        assert(metrics.height == (glyph->height * ppem + 9) / 18);
        assert(metrics.advance == (int)(glyph->advance * ppem + 9) / 18);
        int nominal_top = (-(glyph->top * (int)ppem) + (glyph->top > 0 ? -9 : 9)) / 18;
        assert(metrics.top <= ascent && (int)metrics.height - metrics.top <= descent);
        if (nominal_top <= ascent && (int)metrics.height - nominal_top <= descent)
            assert(metrics.top == nominal_top);
        else
            assert(metrics.top == ascent || (int)metrics.height - metrics.top == descent);
        assert(metrics.width < STRIDE && metrics.height < STRIDE);

        uint8_t pixels[STRIDE * STRIDE];
        memset(pixels, 0x55, sizeof(pixels));
        uint32_t index = rtl_atlas_index(font, glyph->codepoint);
        assert(index == (bold ? ATLAS_BOLD_INDEX : ATLAS_INDEX) + glyph->codepoint - HEBREW_FIRST);
        assert(native_glyph_render((void *)font, 0, index, pixels, STRIDE));
        unsigned ink = 0;
        for (unsigned row = 0; row < metrics.height; ++row) {
            for (unsigned col = 0; col < metrics.width; ++col)
                ink += pixels[row * STRIDE + col];
            assert(pixels[row * STRIDE + metrics.width] == 0x55);
        }
        assert(ink && pixels[metrics.height * STRIDE] == 0x55);
    }
}

int main(void)
{
    assert(sizeof(bold_glyphs) / sizeof(*bold_glyphs) == GLYPH_COUNT);
    for (unsigned i = 0; i < GLYPH_COUNT; ++i)
        assert(glyphs[i].codepoint == bold_glyphs[i].codepoint);

    uint32_t face[FREETYPE_FACE_STYLE_FLAGS / 4 + 1] = {0};
    struct fake_size {
        const uint32_t *face;
        uint8_t reserved[FREETYPE_SIZE_PPEM - sizeof(void *)];
        uint16_t ppem[2];
    } size = {.face = face, .ppem = {13, 13}};
    struct fake_font {
        uint8_t padding[FONT_ASCENT];
        int16_t ascent, descent;
        uint8_t remaining[SCALABLE_FONT_SLOT - FONT_DESCENT - sizeof(int16_t)];
        uint32_t slot;
        const struct fake_size *size;
    } font = {.size = &size};
    assert(offsetof(struct fake_size, ppem) == FREETYPE_SIZE_PPEM);
    assert(offsetof(struct fake_font, size) == SCALABLE_FONT_SIZE);
    uint32_t index = rtl_atlas_index(&font, dot.codepoint);
    uint8_t output[9] = {0, 0, 0x55, 0, 0, 0x55, 0x55, 0x55, 0x55};
    assert(native_glyph_render(&font, 0, index, output, 3));
    assert(output[0] == 28 && output[1] == 28 && output[3] == 28 && output[4] == 28);
    assert(output[2] == 0x55 && output[5] == 0x55 && output[6] == 0x55);
    assert(!native_glyph_render(&font, 0, index, output, 1));

    size.ppem[0] = size.ppem[1] = 18;
    assert(native_glyph_render(&font, 0, index, output, 3));
    for (unsigned i = 0; i < sizeof(output); ++i)
        assert(output[i] == (i == 4 ? 255 : 0));

    const struct { unsigned ppem; int16_t ascent, descent; } sizes[] = {
        {13, 11, 4}, {16, 13, 4}, {17, 14, 4}, {18, 15, 4}, {20, 16, 5},
    };
    for (unsigned i = 0; i < sizeof(sizes) / sizeof(sizes[0]); ++i) {
        size.ppem[0] = size.ppem[1] = sizes[i].ppem;
        font.ascent = sizes[i].ascent;
        font.descent = sizes[i].descent;
        face[FREETYPE_FACE_STYLE_FLAGS / 4] = 0;
        check_atlas(&font, sizes[i].ppem, font.ascent, font.descent, 0);
        face[FREETYPE_FACE_STYLE_FLAGS / 4] = FREETYPE_STYLE_FLAG_BOLD;
        check_atlas(&font, sizes[i].ppem, font.ascent, font.descent, 1);
    }
}
