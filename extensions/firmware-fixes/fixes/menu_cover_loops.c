/* SPDX-License-Identifier: GPL-3.0-only */

/* The pixel loops of the cover that drifts behind a menu. The results are
 * those of Apple's loops. Built as ARM (main_ARM_SOURCES). */

#pragma GCC optimize("O2")

#include "menu_cover_loops.h"

/* Two 16-bit pixels, or four bytes of a plane. */
typedef uint32_t __attribute__((may_alias)) word;

/* The mean of two 16-bit pixels, for two pairs at once. The mask drops each
 * channel's lowest bit, which must not reach the channel below. */
static inline uint32_t mean(uint32_t a, uint32_t b)
{
    return (a & b) + (((a ^ b) & 0xf7def7de) >> 1);
}

static inline uint32_t mix(uint32_t near, uint32_t far)
{
    return mean(near, mean(near, far));
}

/* Two pixels from `at`, which starts at an odd pixel when `odd` is set. *held
 * is the word before. */
static inline __attribute__((always_inline)) uint32_t pair(const word *at, int odd,
                                                           uint32_t *held)
{
    if (!odd)
        return *at;
    uint32_t before = *held;
    *held = *at;
    return before >> 16 | *held << 16;
}

/* `count` pixels, three parts of `near` and one of `far`. `odd_near` and
 * `odd_far` tell which of the two starts at an odd pixel. */
static inline __attribute__((always_inline)) void
blend_pixels(const uint16_t *near, int odd_near, const uint16_t *far, int odd_far,
             uint16_t *to, int count)
{
    word *out = (word *)(void *)to;
    const word *a = (const word *)(const void *)(near + odd_near);
    const word *b = (const word *)(const void *)(far + odd_far);
    uint32_t held_a = odd_near ? a[-1] : 0, held_b = odd_far ? b[-1] : 0;
#define PAIR(i)                                                                        \
    do {                                                                               \
        uint32_t x = pair(a + (i), odd_near, &held_a);                                 \
        out[i] = mix(x, pair(b + (i), odd_far, &held_b));                              \
    } while (0)
    for (; count >= 8; count -= 8, a += 4, b += 4, out += 4) {
        PAIR(0);
        PAIR(1);
        PAIR(2);
        PAIR(3);
    }
    for (; count >= 2; count -= 2, a++, b++, out++)
        PAIR(0);
#undef PAIR
    if (count) {
        uint32_t x = odd_near ? held_a >> 16 : *(const uint16_t *)a;
        uint32_t y = odd_far ? held_b >> 16 : *(const uint16_t *)b;
        *(uint16_t *)out = (uint16_t)mix(x, y);
    }
}

static __attribute__((noinline)) void
blend_even(const uint16_t *near, const uint16_t *far, uint16_t *to, int count)
{
    blend_pixels(near, 0, far, 0, to, count);
}

static __attribute__((noinline)) void
blend_odd_far(const uint16_t *near, const uint16_t *far, uint16_t *to, int count)
{
    blend_pixels(near, 0, far, 1, to, count);
}

static __attribute__((noinline)) void
blend_odd_near(const uint16_t *near, const uint16_t *far, uint16_t *to, int count)
{
    blend_pixels(near, 1, far, 0, to, count);
}

/* `first` starts at an even pixel and `second` at an odd one. */
static void blend_odd(const uint16_t *first, const uint16_t *second, uint16_t *to,
                      int count, int second_near)
{
    if (second_near)
        blend_odd_near(second, first, to, count);
    else
        blend_odd_far(first, second, to, count);
}

int cover_blend(const uint16_t *from, uint16_t *to, int width, int height,
                enum cover_step step, int other)
{
    if (width < 4 || width & 1 || height < 2 || ((uintptr_t)from | (uintptr_t)to) & 3)
        return 0;
    int last = width - 1;
    if (step == STEP_RIGHT) {
        for (; height; height--, from += width, to += width) {
            uint16_t edge = from[last];
            blend_odd(from, from + 1, to, last, other);
            to[last] = edge;
        }
        return 1;
    }
    for (; height > 1; height--, from += width, to += width) {
        const uint16_t *below = from + width;
        if (step == STEP_DOWN) {
            blend_even(other ? below : from, other ? from : below, to, width);
            continue;
        }
        uint16_t edge = (uint16_t)mean(from[last], below[last]);
        if (step == STEP_DOWN_RIGHT)
            blend_odd(from, below + 1, to, last, other);
        else /* the pixel to the right is the first one */
            blend_odd(below, from + 1, to, last, !other);
        to[last] = edge;
    }
    /* The last row: the picture's own, or for a slanted step the row above. */
    const word *row =
        (const word *)(const void *)(step == STEP_DOWN ? from : to - width);
    word *out = (word *)(void *)to;
    for (int i = 0; i < width; i += 2)
        *out++ = *row++;
    return 1;
}

/* Y is (129 G + 66 R + 25 B + 128) / 256 + 16. U and V are sums of the same
 * kind around 128. One word holds both sums, U above V: neither leaves its 16
 * bits. */
#define Y_BASE (128 + (16 << 8))
#define UV_BASE 0x80808080u
#define UV_RED (((uint32_t)-38 << 16) + 112)
#define UV_GREEN (((uint32_t)-74 << 16) - 94)
#define UV_BLUE ((112u << 16) - 18)

/* What each half of a pixel adds to Y, and each value of a channel to U and V.
 * It fits a pixel's bytes: the bits of green that lie in one byte do not change
 * what the bits in the other add. */
struct parts {
    uint32_t y_low[256], y_high[256];
    uint32_t red[32], green[64], blue[32];
};

