/* SPDX-License-Identifier: GPL-3.0-only */

/* The colour of a part of a cover is that of the strongest group of neighbouring hues
 * in it. The average of a whole cover is often a brown that is nowhere on it. */

#include "cover_color.h"

enum {
    HUES = 24,     /* groups of 15 degrees */
    ENOUGH = 2500, /* the least weight of a hue, of 256 samples */
};

/* 0 to HUES - 1; `range` is the difference of the largest and smallest channel. */
static int hue_group(const int rgb[3], int range)
{
    int most = color_largest(rgb), sixth = HUES / 6, at;
    if (most == rgb[0])
        at = (rgb[1] - rgb[2]) * sixth / range;
    else if (most == rgb[1])
        at = 2 * sixth + (rgb[2] - rgb[0]) * sixth / range;
    else
        at = 4 * sixth + (rgb[0] - rgb[1]) * sixth / range;
    return at < 0 ? at + HUES : at;
}

uint32_t cover_color_pick(const uint16_t *cover, int width, int height, int stride,
                          int bits, uint8_t rgb[3], int *bright)
{
    struct {
        uint32_t weight, sum[3];
    } hues[HUES] = {0};

    int grey = 0;
    for (int i = 0; i < 1 << 2 * bits; i++) {
        int x = (2 * (i & ((1 << bits) - 1)) + 1) * width >> (bits + 1);
        int y = (2 * (i >> bits) + 1) * height >> (bits + 1);
        int color[3];
        color_unpack(cover[y * stride + x], color);
        grey += color_luma(color[0], color[1], color[2]);
        int range = color_largest(color) - color_smallest(color);
        if (range < COVER_COLORFUL)
            continue;
        uint32_t weight = (uint32_t)(range * range) >> 6;
        int hue = hue_group(color, range);
        hues[hue].weight += weight;
        for (int c = 0; c < 3; c++)
            hues[hue].sum[c] += weight * (uint32_t)color[c];
    }
    *bright = grey >> 2 * bits;
    uint32_t best = 0;
    int middle = 0;
    for (int i = 0; i < HUES; i++) {
        uint32_t weight = hues[(i + HUES - 1) % HUES].weight + 2 * hues[i].weight +
                          hues[(i + 1) % HUES].weight;
        if (weight > best) {
            best = weight;
            middle = i;
        }
    }
    best <<= 8 - 2 * bits;
    if (best < ENOUGH) {
        rgb[0] = rgb[1] = rgb[2] = (uint8_t)*bright;
        return 0;
    }
    uint32_t weight = 0, sum[3] = {0};
    for (int i = HUES - 1; i <= HUES + 1; i++) {
        int hue = (middle + i) % HUES;
        weight += hues[hue].weight;
        for (int c = 0; c < 3; c++)
            sum[c] += hues[hue].sum[c];
    }
    for (int c = 0; c < 3; c++)
        rgb[c] = (uint8_t)(sum[c] / weight);
    return best;
}
