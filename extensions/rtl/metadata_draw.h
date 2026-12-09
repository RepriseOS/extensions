/* SPDX-License-Identifier: GPL-3.0-only */

#ifndef IPODOSMODS_METADATA_DRAW_H
#define IPODOSMODS_METADATA_DRAW_H

#include "rv_api.h"

enum { HEBREW_FIRST = 0x0590, HEBREW_LAST = 0x05ff, HEBREW_MAX_PIXELS = 18 * 18 };

struct glyph {
    uint16_t codepoint;
    int8_t left, top;
    uint8_t width, height, advance;
    uint16_t pixels;
};

int metadata_load_hebrew(rv_extension_handle self);
const struct glyph *hebrew_glyph_lookup(uint32_t codepoint, int bold);
int hebrew_glyph_unpack(const struct glyph *glyph, int bold, uint8_t *out,
                        unsigned capacity);

#endif
