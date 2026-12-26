/* SPDX-License-Identifier: GPL-3.0-only */

/* Apple's bitmap loops call two to four functions per pixel, and a software
 * divide for a partly transparent one. These loops give the same pixels on a
 * 32-bit destination for a 32-bit bitmap, a bitmap with a 32-bit palette and
 * 8 or 16-bit indices, and text with 4 or 8 bits of coverage per pixel.
 * Other formats, and pixels over a partly transparent destination, go to
 * Apple's code. Built as ARM (main_ARM_SOURCES). */

#include <stddef.h>

#include "bitmap_blits.h"
#include "osos-2.0.5.h"

_Static_assert(offsetof(struct blit, source_top) == BlitState_source_top, "blit");
_Static_assert(offsetof(struct blit, source) == BlitState_source_surface, "blit");
_Static_assert(offsetof(struct blit, source_stride) == BlitState_source_stride, "blit");
_Static_assert(offsetof(struct blit, mode) == BlitState_mode, "blit");
_Static_assert(offsetof(struct blit, top) == BlitState_destination_top, "blit");
_Static_assert(offsetof(struct blit, destination) == BlitState_destination_surface,
               "blit");
_Static_assert(offsetof(struct blit, stride) == BlitState_destination_stride, "blit");
_Static_assert(offsetof(struct surface, format) == Surface_format, "surface");

/* A pixel word is alpha, red, green, blue from the top byte down. Apple's
 * per-pixel functions take the bytes red, green, blue, alpha. */
static void unpack(uint8_t *rgba, uint32_t pixel)
{
    rgba[0] = (uint8_t)(pixel >> 16);
    rgba[1] = (uint8_t)(pixel >> 8);
    rgba[2] = (uint8_t)pixel;
    rgba[3] = (uint8_t)(pixel >> 24);
}

static uint32_t pack(const uint8_t *rgba)
{
    return (uint32_t)rgba[3] << 24 | (uint32_t)rgba[0] << 16 | (uint32_t)rgba[1] << 8 |
           rgba[2];
}

/* Pixel_BlendOver over an opaque destination, for the two channels in
 * 0x00ff00ff. Per channel Apple computes ((s - (t >> 8)) * (a + 1) + t) >> 8
 * with t = 255 * d + 1. t >> 8 is d - 1 for d above 1, else d, so the sum is
 * s * (a + 1) + d * (254 - a) + (d > 1) * (a + 1) + 1, which stays below
 * 0x10000. */
static inline uint32_t over(uint32_t source, uint32_t destination, uint32_t scale)
{
    uint32_t above_one = (destination + 0x00fe00fe) >> 8 & 0x00010001;
    return ((source + above_one) * scale + destination * (255 - scale) + 0x00010001) >>
               8 &
           0x00ff00ff;
}

static __attribute__((noinline)) uint32_t blend_partial(uint32_t source,
                                                        uint32_t destination)
{
    uint8_t out[4], under[4], top[4];
    unpack(under, destination);
    unpack(top, source);
    Pixel_BlendOver(out, under, top);
    return pack(out);
}

static __attribute__((noinline)) uint32_t blend_over(uint32_t source,
                                                     uint32_t destination)
{
    uint32_t opacity = destination >> 24;
    if (opacity != 0xff)
        return opacity ? blend_partial(source, destination) : source;
    uint32_t scale = (source >> 24) + 1;
    return 0xff000000 | over(source & 0x00ff00ff, destination & 0x00ff00ff, scale) |
           (over(source >> 8 & 0xff, destination >> 8 & 0xff, scale) & 0xff) << 8;
}

/* Pixel_Mix over an opaque destination, for the two channels in 0x00ff00ff.
 * Per channel Apple adds 1 to a value above 127, takes
 * (d * (256 - a) + s * a) >> 8 and subtracts 1 from a result above 127. With
 * both values on the same side of 127 the two steps cancel out, so only the
 * channels in apart need them. Every sum stays below 0x10000. */
