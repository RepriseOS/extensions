/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once

#include <stdint.h>

/* The engine's font, found before the engine's own header of this name so that
 * the engine and text.c share the copy in font.c. */
extern const int textfont_count;
extern const uint16_t textfont_cp[];
extern const uint8_t textfont_glyph[][13]; /* the advance, then 12 rows */
#define TEXTFONT_CORE textfont_count
