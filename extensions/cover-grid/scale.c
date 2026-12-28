/* SPDX-License-Identifier: GPL-3.0-only */

#include "scale.h"

/* Built as ARM (grid_ARM_SOURCES): the loops shift and mask in one instruction.
 * Those that run for every pixel of a frame are built for speed. */
#ifdef __arm__
#define FAST __attribute__((optimize("O2")))
#else
#define FAST
#endif

/* The CPU has no divider. Each output pixel covers 2 or 3 source pixels per
 * axis, so the filter divides by 4, 6 or 9; this 16.16 reciprocal rounds
 * exactly for every channel sum it can see (at most 9 * 63). */
static inline uint32_t divide_rounded(uint32_t sum, uint32_t n)
{
    static const uint16_t reciprocal[10] = {0,     0,     32768, 21846, 16384,
                                            13108, 10923, 9363,  8192,  7282};
    return (sum + n / 2) * reciprocal[n] >> 16;
}

/* RGB565 spread so that nine pixels sum without carries: blue in bits 0-10,
 * red in 11-20 and green from 21. */
static inline uint32_t spread(uint32_t pixel)
{
    return (pixel | pixel << 16) & 0x07e0f81fu;
}

void scale_init(struct scale *scale, int size)
{
    for (int i = 0; i < size; i++) {
        scale->first[i] = (uint8_t)(i * SCALE_SOURCE / size);
        scale->span[i] =
            (uint8_t)(((i + 1) * SCALE_SOURCE + size - 1) / size - scale->first[i]);
    }
}

/* The source rows are summed column by column first, so each source pixel is
 * read and spread once per output row. */
FAST void scale_row(uint16_t *out, const struct scale *scale, const uint8_t *pixels,
                    uint32_t row_bytes, int y, int x0, int x1)
{
    const uint8_t *first = scale->first, *span = scale->span;
    const uint16_t *row0 = (const uint16_t *)(pixels + first[y] * row_bytes);
    const uint16_t *row1 = (const uint16_t *)((const uint8_t *)row0 + row_bytes);
    const uint16_t *row2 = (const uint16_t *)((const uint8_t *)row1 + row_bytes);
    uint32_t columns[SCALE_SOURCE], tall = span[y];
    int from = first[x0], to = first[x1 - 1] + span[x1 - 1];
    if (tall == 3)
        for (int c = from; c < to; c++)
            columns[c] = spread(row0[c]) + spread(row1[c]) + spread(row2[c]);
    else
        for (int c = from; c < to; c++)
            columns[c] = spread(row0[c]) + spread(row1[c]);
    for (int x = x0; x < x1; x++) {
        const uint32_t *column = columns + first[x];
        uint32_t sum = column[0] + column[1], n = tall * 2;
        if (span[x] == 3) {
            sum += column[2];
            n += tall;
        }
        *out++ = (uint16_t)(divide_rounded(sum >> 11 & 0x3ff, n) << 11 |
                            divide_rounded(sum >> 21, n) << 5 |
                            divide_rounded(sum & 0x7ff, n));
    }
}

void zoom_init(struct zoom *zoom, int width, int height)
{
    int longest = width > height ? width : height;
    zoom->step = (SCALE_SOURCE << 16) / longest;
    /* Half the overhang, then from the first output pixel's edge to its centre
     * and from source edges to source centres. */
    int32_t centre = zoom->step / 2 - 0x8000;
    zoom->x = ((SCALE_SOURCE << 16) - width * zoom->step) / 2 + centre;
    zoom->y = ((SCALE_SOURCE << 16) - height * zoom->step) / 2 + centre;
}

static inline int32_t inside(int32_t position)
{
    enum { LAST = (SCALE_SOURCE - 1) << 16 };

    return position < 0 ? 0 : position > LAST ? LAST : position;
}

/* Two spread pixels mixed by weight/32, each channel rounded to nearest. The
 * green sum stays below 2048 and fits the word. */
#define HALF (16u << 21 | 16u << 11 | 16u)

static inline uint32_t mix(uint32_t from, uint32_t to, uint32_t weight)
{
    return (from * (32 - weight) + to * weight + HALF) >> 5 & 0x07e0f81fu;
}

FAST void zoom_row(uint32_t *out, const struct zoom *zoom, const uint8_t *pixels,
                   uint32_t row_bytes, int y, int width, const uint16_t *over,
                   uint32_t weight)
{
    int32_t position = inside(zoom->y + y * zoom->step), step = zoom->step;
    uint32_t row = (uint32_t)position >> 16, down = (uint32_t)position >> 11 & 31;
    const uint16_t *upper = (const uint16_t *)(pixels + row * row_bytes);
    const uint16_t *lower = row + 1 < SCALE_SOURCE
                                ? (const uint16_t *)((const uint8_t *)upper + row_bytes)
                                : upper;
    /* The rows are mixed once per source pixel. Each output
     * pixel then mixes two neighbours a and b of the results, as
     * a * 32 + (b - a) * weight. Its first word and the difference wait here in
     * pairs, with one more pair at either end for the half pixel outside. */
    uint32_t line[(SCALE_SOURCE + 2) * 2];
    int first = zoom->x >> 16, last = ((zoom->x + (width - 1) * step) >> 16) + 1;
    uint32_t *pair = line + (first + 1) * 2, before = 0;
    for (int x = first; x <= last; x++, pair += 2) {
        int c = x < 0 ? 0 : x < SCALE_SOURCE ? x : SCALE_SOURCE - 1;
        uint32_t pixel = mix(spread(upper[c]), spread(lower[c]), down);
        pair[0] = pixel * 32 + HALF;
        if (x > first)
            pair[-1] = pixel - before;
        before = pixel;
    }
    const uint32_t *pairs = line + 2;
    int32_t across = zoom->x;
    for (uint32_t *end = out + width; out < end; across += step) {
        const uint32_t *at = pairs + (across >> 16) * 2;
        uint32_t sum = at[0] + at[1] * ((uint32_t)across >> 11 & 31);
        if (weight)
            sum = (sum >> 5 & 0x07e0f81fu) * (32 - weight) + spread(*over++) * weight +
                  HALF;
        /* Each channel's five or six bits, its top bits repeated below. */
        uint32_t pixel =
            (sum & 0x001f0000) << 3 | (sum >> 16 & 0xfc00) | (sum >> 2 & 0x00f8);
        *out++ =
            0xff000000u | pixel | (pixel >> 5 & 0x00070007) | (pixel >> 6 & 0x0300);
    }
}

void tones_init(struct tones *tones, uint32_t keep)
{
    for (uint32_t i = 0; i < 256; i++) {
        uint32_t red = i >> 3, green = i & 7, blue = i & 31;
        red = (red << 3 | red >> 2) * keep >> 8;
        green = (green << 5 | green >> 1) * keep >> 8;
        blue = (blue << 3 | blue >> 2) * keep >> 8;
        tones->high[i] = 0xff000000u | red << 16 | green << 8;
        tones->low[i] = ((i >> 5) << 2) * keep >> 8 << 8 | blue;
    }
}

FAST void widen(uint32_t *out, const uint16_t *in, int count, const struct tones *tones)
{
    const uint32_t *low = tones->low, *high = tones->high;
    for (uint32_t *end = out + count; out < end;) {
        uint32_t pixel = *in++;
        *out++ = low[pixel & 0xff] + high[pixel >> 8];
    }
}
