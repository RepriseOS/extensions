/* SPDX-License-Identifier: GPL-3.0-only */

/* font_glyphs.c on the host: the Hebrew outlines at Apple's font sizes, drawn
 * by a stand-in for FreeType's smooth rasterizer that marks each point. */

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "font_glyphs.c"
#include "outlines.c"

enum { FIRST = 0x0590, STRIDE = 80 };

static uint8_t asset[1 << 16];
static uint32_t asset_bytes;

void *(rv_asset_load)(rv_extension_handle self, const char *name, uint32_t *bytes)
{
    (void)self;
    (void)name;
    uint8_t *copy = malloc(asset_bytes);
    memcpy(copy, asset, asset_bytes);
    *bytes = asset_bytes;
    return copy;
}

void(rv_free)(rv_extension_handle self, void *block)
{
    (void)self;
    free(block);
}

uint32_t rv_hook_next(const void *next, uint32_t a, uint32_t b, uint32_t c, uint32_t d,
                      uint32_t e, uint32_t f)
{
    (void)next, (void)a, (void)b, (void)c, (void)d, (void)e, (void)f;
    return 0;
}

static int raster_calls;

/* Checks what gray_raster_render reads and marks the pixel of each point. */
static int fake_raster_render(void *raster_object,
                              const struct ft_raster_params *params)
{
    assert(raster_object == (void *)&raster_calls);
    assert(params->flags == RASTER_FLAG_AA && !params->user);
    const struct ft_outline *o = params->source;
    const struct ft_bitmap *b = params->target;
    assert(o->n_contours > 0 && o->contours[o->n_contours - 1] + 1 == o->n_points);
    for (int i = 0; i < o->n_points; ++i) {
        int32_t x = o->points[i].x, y = o->points[i].y;
        assert(x >= 0 && x <= b->width * 64 && y >= 0 && y <= b->rows * 64);
        int col = x >> 6 < b->width ? x >> 6 : b->width - 1;
        int row = b->rows - 1 - (y >> 6 < b->rows ? y >> 6 : b->rows - 1);
        b->buffer[row * b->pitch + col] = 255;
    }
    raster_calls++;
    return 0;
}

/* The renderer's raster and its render sit 4 bytes apart, too close for host
 * pointers, so the test sets find_raster's result itself. */
void *FontScaler_Engine;

void *FT_Get_Module(void *library, const char *name)
{
    (void)library;
    (void)name;
    return NULL;
}

static struct {
    uint8_t padding[FT_Size_x_ppem];
    uint16_t ppem[2];
} size;

static uint8_t font[ScalableFont_vres + 4];

static void put32(unsigned offset, uint32_t value)
{
    memcpy(font + offset, &value, 4);
}

/* A Helvetica font of `tenths` of a point at 163 dpi, as Apple opens it. */
static void set_font(unsigned tenths, int16_t ascent, int16_t descent, int bold)
{
    memset(font, 0, sizeof font);
    memcpy(font + Font_ascent, &ascent, 2);
    memcpy(font + Font_descent, &descent, 2);
    font[Font_style] = bold ? FONT_STYLE_BOLD : 0;
    void *size_pointer = &size;
    memcpy(font + ScalableFont_size, &size_pointer, sizeof size_pointer);
    uint32_t char_size = (tenths << 6) / 10;
    put32(ScalableFont_char_width, char_size);
    put32(ScalableFont_char_height, char_size);
    put32(ScalableFont_hres, 163);
    put32(ScalableFont_vres, 163);
    size.ppem[0] = size.ppem[1] = (uint16_t)(((char_size * 163 + 36) / 72 + 32) >> 6);
}

static int in_repertoire(uint32_t cp)
{
    return (cp >= 0x0591 && cp <= 0x05c7) || (cp >= 0x05d0 && cp <= 0x05ea) ||
           (cp >= 0x05f0 && cp <= 0x05f4);
}

/* The metrics hook's work, without its 32-bit addresses. */
static struct metrics metrics_of(uint32_t index)
{
    struct outline outline;
    struct box box;
    struct metrics m;
    assert(load(font, index, &outline, &box));
    fill_metrics(font, &outline, &box, &m);
    return m;
}

