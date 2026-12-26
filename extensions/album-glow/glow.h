/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once

#include <stdint.h>

/* The picture the glow is painted on, RGB565 without gaps between its rows. */
enum { GLOW_WIDTH = 320, GLOW_HEIGHT = 240 };

/* The glow has one strength for each cell of GLOW_CELL pixels in a row. */
enum { GLOW_CELL = 4, GLOW_CELLS = GLOW_WIDTH / GLOW_CELL, GLOW_LEVELS = 64 };

/* The strength is across * down, both 0 to 255. Outside the cells `from` to `to` and
 * the rows `top` to `bottom` there is no light. */
struct glow_shape {
    uint8_t across[GLOW_CELLS], down[GLOW_HEIGHT];
    uint8_t from, to, top, bottom;
    uint8_t most; /* the largest of `across` */
};

/* The light comes from the edges of a cover and reaches this many pixels to its
 * sides, above and below it. `full` of 255 is its strength at the edges. */
struct glow_light {
    int16_t left, top, right, bottom;
    int16_t side, above, below, full;
};

/* Two rows of four pixels for each strength, for the upper and the lower half of four
 * rows. */
struct glow_ramp {
    _Alignas(uint32_t) uint16_t pixels[2][GLOW_LEVELS][2][GLOW_CELL];
};

/* What the glow adds to two pixels of a reflection, for each second strength. The
 * second word has the two the other way round. A sum of whole words is right for both
 * pixels, as no channel leaves its range. */
enum { GLOW_PARTS = 32, GLOW_SHARES = GLOW_LEVELS / 2 };

struct glow_share {
    uint32_t pair[GLOW_SHARES][2];
};

void glow_make_shape(struct glow_shape *shape, const struct glow_light *light);
/* The main colour of a cover. `stride` is in pixels. */
void glow_pick(const uint16_t *cover, int width, int height, int stride,
               uint8_t rgb[3]);
int glow_is_dark(uint16_t background);
/* The glow at full strength for a cover's colour on a dark background. */
void glow_peak(const uint8_t rgb[3], uint8_t peak[3]);
/* A light background with `part` of 256 of a cover's colour in it. The result is a
 * colour that a pixel can have. */
void glow_tint(const uint8_t rgb[3], uint16_t background, int part, uint8_t tint[3]);
void glow_fill(uint16_t *picture, const uint8_t rgb[3]);
/* The first `levels` strengths. */
void glow_make_ramp(struct glow_ramp *ramp, uint16_t background, const uint8_t peak[3],
                    int levels);
/* The first `levels` strengths, for pixels with `part` of GLOW_PARTS of the background
 * in them. */
void glow_make_share(struct glow_share *share, uint16_t background,
                     const uint8_t peak[3], int part, int levels);
/* `picture` holds the plain background. */
void glow_paint(uint16_t *picture, const struct glow_shape *shape,
                const struct glow_ramp *ramp);
