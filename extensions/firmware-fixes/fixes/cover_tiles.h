/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once

#include "../../shared/cover_ground.h"
#include <stdint.h>

/* The depth buffer of a Cover Flow frame. A tile has 8 by 8 pixels, 40 tiles fill a
 * row. The covers are upright: a tile they fill has the same depths in each of its rows.
 * Its first row holds them, the others hold no depths. */
enum tile_state {
    TILE_EMPTY,   /* nothing drawn, and nothing in the buffer */
    TILE_UNIFORM, /* each row is like the first */
    TILE_FULL,
    TILE_LAYERS, /* from here on: see cover_tiles.c */
};

enum { TILES_ACROSS = 40, TILES_DOWN = 30 };

/* Paints the background of a tile nothing is drawn in and writes all its depths.
 * `depth` is its first pixel. */
void cover_tiles_spread(uint8_t *state, uint16_t *depth);

/* Single depths while the states tell how to read them. */
uint16_t cover_tiles_depth(int x, int y);
void cover_tiles_set_depth(int x, int y, uint16_t to);

/* The rows of the tile with pixel x, y whose depth at x is below `least` or above
 * `most`, the first in bit 0. */
struct depth_rows {
    unsigned nearer, further;
};
struct depth_rows cover_tiles_compare(int x, int y, int32_t least, int32_t most);

/* See shared/cover_ground.h. */
int cover_tiles_paint_with(cover_ground_fn *paint);
int cover_tiles_has_depths(void);

/* Before a row of tiles is drawn without these states. */
void cover_tiles_spread_row(const void *tile, int end, int x);

/* Whether the GL calls cover_tiles_row. The frames are drawn without tiles until it
 * does. */
void cover_tiles_rows_bound(int bound);

/* Around the draw of a cover or a reflection. */
void cover_tiles_begin_quad(void);
void cover_tiles_end_quad(void);

/* After all work on the finished picture. */
void cover_tiles_end_frame(void);