static void check_size(unsigned tenths, int16_t ascent, int16_t descent, int bold)
{
    set_font(tenths, ascent, descent, bold);
    for (uint32_t cp = scripts[0].first; cp <= scripts[0].last; ++cp) {
        uint32_t index = font_glyph_index(font, cp);
        assert(!index == !in_repertoire(cp));
        if (!index)
            continue;
        assert(index == 0x6000 + cp - FIRST);
        struct metrics m = metrics_of(index);
        assert(m.width && m.height && m.width < STRIDE);
        if ((int)m.height <= ascent + descent)
            assert(m.top <= ascent && (int)m.height - m.top <= descent);
        if (cp >= 0x05d0 && cp <= 0x05ea)
            assert(m.advance > 0);

        uint8_t pixels[STRIDE * STRIDE];
        memset(pixels, 0x55, sizeof pixels);
        int drawn = font_glyph_render(font, index, pixels, STRIDE);
        if ((int)m.height > ascent + descent + 1) {
            assert(drawn == 0);
            continue;
        }
        assert(drawn == 1);
        unsigned ink = 0;
        for (unsigned row = 0; row < m.height; ++row) {
            for (unsigned col = 0; col < m.width; ++col) {
                uint8_t pixel = pixels[row * STRIDE + col];
                assert(pixel == 0 || pixel == 255);
                ink += pixel;
            }
            assert(pixels[row * STRIDE + m.width] == 0x55);
        }
        assert(ink && pixels[m.height * STRIDE] == 0x55);
    }
}

int main(int argc, char **argv)
{
    assert(argc == 2);
    FILE *file = fopen(argv[1], "rb");
    assert(file);
    asset_bytes = (uint32_t)fread(asset, 1, sizeof asset, file);
    fclose(file);

    /* Before the outlines load, Hebrew has no index. */
    set_font(58, 11, 3, 0);
    assert(!font_glyph_index(font, 0x05d0));
    assert(outlines_load(NULL, 0));
    raster = &raster_calls;
    raster_render = fake_raster_render;

    /* Apple's Helvetica sizes, from 3.9 to 21.3 points. */
    const unsigned sizes[] = {39, 58, 77, 94, 130, 151, 213};
    for (unsigned i = 0; i < sizeof sizes / sizeof *sizes; ++i) {
        int16_t px = (int16_t)(sizes[i] * 163 / 720);
        check_size(sizes[i], (int16_t)(px * 3 / 4 + 1), (int16_t)(px / 4 + 1), 0);
        check_size(sizes[i], (int16_t)(px * 3 / 4 + 1), (int16_t)(px / 4 + 1), 1);
    }
    assert(raster_calls);

    /* Bold is wider by its strength, 1.2 pixels here, plus the rounding of
     * both edges. Its advance grows by the strength. */
    uint32_t alef = font_glyph_index(font, 0x05d0);
    set_font(130, 23, 7, 0);
    struct metrics regular = metrics_of(alef);
    set_font(130, 23, 7, 1);
    struct metrics bold = metrics_of(alef);
    assert(bold.width >= regular.width && bold.width <= regular.width + 3);
    assert(bold.advance >= regular.advance && bold.advance <= regular.advance + 1);

    for (int weight = 0; weight <= 1; ++weight) {
        set_font(130, 23, 7, weight);
        struct metrics sheva = metrics_of(font_glyph_index(font, 0x05b0));
        assert(!sheva.advance && sheva.left < 0);
    }

    /* A mark above the line box moves down into it. */
    set_font(58, 9, 3, 0);
    struct metrics mark = metrics_of(font_glyph_index(font, 0x05a1));
    assert(mark.top <= 9);

    /* A stride narrower than the glyph, a closed font and an index outside
     * the scripts draw nothing of Scripts'. */
    uint8_t pixels[STRIDE * STRIDE];
    set_font(58, 11, 3, 0);
    assert(font_glyph_render(font, alef, pixels, 1) == 0);
    put32(ScalableFont_file_slot, (uint32_t)-1);
    assert(font_glyph_render(font, alef, pixels, STRIDE) == 0);
    assert(font_glyph_render(font, 0x5fff, pixels, STRIDE) == -1);
    assert(!font_glyph_index(font, 'A'));
    return 0;
}
