/* SPDX-License-Identifier: GPL-3.0-only */

/* The scaled rasterizer and metrics of font_glyphs.c on the host, with the
 * Hebrew glyphs read from the generated include files. */

#include <assert.h>
#include <stddef.h>
#include <string.h>

#include "font_glyphs.c"
#include "glyphs/hebr.inc"
#include "glyphs/hebr-bold.inc"

static const struct glyph dot = {0x0590, 0, 0, 3, 3, 3, 0};

enum { GLYPH_COUNT = sizeof(glyphs) / sizeof(*glyphs), FIRST = 0x0590, SPAN = 0x70 };

const struct glyph *glyph_pack_lookup(int script, uint32_t codepoint, int bold)
{
    assert(script == 0);
    if (codepoint == dot.codepoint && !bold)
        return &dot;
    const struct glyph *atlas = bold ? bold_glyphs : glyphs;
    for (unsigned i = 0; i < GLYPH_COUNT; ++i)
        if (atlas[i].codepoint == codepoint)
            return &atlas[i];
    return NULL;
}

int glyph_pack_unpack(int script, const struct glyph *glyph, int bold, uint8_t *out,
                      unsigned capacity)
{
    unsigned count = (unsigned)glyph->width * glyph->height;
    if (count > capacity)
        return 0;
    if (glyph == &dot) {
        static const uint8_t pixels[9] = {0, 0, 0, 0, 15, 0, 0, 0, 0};
        memcpy(out, pixels, sizeof(pixels));
        return 1;
    }
    memcpy(out, (bold ? bold_glyph_pixels : glyph_pixels) + glyph->pixels, count);
    return 1;
}

uint32_t rv_hook_next(const void *next, uint32_t a, uint32_t b, uint32_t c, uint32_t d,
                      uint32_t e, uint32_t f)
{
    return 0;
}

struct fake_size {
    uint8_t padding[FT_Size_x_ppem];
    uint16_t ppem[2];
};

static uint8_t font[ScalableFont_size + sizeof(void *)];

static void set_font(struct fake_size *size, int16_t ascent, int16_t descent, int bold)
{
    memset(font, 0, sizeof font);
    memcpy(font + Font_ascent, &ascent, 2);
    memcpy(font + Font_descent, &descent, 2);
    font[Font_style] = bold ? FONT_STYLE_BOLD : 0;
    memcpy(font + ScalableFont_size, &size, sizeof size);
}

static uint32_t render(uint32_t index, uint8_t *out, unsigned stride)
{
    return font_glyph_render(font, index, out, stride) == 1;
}

static void check_atlas(unsigned ppem, int ascent, int descent, int bold)
{
    enum { STRIDE = 33 };

    for (unsigned i = 0; i < GLYPH_COUNT; ++i) {
        const struct glyph *glyph = bold ? &bold_glyphs[i] : &glyphs[i];
        struct metrics metrics;
        assert(calculate_metrics(font, glyph, &metrics));
        assert(metrics.width == (glyph->width * ppem + 9) / 18);
        assert(metrics.height == (glyph->height * ppem + 9) / 18);
        assert(metrics.advance == (int)(glyph->advance * ppem + 9) / 18);
        int nominal_top = (-(glyph->top * (int)ppem) + (glyph->top > 0 ? -9 : 9)) / 18;
        assert(metrics.top <= ascent && (int)metrics.height - metrics.top <= descent);
        if (nominal_top <= ascent && (int)metrics.height - nominal_top <= descent)
            assert(metrics.top == nominal_top);
        else
            assert(metrics.top == ascent ||
                   (int)metrics.height - metrics.top == descent);
        assert(metrics.width < STRIDE && metrics.height < STRIDE);

        uint8_t pixels[STRIDE * STRIDE];
        memset(pixels, 0x55, sizeof(pixels));
        uint32_t index = font_glyph_index(font, glyph->codepoint);
        assert(index == 0x6000 + (bold ? SPAN : 0) + glyph->codepoint - FIRST);
        assert(render(index, pixels, STRIDE));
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
    assert(scripts[0].first == FIRST && scripts[0].last - scripts[0].first + 1 == SPAN);

    struct fake_size size = {.ppem = {13, 13}};
    set_font(&size, 11, 4, 0);
    uint32_t index = font_glyph_index(font, dot.codepoint);
    assert(index == 0x6000);
    uint8_t output[9] = {0, 0, 0x55, 0, 0, 0x55, 0x55, 0x55, 0x55};
    assert(render(index, output, 3));
    assert(output[0] == 28 && output[1] == 28 && output[3] == 28 && output[4] == 28);
    assert(output[2] == 0x55 && output[5] == 0x55 && output[6] == 0x55);
    assert(!render(index, output, 1));

    size.ppem[0] = size.ppem[1] = 18;
    assert(render(index, output, 3));
    for (unsigned i = 0; i < sizeof(output); ++i)
        assert(output[i] == (i == 4 ? 255 : 0));

    /* A closed font has no metrics. */
    int32_t closed = -1;
    memcpy(font + ScalableFont_file_slot, &closed, 4);
    assert(!render(index, output, 3));
    /* An index outside the packs goes to Apple's method. */
    assert(font_glyph_render(font, 0x5fff, output, 3) == -1);
    assert(!font_glyph_index(font, 'A'));

    const struct {
        unsigned ppem;
        int16_t ascent, descent;
    } sizes[] = {
        {13, 11, 4}, {16, 13, 4}, {17, 14, 4}, {18, 15, 4}, {20, 16, 5},
    };

    for (unsigned i = 0; i < sizeof(sizes) / sizeof(sizes[0]); ++i) {
        size.ppem[0] = size.ppem[1] = sizes[i].ppem;
        set_font(&size, sizes[i].ascent, sizes[i].descent, 0);
        check_atlas(sizes[i].ppem, sizes[i].ascent, sizes[i].descent, 0);
        set_font(&size, sizes[i].ascent, sizes[i].descent, 1);
        check_atlas(sizes[i].ppem, sizes[i].ascent, sizes[i].descent, 1);
    }
    return 0;
}
