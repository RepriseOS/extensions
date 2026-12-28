/* SPDX-License-Identifier: GPL-3.0-only */

/* Scalers for a 128 px RGB565 cover: a box filter to the grid's sizes, and a
 * linear one to the sizes the card grows through. */

#ifndef COVER_GRID_SCALE_H
#define COVER_GRID_SCALE_H
#include <stdint.h>

enum { SCALE_SOURCE = 128, SCALE_MAX = 87 };

/* The source pixels each output pixel covers at one output size: the first of
 * 2 or 3 per axis. */
struct scale {
    uint8_t first[SCALE_MAX], span[SCALE_MAX];
};

void scale_init(struct scale *scale, int size);

/* Pixels [x0, x1) of output row `y`, written from `out` onward: each the
 * average of the 2 or 3 by 2 or 3 source pixels it covers, from the source
 * rows `row_bytes` apart. */
void scale_row(uint16_t *out, const struct scale *scale, const uint8_t *pixels,
               uint32_t row_bytes, int y, int x0, int x1);

/* A cover that fills an output of any shape, its overhang cut evenly from both
 * sides. Positions are 16.16 source pixels. */
struct zoom {
    int32_t step, x, y;
};

void zoom_init(struct zoom *zoom, int width, int height);

/* Output row `y`, `width` opaque pixels, each moved toward its pixel of the
 * RGB565 row `over` by weight/32. `over` is unread at weight 0. */
void zoom_row(uint32_t *out, const struct zoom *zoom, const uint8_t *pixels,
              uint32_t row_bytes, int y, int width, const uint16_t *over,
              uint32_t weight);

/* The 32-bit parts of an RGB565 pixel's low and high byte, at keep/256 of their
 * brightness. */
struct tones {
    uint32_t low[256], high[256];
};

void tones_init(struct tones *tones, uint32_t keep);
/* `count` RGB565 pixels as opaque 32-bit ones. */
void widen(uint32_t *out, const uint16_t *in, int count, const struct tones *tones);

#endif
