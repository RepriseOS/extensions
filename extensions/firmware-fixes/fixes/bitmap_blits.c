/* SPDX-License-Identifier: GPL-3.0-only */

/* Apple's bitmap loops call two to four functions per pixel, and a software
 * divide for a partly transparent one. These loops give the same pixels for
 * the two common cases: a 32-bit bitmap blended over a 32-bit one, and a
 * bitmap with a 32-bit palette and 16-bit indices drawn onto a 32-bit one.
 * Other formats, and pixels over a partly transparent destination, go to
 * Apple's code. Built as ARM (main_ARM_SOURCES). */

#include <stddef.h>

#include "bitmap_blits.h"
#include "osos-2.0.5.h"

_Static_assert(offsetof(struct blit, source_top) == BlitState_source_top, "blit");
_Static_assert(offsetof(struct blit, source) == BlitState_source_surface, "blit");
_Static_assert(offsetof(struct blit, source_stride) == BlitState_source_stride, "blit");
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

static __attribute__((noinline)) uint32_t blend_over(uint32_t source,
                                                     uint32_t destination)
{
    uint32_t opacity = destination >> 24;
    if (opacity == 0)
        return source;
    if (opacity != 0xff) {
        uint8_t out[4], under[4], top[4];
        unpack(under, destination);
        unpack(top, source);
        Pixel_BlendOver(out, under, top);
        return pack(out);
    }
    uint32_t scale = (source >> 24) + 1;
    return 0xff000000 | over(source & 0x00ff00ff, destination & 0x00ff00ff, scale) |
           (over(source >> 8 & 0xff, destination >> 8 & 0xff, scale) & 0xff) << 8;
}

/* One channel of Pixel_Mix over an opaque destination: 0 to 255 scaled to
 * 0 to 256 and back. */
static inline uint32_t mix(uint32_t source, uint32_t destination, int32_t alpha)
{
    int32_t from = (int32_t)(destination + (destination >> 7));
    int32_t to = (int32_t)(source + (source >> 7));
    int32_t value = from + (alpha * (to - from) >> 8);
    return (uint32_t)(value - (value > 127)) & 0xff;
}

static __attribute__((noinline)) uint32_t mix_over(uint32_t source,
                                                   uint32_t destination)
{
    uint32_t opacity = destination >> 24;
    if (opacity == 0)
        return source;
    if (opacity != 0xff) {
        uint8_t out[4], under[4], top[4];
        unpack(under, destination);
        unpack(top, source);
        Pixel_Mix(out, under, top, 0xff);
        return pack(out);
    }
    int32_t alpha = (int32_t)((source >> 24) + (source >> 31));
    return 0xff000000 |
           mix(source >> 16 & 0xff, destination >> 16 & 0xff, alpha) << 16 |
           mix(source >> 8 & 0xff, destination >> 8 & 0xff, alpha) << 8 |
           mix(source & 0xff, destination & 0xff, alpha);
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

int blit_indexed(const struct blit *blit)
{
    const struct surface *source = blit->source, *destination = blit->destination;
    if (source->depth != 16 || source->format != BMapFormat_Indexed16 ||
        destination->depth != 32 || destination->format != BMapFormat_BGRA8888)
        return 0;
    const uint32_t *palette = (const uint32_t *)source->pixels + 1;
    const uint16_t *from =
        (const uint16_t *)((const uint8_t *)(palette + palette[-1]) +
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
            uint32_t pixel = palette[*from++];
            if (pixel >> 24 == 0)
                continue;
            *to = pixel >= 0xff000000 ? pixel : mix_over(pixel, *to);
        }
        from = (const uint16_t *)((const uint8_t *)from + source_gap);
        to = (uint32_t *)((uint8_t *)to + gap);
    }
    return 1;
}
