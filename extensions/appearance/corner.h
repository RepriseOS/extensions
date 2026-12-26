/* SPDX-License-Identifier: GPL-3.0-only */

#ifndef CORNER_H
#define CORNER_H

/* How much of pixel (x, y), counted from a corner, a curve of `radius` covers:
 * 0 to 255, from 4 x 4 samples. */
static inline unsigned corner_coverage(int x, int y, int radius)
{
    unsigned inside = 0;
    int left = radius - x, up = radius - y;
    if (left <= 0 || up <= 0 || left * left + up * up <= radius * radius)
        return 255;
    for (int i = 1; i < 8; i += 2)
        for (int j = 1; j < 8; j += 2) {
            int dx = 8 * left - i, dy = 8 * up - j;
            inside += dx * dx + dy * dy <= 64 * radius * radius;
        }
    return inside * 255 / 16;
}

/* The same for a pixel of a `width` by `height` rectangle with four such corners. */
static inline unsigned corners_coverage(int x, int y, int width, int height, int radius)
{
    if (x >= width - radius)
        x = width - 1 - x;
    if (y >= height - radius)
        y = height - 1 - y;
    return x < radius && y < radius ? corner_coverage(x, y, radius) : 255;
}

enum { ROUND_STEPS = 20 };

/* Whether a point is inside a curve that eases into the sides, x^3 + y^3 = reach^3.
 * `x` and `y` are its distances past the start of the curve, in eighths of a pixel.
 * `round` of ROUND_STEPS parts of the curve are a circle of radius `reach`. */
static inline int inside_eased(int x, int y, int reach, int round)
{
    int eased = 512 * reach * reach * reach - x * x * x - y * y * y;
    int circle = 8 * reach * (64 * reach * reach - x * x - y * y);
    return eased / ROUND_STEPS * (ROUND_STEPS - round) + circle / ROUND_STEPS * round >=
           0;
}

/* How much of pixel (x, y) of a `width` by `height` rectangle is inside corners
 * with that curve: 0 to 255, from 4 x 4 samples. */
static inline unsigned eased_coverage(int x, int y, int width, int height, int reach,
                                      int round)
{
    unsigned inside = 0;
    int left = reach - (x < width - 1 - x ? x : width - 1 - x);
    int up = reach - (y < height - 1 - y ? y : height - 1 - y);
    if (left <= 0 || up <= 0 || inside_eased(8 * left, 8 * up, reach, round))
        return 255;
    for (int i = 1; i < 8; i += 2)
        for (int j = 1; j < 8; j += 2)
            inside += (unsigned)inside_eased(8 * left - i, 8 * up - j, reach, round);
    return inside * 255 / 16;
}

/* `weight` of 255 parts `a`, the rest `b`. */
static inline uint16_t mix565(unsigned a, unsigned b, unsigned weight)
{
    /* Red and blue go 16 bits apart in one word. (n + 1 + (n >> 8)) >> 8 is
     * n / 255 for these sizes. */
    unsigned rest = 255 - weight;
    unsigned outer =
        (a >> 11 << 16 | (a & 31)) * weight + (b >> 11 << 16 | (b & 31)) * rest;
    unsigned green = (a >> 5 & 63) * weight + (b >> 5 & 63) * rest;
    outer = (outer + 0x10001 + (outer >> 8 & 0x1f001f)) >> 8;
    green = (green + 1 + (green >> 8)) >> 8;
    return (uint16_t)((outer >> 16) << 11 | green << 5 | (outer & 31));
}

#endif