static inline __attribute__((always_inline)) uint32_t mix(uint32_t source,
                                                          uint32_t destination,
                                                          uint32_t alpha)
{
    uint32_t rest = 256 - alpha;
    uint32_t sum = destination * rest + source * alpha;
    uint32_t apart = (source ^ destination) & 0x00800080;
    if (!apart)
        return sum >> 8 & 0x00ff00ff;
    sum += ((destination & apart) >> 7) * rest + ((source & apart) >> 7) * alpha;
    sum = sum >> 8 & 0x00ff00ff;
    return sum - ((sum & apart) >> 7);
}

static __attribute__((noinline)) uint32_t mix_partial(uint32_t source,
                                                      uint32_t destination)
{
    uint8_t out[4], under[4], top[4];
    unpack(under, destination);
    unpack(top, source);
    Pixel_Mix(out, under, top, 0xff);
    return pack(out);
}

static __attribute__((noinline)) uint32_t mix_over(uint32_t source,
                                                   uint32_t destination)
{
    uint32_t opacity = destination >> 24;
    if (opacity != 0xff)
        return opacity ? mix_partial(source, destination) : source;
    uint32_t alpha = (source >> 24) + (source >> 31);
    return 0xff000000 | mix(source & 0x00ff00ff, destination & 0x00ff00ff, alpha) |
           mix(source >> 8 & 0xff, destination >> 8 & 0xff, alpha) << 8;
}

int blit_blend(const struct blit *blit)
{
    const struct surface *source = blit->source, *destination = blit->destination;
    if (source->depth != 32 || destination->depth != 32 ||
        (source->format | destination->format) & BMapFormat_ByteSwapped)
        return 0;
    const uint32_t *from =
        (const uint32_t *)((const uint8_t *)source->pixels +
                           blit->source_stride * (uint32_t)blit->source_top) +
        blit->source_left;
    uint32_t *to = (uint32_t *)((uint8_t *)destination->pixels +
                                blit->stride * (uint32_t)blit->top) +
                   blit->left;
    int32_t width = blit->right - blit->left;
    uint32_t gap = blit->stride - (uint32_t)width * sizeof *to;
    uint32_t source_gap = blit->source_stride - (uint32_t)width * sizeof *from;
    for (int32_t rows = blit->bottom - blit->top; rows > 0; rows--) {
        for (uint32_t *end = to + width; to < end; to++) {
            uint32_t pixel = *from++;
            if (pixel >> 24 == 0)
                continue;
            *to = pixel >= 0xff000000 ? pixel : blend_over(pixel, *to);
        }
        from = (const uint32_t *)((const uint8_t *)from + source_gap);
        to = (uint32_t *)((uint8_t *)to + gap);
    }
    return 1;
}

/* The first destination pixel of a blit. */
static inline uint32_t *first_pixel(const struct blit *blit)
{
    return (uint32_t *)((uint8_t *)blit->destination->pixels +
                        blit->stride * (uint32_t)blit->top) +
           blit->left;
}

/* Whether every color is opaque. Reads the whole palette, so only for a bitmap
 * with several pixels to a color. */
static int is_opaque(const uint32_t *palette, int32_t pixels)
{
    uint32_t colors = palette[-1], all = 0xff000000;
    if (colors > (uint32_t)pixels / 4)
        return 0;
    for (const uint32_t *end = palette + colors; palette < end; palette++)
        all &= *palette;
    return all == 0xff000000;
}

