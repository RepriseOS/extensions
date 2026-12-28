/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once

#include <stdint.h>

/* The colour of a cover, or of a part of one. */

enum { COVER_COLORFUL = 24 }; /* the least difference of the channels that has a hue */

/* The main colour of an RGB565 picture, from 1 << bits samples along each side.
 * `stride` is in pixels. Returns the weight of its hues, or 0 for a grey. `bright` is
 * the average brightness. */
uint32_t cover_color_pick(const uint16_t *cover, int width, int height, int stride, int bits,
                          uint8_t rgb[3], int *bright);

static inline int color_luma(int red, int green, int blue)
{
    return (54 * red + 183 * green + 19 * blue) >> 8;
}

static inline void color_unpack(uint16_t pixel, int rgb[3])
{
    int red = pixel >> 11, green = pixel >> 5 & 63, blue = pixel & 31;
    rgb[0] = red << 3 | red >> 2;
    rgb[1] = green << 2 | green >> 4;
    rgb[2] = blue << 3 | blue >> 2;
}

static inline int color_largest(const int rgb[3])
{
    int most = rgb[0] > rgb[1] ? rgb[0] : rgb[1];
    return most > rgb[2] ? most : rgb[2];
}

static inline int color_smallest(const int rgb[3])
{
    int least = rgb[0] < rgb[1] ? rgb[0] : rgb[1];
    return least < rgb[2] ? least : rgb[2];
}