static void fill_parts(struct parts *parts)
{
    for (uint32_t i = 0; i < 256; i++) {
        uint32_t blue = i & 31, red = i >> 3, green = i & 7;
        parts->y_low[i] = 25 * (blue << 3 | blue >> 2) + 129 * (i >> 5 << 2) + Y_BASE;
        parts->y_high[i] = 66 * (red << 3 | red >> 2) + 129 * (green << 5 | green >> 1);
    }
    for (uint32_t i = 0; i < 64; i++) {
        uint32_t five = i << 3 | i >> 2;
        parts->green[i] = UV_GREEN * (i << 2 | i >> 4) + UV_BASE;
        if (i < 32) {
            parts->red[i] = UV_RED * five;
            parts->blue[i] = UV_BLUE * five;
        }
    }
}

/* Y of `width` pixels. The row starts at a whole word. */
static __attribute__((noinline)) void luma_row(const uint32_t *low, const word *in,
                                               int width, word *out)
{
    const uint32_t *high = low + 256;
#define LUMA(low_byte, high_byte) (low[low_byte] + high[high_byte])
    for (; width >= 4; width -= 4) {
        uint32_t p = *in++, q = *in++;
        uint32_t even = LUMA(p & 255, p >> 8 & 255);
        uint32_t odd = LUMA(p >> 16 & 255, p >> 24);
        even += LUMA(q & 255, q >> 8 & 255) << 16;
        odd += LUMA(q >> 16 & 255, q >> 24) << 16;
        *out++ = (even >> 8 & 0xff00ff) | (odd & 0xff00ff00);
    }
    if (width) {
        uint32_t p = *in;
        *(uint16_t *)out = (uint16_t)(LUMA(p & 255, p >> 8 & 255) >> 8 |
                                      (LUMA(p >> 16 & 255, p >> 24) & 0xff00));
    }
#undef LUMA
}

/* U and V of every second pixel. */
static __attribute__((noinline)) void color_row(const uint32_t *red, const word *in,
                                                int width, uint8_t *u, uint8_t *v)
{
    const uint32_t *green = red + 32, *blue = green + 64;
    for (; width; width -= 2) {
        uint32_t p = *in++;
        uint32_t uv = red[p >> 27] + green[p >> 21 & 63] + blue[p >> 16 & 31];
        *u++ = (uint8_t)(uv >> 24);
        *v++ = (uint8_t)(uv >> 8);
    }
}

int cover_yuv_565(int width, int height, const uint16_t *pixels, uint8_t *y, uint8_t *u,
                  uint8_t *v)
{
    if (width <= 0 || width & 1 || height <= 0 ||
        ((uintptr_t)pixels | (uintptr_t)y) & 3)
        return 0;
    struct parts parts;
    fill_parts(&parts);
    int y_stride = (width + 3) & ~3, uv_stride = (width / 2 + 3) & ~3;
    const word *in = (const word *)(const void *)pixels;
    for (int row = 0; row < height; row++, in += width / 2, y += y_stride) {
        luma_row(parts.y_low, in, width, (word *)(void *)y);
        if (row & 1)
            continue;
        color_row(parts.red, in, width, u, v);
        u += uv_stride;
        v += uv_stride;
    }
    return 1;
}

/* Y of a 32-bit pixel, at bits 8 to 15. The product's upper half is 66 R +
 * 25 B, and 129 G is the byte G at bits 8 to 15 shifted by 1 and by 8. */
static inline __attribute__((always_inline)) uint32_t luma_32(uint32_t p)
{
    uint32_t sum = (p & 0xff00ff) * (25u << 16 | 66) + ((uint32_t)Y_BASE << 16);
    uint32_t green = p & 0xff00;
    return (sum >> 16) + (green >> 1) + (green >> 8);
}

static __attribute__((noinline)) void luma_row_32(const uint32_t *in, int width,
                                                  word *out)
{
    for (; width >= 4; width -= 4) {
        uint32_t a = *in++, b = *in++, c = *in++, d = *in++;
        uint32_t even = luma_32(a) | luma_32(c) << 16;
        uint32_t odd = luma_32(b) | luma_32(d) << 16;
        *out++ = (even >> 8 & 0xff00ff) | (odd & 0xff00ff00);
    }
    if (width)
        *(uint16_t *)out = (uint16_t)(luma_32(in[0]) >> 8 | (luma_32(in[1]) & 0xff00));
}

static __attribute__((noinline)) void color_row_32(const uint32_t *in, int width,
                                                   uint8_t *u, uint8_t *v)
{
    for (; width; width -= 2, in += 2) {
        uint32_t p = in[1];
        uint32_t uv = UV_RED * (p >> 16 & 0xff) + UV_GREEN * (p >> 8 & 0xff) +
                      UV_BLUE * (p & 0xff) + UV_BASE;
        *u++ = (uint8_t)(uv >> 24);
        *v++ = (uint8_t)(uv >> 8);
    }
}

int cover_yuv_8888(int width, int height, const uint32_t *pixels, uint8_t *y,
                   uint8_t *u, uint8_t *v)
{
    if (width <= 0 || width & 1 || height <= 0 ||
        ((uintptr_t)pixels | (uintptr_t)y) & 3)
        return 0;
    int y_stride = (width + 3) & ~3, uv_stride = (width / 2 + 3) & ~3;
    for (int row = 0; row < height; row++, pixels += width, y += y_stride) {
        luma_row_32(pixels, width, (word *)(void *)y);
        if (row & 1)
            continue;
        color_row_32(pixels, width, u, v);
        u += uv_stride;
        v += uv_stride;
    }
    return 1;
}
