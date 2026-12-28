/* SPDX-License-Identifier: GPL-3.0-only */

/* A script's glyph outlines, read from its asset the first time text in the
 * script shows and kept. tools/make_outlines.py gives the layout. */

#pragma once

#include "rv_api.h"

enum { OUTLINE_MAX_POINTS = 64, OUTLINE_MAX_CONTOURS = 8 };

struct outline_point {
    int32_t x, y;
};

/* A glyph scaled to 26.6 pixels, its origin at 0, 0. */
struct outline {
    int16_t contour_count, point_count;
    int32_t advance;
    int16_t contours[OUTLINE_MAX_CONTOURS]; /* each contour's last point */
    struct outline_point points[OUTLINE_MAX_POINTS];
    uint8_t tags[OUTLINE_MAX_POINTS]; /* 1 on the curve, 0 a conic control */
};

/* Reads the outlines of script `script`; 1 when they are loaded. */
int outlines_load(rv_extension_handle self, int script);
/* Takes over the rv_alloc block `data` with the asset of script `script`, whose
 * outlines are not loaded. 0 for a damaged asset, whose block is freed. */
int outlines_keep(rv_extension_handle self, int script, uint8_t *data, uint32_t bytes);
int outlines_loaded(int script);
/* The glyph of `codepoint` in script `script`, or -1. */
int outlines_glyph(int script, uint32_t codepoint);
/* Scales glyph `glyph` of script `script` the way FreeType scales an unhinted
 * TrueType glyph, by 16.16 factors of its font units per em. 0 when the
 * glyph's data is damaged or too large. */
int outlines_scale(int script, int glyph, int32_t x_scale, int32_t y_scale,
                   struct outline *out);
/* The font units per em of script `script`'s outlines. */
unsigned outlines_units_per_em(int script);

/* FreeType's FT_MulFix and FT_DivFix: 16.16 fixed point, rounded. */
int32_t outlines_mul_fix(int32_t a, int32_t b);
int32_t outlines_div_fix(int32_t a, int32_t b);
