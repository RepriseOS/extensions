/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once

#include "../shared/cover_ground.h"
#include <stdint.h>

enum {
    EDGE_COVERS = 23,      /* the covers in the list */
    EDGE_WIDTH = 320,      /* the widest picture */
    EDGE_CURVE_SIDE = 128, /* steps along the side of a cover with round corners */
};

/* The picture and the depths behind it. Both have `width` pixels to a row. The
 * depths lie in tiles of 8 by 8, one tile after the other. Where `tiles` is set they
 * are read and written with its functions. `nearest` has room for EDGE_WIDTH columns
 * and gets the nearest cover of each: its depth in steps of 16 above its number. Where
 * two covers cross, the pixels fit the depths of both. Only the nearest blends them. */
struct edge_surface {
    uint16_t *color;
    uint16_t *depth;
    int width, height;
    const struct cover_ground_service *tiles;
    uint16_t *nearest;
};

/* A cover in space, all 16.16. Its sides are upright: x and z are those of the
 * first and the second side, y of the upper and the lower end of each. `drops` is how
 * far its round corners lie below the upper edge, in 1/65536 of the height, at each
 * step from the side to the middle. It is NULL for square corners. */
struct edge_cover {
    int32_t x[2], z[2], upper[2], lower[2];
    const uint16_t *drops;
};

/* The view: a point at x, y, z is at x * scale_x / (away - z) and
 * y * scale_y / (away - z) from the middle of the picture. scale is in pixels,
 * away 16.16. The depth is DEPTH_FAR - depth_scale / (away - z). */
struct edge_view {
    int32_t scale_x, scale_y, away, depth_scale;
};

/* `fills` draws the rows that the firmware leaves out at the upper edge of some covers.
 * They look like a round corner without its `drops`. */
void cover_edges_smooth(const struct edge_surface *to, const struct edge_view *view,
                        const struct edge_cover *covers, int count, int fills);
