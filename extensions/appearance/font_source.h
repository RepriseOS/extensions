/* SPDX-License-Identifier: GPL-3.0-only */

/* The fonts that ship as assets of the extension, font-<id> and font-<id>-bold
 * for each id of RVT_FONT_FAMILIES. As a font source each is '@' and its id. */

#ifndef FONT_SOURCE_H
#define FONT_SOURCE_H
#include "rv_api.h"
#include "rvt.h"
#include <stdint.h>

struct section;

#define FONT_ONE(id) +1
enum { FONT_BUNDLED = RVT_FONT_FAMILIES(FONT_ONE) };
extern const char *const font_bundled[FONT_BUNDLED];

/* The bundled source of the font family a checked theme header names; NULL for
 * none and for a font this version lacks. */
const char *font_family(const uint8_t *header);
/* Opens font `font` (0 regular, 1 bold) of bundled source `source` and places
 * it in *file: the file is the caller's to close. 0 without the asset. A font
 * without a bold asset draws bold text in its regular one. The font's table
 * directory gives its size, and its checksum stands for the font. `buffer`
 * holds RVT_HEADER_MAX_BYTES. */
int font_asset(const char *source, uint32_t font, uint8_t *buffer, struct rv_file **file,
               struct section *place);

#endif
