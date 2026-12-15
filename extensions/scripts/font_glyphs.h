/* SPDX-License-Identifier: GPL-3.0-only */

/* The filters on Apple's scalable font methods. A character the font lacks
 * maps to a glyph index of its script. Its metrics and coverage come from
 * the script's outline, scaled to the font's size and drawn by FreeType's
 * smooth rasterizer. A bold font gets the outline emboldened. */

#pragma once

#include "rv_api.h"

/* The script glyph index of `codepoint` in `font`, or 0. */
uint32_t font_glyph_index(const void *font, uint32_t codepoint);

/* Draws script glyph `index` at `font`'s size: 1 drawn, 0 when it cannot be
 * drawn, -1 for an index outside the scripts. */
int font_glyph_render(const void *font, uint32_t index, uint8_t *dest, unsigned stride);

uint32_t font_glyphs_index(uint32_t font, uint32_t codepoint, const void *next);
uint32_t font_glyphs_metrics(uint32_t font, uint32_t index, uint32_t out,
                             const void *next);
uint32_t font_glyphs_render(uint32_t font, uint32_t unused, uint32_t index,
                            uint32_t dest, const void *next, uint32_t stride);
