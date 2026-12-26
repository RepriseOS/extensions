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

#endif
