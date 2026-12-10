/* SPDX-License-Identifier: GPL-3.0-only */

#ifndef IPODOSMODS_NATIVE_GLYPHS_H
#define IPODOSMODS_NATIVE_GLYPHS_H

#include <stdint.h>

enum { ATLAS_INDEX = 0x6000, ATLAS_BOLD_INDEX = 0x6100 };

uint32_t rtl_atlas_index(const void *font, uint32_t codepoint);

uint32_t native_glyph_index(uint32_t font, uint32_t codepoint, const void *next);
uint32_t native_glyph_metrics(uint32_t font, uint32_t index, uint32_t output,
                              const void *next);
int native_glyph_render(void *font, uint32_t flags, uint32_t index,
                        uint8_t *destination, unsigned stride);

#endif
