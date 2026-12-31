/* SPDX-License-Identifier: GPL-3.0-only */

/* Apple's software GL fills polygons and triangles tile by tile. gl_tile_rows.S
 * has its loop over a row of tiles, gl_depth_test.S its depth tests. */

#include "../fix.h"
#include "cover_tiles.h"

void gl_polygon_tiles(void);
void gl_triangle_tiles(void);
void gl_test_depth(void);
void gl_test_depth_spans(void);

static const struct rv_hook hooks[] = {
    RV_HOOK_POINTER(RV_SITE_GLTile_FillPolygon_Tiles_branch, gl_polygon_tiles),
    RV_HOOK_POINTER(RV_SITE_GLTile_FillTriangle_Tiles_branch, gl_triangle_tiles),
    RV_HOOK_POINTER(RV_SITE_GLTile_TestDepth_entry, gl_test_depth),
    RV_HOOK_POINTER(RV_SITE_GLTile_TestDepthSpans_entry, gl_test_depth_spans),
};

const struct fix gl_tiles = {
    .hooks = hooks, .count = RV_COUNT(hooks), .end = cover_tiles_rows_bound};