/* index_bytes is a constant at each call, so each size gets its own loop. */
static inline __attribute__((always_inline)) int draw_indexed(const struct blit *blit,
                                                              uint32_t index_bytes)
{
    const uint32_t *palette = (const uint32_t *)blit->source->pixels + 1;
    const uint8_t *from = (const uint8_t *)(palette + palette[-1]) +
                          blit->source_stride * (uint32_t)blit->source_top +
                          (uint32_t)blit->source_left * index_bytes;
    uint32_t *to = first_pixel(blit);
    int32_t width = blit->right - blit->left;
    uint32_t gap = blit->stride - (uint32_t)width * sizeof *to;
    uint32_t source_gap = blit->source_stride - (uint32_t)width * index_bytes;
    int32_t rows = blit->bottom - blit->top;
    int opaque = is_opaque(palette, rows * width);
#define COLOR(n)                                                                       \
    palette[index_bytes == 1 ? from[n] : ((const uint16_t *)(const void *)from)[n]]
    for (; rows > 0; rows--) {
        uint32_t *end = to + width;
        for (; opaque && end - to >= 4; to += 4, from += 4 * index_bytes) {
            uint32_t a = COLOR(0), b = COLOR(1), c = COLOR(2), d = COLOR(3);
            to[0] = a, to[1] = b, to[2] = c, to[3] = d;
        }
        for (; to < end; to++) {
            uint32_t pixel = COLOR(0);
            from += index_bytes;
            if (pixel >> 24 == 0)
                continue;
            *to = pixel >= 0xff000000 ? pixel : mix_over(pixel, *to);
        }
        from += source_gap;
        to = (uint32_t *)((uint8_t *)to + gap);
    }
#undef COLOR
    return 1;
}

/* The source is coverage, one byte or one half byte (high half first) a pixel,
 * drawn in one colour. Full coverage stores the colour as it is for half bytes
 * and opaque for bytes. Faded text loses coverage in the five columns before the
 * right edge of fade_rect and in the column at the edge. */
static int draw_text4(const struct blit *blit)
{
    const uint8_t *row = (const uint8_t *)blit->source->pixels +
                         blit->source_stride * (uint32_t)blit->source_top;
    uint32_t *to = first_pixel(blit);
    int32_t width = blit->right - blit->left;
    uint32_t rgb = blit->color & 0xffffff;
    for (int32_t rows = blit->bottom - blit->top; rows > 0; rows--) {
        for (int32_t x = 0; x < width; x++) {
            int32_t column = blit->source_left + x;
            uint32_t coverage = row[column >> 1] >> (column & 1 ? 0 : 4) & 15;
            if (coverage)
                to[x] = coverage == 15 ? blit->color
                                       : mix_over(coverage * 0x11000000 | rgb, to[x]);
        }
        row += blit->source_stride;
        to = (uint32_t *)((uint8_t *)to + blit->stride);
    }
    return 1;
}

static int draw_text8(const struct blit *blit, const int32_t *fade_rect)
{
    const uint8_t *row = (const uint8_t *)blit->source->pixels +
                         blit->source_stride * (uint32_t)blit->source_top +
                         blit->source_left;
    uint32_t *to = first_pixel(blit);
    int32_t width = blit->right - blit->left;
    uint32_t rgb = blit->color & 0xffffff;
    for (int32_t rows = blit->bottom - blit->top; rows > 0; rows--) {
        for (int32_t x = 0; x < width; x++) {
            uint32_t coverage = row[x];
            if (coverage == 0)
                continue;
            if (fade_rect) {
                uint32_t left = (uint32_t)(fade_rect[3] - (blit->left + x));
                if (left < 6)
                    coverage = coverage * TextFade_Weights[left] >> 8;
                if (coverage == 0)
                    continue;
            }
            to[x] = coverage == 255 ? 0xff000000 | rgb
                                    : mix_over(coverage << 24 | rgb, to[x]);
        }
        row += blit->source_stride;
        to = (uint32_t *)((uint8_t *)to + blit->stride);
    }
    return 1;
}

int blit_convert(const struct blit *blit, const int32_t *fade_rect)
{
    const struct surface *source = blit->source, *destination = blit->destination;
    if (destination->depth != 32 || destination->format != BMapFormat_BGRA8888)
        return 0;
    if (source->depth == 16)
        return source->format == BMapFormat_Indexed16 && draw_indexed(blit, 2);
    if (source->depth == 8 && source->format == BMapFormat_Indexed8)
        return draw_indexed(blit, 1);
    if (source->depth == 8 && blit->mode == GraphicsDrawMode_Text)
        return draw_text8(blit, NULL);
    if (source->depth == 8 && blit->mode == GraphicsDrawMode_FadedText)
        return draw_text8(blit, fade_rect);
    if (source->depth == 4 && blit->mode == GraphicsDrawMode_Text)
        return draw_text4(blit);
    return 0;
}
