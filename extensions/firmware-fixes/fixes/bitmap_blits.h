/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once

#include <stdint.h>

/* The state Apple's blit core hands its loops, after clipping. */
struct surface {
    void *pixels;
    uint32_t stride, depth, unknown_0c;
    uint16_t format;
};

struct blit {
    uint32_t unknown_00[3];
    int32_t source_top, source_left;
    uint32_t unknown_14[2];
    const struct surface *source;
    uint32_t unknown_20;
    uint32_t source_stride;
    uint32_t unknown_28[6];
    uint32_t color;
    uint8_t mode, unknown_45[3];
    int32_t top, left, bottom, right;
    const struct surface *destination;
    uint32_t unknown_5c;
    uint32_t stride;
};

/* Each draws the blit and returns 1, or returns 0 without drawing when it does
 * not handle the formats. */
int blit_blend(const struct blit *blit);
/* fade_rect is top, left, bottom, right; only faded text reads it. */
int blit_convert(const struct blit *blit, const int32_t *fade_rect);
