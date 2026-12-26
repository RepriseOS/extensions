/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once

#include <stdint.h>

enum { EDGE_COVERS = 23 }; /* the covers in the list */

/* The picture and the depths behind it. Both have `width` pixels to a row. The
 * depths lie in tiles of 8 by 8, one tile after the other. */
struct edge_surface {
    uint16_t *color;
    uint16_t *depth;
    int width, height;
};

/* A cover in space, all 16.16. Its sides are upright: x and z are those of the
 * first and the second side, y of the upper and the lower end of each. */
struct edge_cover {
    int32_t x[2], z[2], upper[2], lower[2];
};

/* The view: a point at x, y, z is at x * scale_x / (away - z) and
 * y * scale_y / (away - z) from the middle of the picture. scale is in pixels,
 * away 16.16. The depth is DEPTH_FAR - depth_scale / (away - z). */
struct edge_view {
    int32_t scale_x, scale_y, away, depth_scale;
};

void cover_edges_smooth(const struct edge_surface *to, const struct edge_view *view,
                        const struct edge_cover *covers, int count);
