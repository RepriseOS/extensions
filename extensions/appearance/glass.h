/* SPDX-License-Identifier: GPL-3.0-only */

/* A pane of glass over an RGB565 picture: what is behind it blurred, bent at the rim
 * and tinted, with light on the rim. Calls no firmware.
 *
 * The blur works on cells of 4 by 4 pixels. Tint and colour are put into the cells
 * too, so a pixel in the straight part of a row costs three averages for four pixels
 * and one addition. Only a ring along the rim at the ends looks up each pixel. */

#ifndef GLASS_H
#define GLASS_H
#include <stdint.h>

enum {
    GLASS_RADIUS_MAX = 33,
    GLASS_CELL = 4,
    GLASS_AROUND = 3,  /* cells around the pane, for the bend */
    GLASS_WIDTH = 320, /* the widest pane */
    GLASS_COLUMNS = GLASS_WIDTH / GLASS_CELL + 2 * GLASS_AROUND + 2,
    GLASS_ROWS = 72 / GLASS_CELL + 2 * GLASS_AROUND + 2,
    GLASS_EDGE = 8,  /* how deep the light and shade of the edge reach */
    GLASS_SOFT = 10, /* width of the shadow */
    GLASS_DOWN = 2,  /* the shadow lies this much lower */
    GLASS_LEVELS = 992 / 8 + 1,
    GLASS_CLEAR_FULL = 32,
    GLASS_SOFTEST = 3,
    GLASS_STRIP = 16, /* columns that soften_columns() takes at a time */
    GLASS_REACH = 5,  /* pixels on each side that the softest mean takes in */
    GLASS_TALLEST = 80,
    GLASS_DIMS = 400, /* up to the brightest cell, a saturated green */
};

struct glass_look {
    uint8_t tint[3];
    uint8_t tint_top, tint_bottom;               /* parts of 255, first and last row */
    uint8_t light_top, light_side, light_bottom; /* white in the rim, of 255 */
    uint8_t shade;  /* darkness of the ring inside the rim, of 255 */
    uint8_t shadow; /* darkness of the shadow around the pane, of 255 */
    uint8_t bend;   /* how far outside the rim reads from, in pixels */
    uint8_t vivid;  /* saturation, 128 leaves it */
    uint8_t clear;  /* part of the sharp picture inside the rim, of 32 */
    uint8_t cast;   /* part of the light in the colours around the pane, of 255 */
    uint8_t spill;  /* how much of them runs into the pane, of 255 */
    uint8_t floor;  /* the least brightness of these colours, of 255 */
};

struct glass_rect {
    int16_t left, top, width, height;
};

/* A pixel at (x, y) from a corner. Index `radius` is the straight part. */
struct glass_edge {
    uint8_t cover;           /* of 32 */
    int8_t shift_x, shift_y; /* toward the outside, in quarter pixels */

    /* What a pixel is mixed from, in the top and in the bottom half. */
    struct glass_mix {
        uint8_t stays;         /* of the blurred picture, of 64 */
        uint8_t clear;         /* of the sharp one, of 32 */
        uint8_t white, around; /* white, and the colours around, of 64 */
        uint8_t tint;          /* more of the tint, for the sharp picture, of 64 */
    } mix[2];
};

/* All that depends on the radius and the look, made once. */
struct glass_shape {
    uint8_t round;  /* the radius of the corners */
    uint8_t soft;   /* how far the clear picture is out of focus, to GLASS_SOFTEST */
    uint8_t radius; /* of the tables: at least as far as the edge changes a pixel */
    uint8_t light_text;
    uint32_t tint_pair, tint_green; /* the tint in the units of a cell */
    uint16_t pull; /* how strongly the blurred picture gives way to text, of 256 */
    /* By every second brightness that is too much for light text: what stays, of 256. */
    uint8_t dim[GLASS_DIMS];
    uint8_t start[GLASS_RADIUS_MAX + 1]; /* by row: the first pixel of the pane */
    uint8_t flat[GLASS_RADIUS_MAX + 1];  /* and the first that is like the middle */
    uint8_t whole[GLASS_RADIUS_MAX + 1]; /* and the first that the pane covers whole */
    /* The last pixel repeats up to the end of a cell. */
    struct glass_edge edge[GLASS_RADIUS_MAX + 1][GLASS_RADIUS_MAX + 1 + GLASS_CELL];
    /* How dark, of 256. */
    uint8_t shadow[GLASS_RADIUS_MAX + GLASS_SOFT + 1]
                  [GLASS_RADIUS_MAX + GLASS_SOFT + 1];
    /* By the brightness of a colour around, in eighths: how much its channels move
     * apart when it becomes light. */
    uint16_t apart[GLASS_LEVELS];
};

