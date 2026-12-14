/* SPDX-License-Identifier: GPL-3.0-only */

/* A script's glyph pack: regular and bold 4-bit coverage drawn at 18 pixels
 * per em, read from its asset on first use and kept. tools/pack_glyphs.py
 * gives the layout. */

#pragma once

#include "rv_api.h"

enum { GLYPH_PPEM = 18, GLYPH_MAX_PIXELS = GLYPH_PPEM * GLYPH_PPEM };

struct glyph {
    uint16_t codepoint;
    int8_t left, top;
    uint8_t width, height, advance;
    uint16_t pixels;
};

/* Reads the pack of script `script`; 1 when it is loaded. */
int glyph_pack_load(rv_extension_handle self, int script);
int glyph_pack_loaded(int script);
/* The glyph of `codepoint` in script `script`'s regular or bold face, or NULL. */
const struct glyph *glyph_pack_lookup(int script, uint32_t codepoint, int bold);
/* Writes the glyph's coverage, 0 to 15, row after row; 0 when `capacity` is
 * too small. */
int glyph_pack_unpack(int script, const struct glyph *glyph, int bold, uint8_t *out,
                      unsigned capacity);
