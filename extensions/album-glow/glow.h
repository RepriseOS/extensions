/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once

#include <stdint.h>

/* The picture the glow is painted on, RGB565 without gaps between its rows. */
enum { GLOW_WIDTH = 320, GLOW_HEIGHT = 240 };

/* The glow is known at points 8 pixels apart, the first at pixel 2 of row 1, and goes
 * evenly from one to the next. */
enum { GLOW_STEP = 8, GLOW_COLUMNS = 41, GLOW_ROWS = 31 };

/* A point has red, green and blue in one word, in quarters of the steps of a pixel.
 * Eight of them add up without a carry between the channels. */
struct glow_map {
    uint32_t points[GLOW_ROWS][GLOW_COLUMNS];
    uint8_t from, to, top, bottom; /* the squares between points that have light */
};

/* The colours of a cover: the main one, and the light of the zones along each edge. */
enum { GLOW_TOP, GLOW_BOTTOM, GLOW_LEFT, GLOW_RIGHT, GLOW_EDGES };

enum { GLOW_ZONES = 6 };

struct glow_colors {
    uint8_t main[3];
    uint8_t edge[GLOW_EDGES][GLOW_ZONES][3];
};

/* The light comes from the edges of a cover and reaches this many pixels to its
 * sides, above and below it. `full` of 255 is its strength at the edges. A zone gives
 * colour to `blend` pixels to each side. `rows` of 256 is how much
 * the left and right edges count. */
struct glow_light {
    int16_t left, top, right, bottom;
    int16_t side, above, below, full;
    int16_t blend, rows;
};

/* The strength at a point is across * down, both 0 to 255. The other tables say how
 * much of 256 each zone gives to a column and to a row of points. */
struct glow_shape {
    uint8_t across[GLOW_COLUMNS], down[GLOW_ROWS];
    uint16_t lower[GLOW_ROWS]; /* share of the lower edge, out of 256 */
    uint16_t column_zones[GLOW_COLUMNS][GLOW_ZONES], row_zones[GLOW_ROWS][GLOW_ZONES];
};

/* `part` of GLOW_PARTS of the background is in a pixel of a reflection. */
enum { GLOW_PARTS = 32 };

void glow_make_shape(struct glow_shape *shape, const struct glow_light *light);
/* The colours of a cover. `stride` is in pixels. */
void glow_pick(const uint16_t *cover, int width, int height, int stride,
               struct glow_colors *colors);
int glow_is_dark(uint16_t background);
/* The glow at full strength for a cover's colour on a dark background. */
void glow_peak(const uint8_t rgb[3], uint8_t peak[3]);
/* A light background with `part` of 256 of a cover's colour in it. The result is a
 * colour that a pixel can have. */
void glow_tint(const uint8_t rgb[3], uint16_t background, int part, uint8_t tint[3]);
void glow_fill(uint16_t *picture, const uint8_t rgb[3]);
void glow_make_map(struct glow_map *map, const struct glow_light *light,
                   const struct glow_shape *shape, uint16_t background,
                   const struct glow_colors *colors);
/* The same colour everywhere, for the reflections. glow_fill paints it. */
void glow_make_even_map(struct glow_map *map, uint16_t background,
                        const uint8_t rgb[3]);
/* `picture` holds the plain background. */
void glow_paint(uint16_t *picture, const struct glow_map *map);
/* The same for `count` squares of a row, and the plain background where the map has no
 * light. */
void glow_paint_squares(uint16_t *picture, const struct glow_map *map,
                        uint16_t background, int column, int row, int count);
void glow_fill_squares(uint16_t *picture, uint32_t two, int column, int row, int count);
/* Eight points of a colour. */
uint32_t glow_sum(uint16_t color);

/* `part` of GLOW_PARTS of a sum of eight points as two pixels. The lost bits are
 * rounded down in the first one and up in the second one. */
static inline uint32_t glow_part(uint32_t sum, uint32_t part)
{
    uint32_t red_blue = ((sum & 0x3ff) | (sum << 5 & 0x3ff0000)) * part + 0x1000100;
    uint32_t green = (sum >> 21) * part + 0x100;
    uint32_t down = (red_blue >> 10 & 31) | (green >> 10 << 5) | (red_blue >> 26 << 11);
    red_blue += 0x2000200;
    green += 0x200;
    uint32_t up = (red_blue >> 10 & 31) | (green >> 10 << 5) | (red_blue >> 26 << 11);
    return down | up << 16;
}