/* Red and blue, and green, with 5 bits below the RGB565 value. */
struct glass_cell {
    uint32_t red_blue, green;
};

struct glass_work {
    struct glass_cell cells[GLASS_ROWS][GLASS_COLUMNS];
    struct glass_cell around[2][GLASS_COLUMNS]; /* the colours at the top and bottom */
    uint32_t line[GLASS_COLUMNS];
#ifndef __arm__
    uint32_t last[8][GLASS_STRIP], sums[4][GLASS_STRIP]; /* for soften_columns() */
#endif
    /* A row that needs pixels from outside the picture, its first and last repeated. */
    uint16_t row[GLASS_WIDTH + 2 * GLASS_REACH];
    uint32_t buffer[GLASS_WIDTH + 2 * GLASS_REACH];   /* for glass_loops.S */
    uint32_t column[GLASS_TALLEST + 2 * GLASS_REACH]; /* two columns, likewise */
    uint16_t kept[GLASS_TALLEST]; /* of the two columns, pixels that must not change */
};

enum { GLASS_ROUND = 255 };

/* A slim bar on a 32-bit layer (blue, green, red, alpha). */
struct glass_bar {
    uint8_t groove[4], fill_top[4], fill_bottom[4]; /* red, green, blue, alpha */
    uint8_t radius; /* in pixels; from half the height on, such as GLASS_ROUND, the ends
                       are round */
};

/* The selection bar of a list: an opaque pane on one colour. */
struct glass_selection {
    int width, height, radius;
    uint8_t under[3]; /* the list's colour */
    struct glass_look look;
};

/* Pixel (x, y) of the bar for a 32-bit layer. */
uint32_t glass_selection_color(const struct glass_selection *s, int x, int y);

/* `soft` is how far the clear part of the picture is out of focus: 0 is sharp. */
void glass_make_shape(struct glass_shape *shape, int radius,
                      const struct glass_look *look, int light_text, int soft);
/* The pane is at least 16 pixels and twice the radius high. It may lie partly outside the left or
 * right edge of the picture, but not outside the other two. The picture begins at a word,
 * and `stride` is even. */
void glass_draw(uint16_t *picture, int width, int height, int stride,
                const struct glass_rect *at, const struct glass_shape *shape,
                const struct glass_look *look, struct glass_work *work);
/* A part of a 32-bit layer as an RGB565 picture of `width` by `height`, and back: only
 * the pixels that differ from the layer change. `across`, from one row of the picture to
 * the next, is even, and the picture begins at a word. */
void glass_take(uint16_t *picture, int across, int width, int height,
                const uint8_t *layer, int stride);
void glass_put(const uint16_t *picture, int across, int width, int height,
               uint8_t *layer, int stride);
/* Whether a part of a layer has the pixels of `copy`, which has no space between rows. */
int glass_same(const uint8_t *layer, int stride, const uint32_t *copy, int width,
               int height);
/* Rows of 32-bit pixels. */
void glass_copy(uint8_t *to, int to_stride, const uint8_t *from, int from_stride,
                int width, int height);
/* What glass_draw() changes: the pane and its shadow, cut to the picture. */
struct glass_rect glass_changes(const struct glass_rect *at,
                                const struct glass_look *look, int width, int height);
/* `over` on `under`, pixels of such a layer, as far as `part` of 255 goes. */
uint32_t glass_mix_layers(uint32_t under, uint32_t over, unsigned part);
/* `filled` in quarter pixels. Only the pixels inside `clip` change. */
void glass_draw_bar(uint8_t *layer, int stride, const struct glass_rect *at, int filled,
                    const struct glass_bar *look, const struct glass_rect *clip);

#endif
