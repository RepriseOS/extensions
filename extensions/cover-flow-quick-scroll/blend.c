/* SPDX-License-Identifier: GPL-3.0-only */

/* Runs for every frame with the box. The Makefile builds it as fast ARM code. */

#include "blend.h"
#include "box.h"

void blend_in(uint32_t *to, const uint32_t *glass, const uint16_t *picture, int width,
              int height)
{
    for (; height--; picture += SCREEN_WIDTH) {
        for (int x = 0; x < width; x++) {
            uint32_t p = picture[x], over = *glass++, through = 256 - (over >> 24);
            uint32_t red_blue = (p & 0xf800) << 8 | (p & 0xe000) << 3 |
                                (p & 0x1f) << 3 | (p & 0x1c) >> 2;
            uint32_t green = (p & 0x7e0) << 5 | (p & 0x600) >> 1;
            *to++ =
                0xff000000 | ((over & 0xffffff) + (red_blue * through >> 8 & 0xff00ff) +
                              (green * through >> 8 & 0xff00));
        }
    }
}

void blend_out(uint16_t *picture, const uint32_t *from, int width, int height)
{
    for (; height--; picture += SCREEN_WIDTH) {
        for (int x = 0; x < width; x++) {
            uint32_t p = *from++;
            picture[x] =
                (uint16_t)((p >> 8 & 0xf800) | (p >> 5 & 0x7e0) | (p >> 3 & 31));
        }
    }
}
