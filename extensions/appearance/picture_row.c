/* SPDX-License-Identifier: GPL-3.0-only */

/* The filter of the pictures beside a rounded selection bar. Built as ARM
 * (main_ARM_SOURCES). */

#include "picture_row.h"

/* (a * weight + b * (8 - weight)) / 8 for the channels in 0xff00ff. */
static inline __attribute__((always_inline)) uint32_t eighths(uint32_t a, uint32_t b,
                                                              uint32_t weight)
{
    return ((b << 3) + (a - b) * weight) >> 3 & 0xff00ff;
}

void picture_row(uint32_t *out, const uint32_t *above, const uint32_t *below,
                 unsigned row)
{
    uint32_t down = 7 - 2 * row;
    const uint32_t *end = out + 44;
    uint32_t rb, g, next_rb, next_g;

    /* The next column, between the two rows. */
#define COLUMN(rb_, g_)                                                                \
    do {                                                                               \
        uint32_t a = *above++, b = *below++;                                           \
        rb_ = eighths(a & 0xff00ff, b & 0xff00ff, down);                               \
        g_ = eighths(a >> 8 & 0xff, b >> 8 & 0xff, down);                              \
    } while (0)
    /* A pixel between this column and the next, which takes this one's place. */
#define PIXEL(weight)                                                                  \
    do {                                                                               \
        COLUMN(next_rb, next_g);                                                       \
        *out++ = 0xff000000 | eighths(rb, next_rb, weight) |                           \
                 eighths(g, next_g, weight) << 8;                                      \
        rb = next_rb;                                                                  \
        g = next_g;                                                                    \
    } while (0)

    do {
        COLUMN(rb, g);
        PIXEL(7);
        PIXEL(5);
        PIXEL(3);
        PIXEL(1);
    } while (out < end);
#undef PIXEL
#undef COLUMN
}
