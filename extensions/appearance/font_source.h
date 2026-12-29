/* SPDX-License-Identifier: GPL-3.0-only */

/* Fonts outside theme files, each by a source: '@' and an id of
 * RVT_FONT_FAMILIES for a font that ships as the assets font-<id> and
 * font-<id>-bold, or "/<regular file>/<bold file>" for files in
 * /Reprise/Fonts/, with nothing after the second '/' without a bold one. */

#ifndef FONT_SOURCE_H
#define FONT_SOURCE_H
#include "rv_api.h"
#include "rvt.h"
#include <stdint.h>

struct section;

/* The folder of the listener's fonts under /Reprise/, a file name in it and a
 * source of two, each with its NUL. */
#define FONT_FOLDER "content:Fonts"
#define FONT_FILE_NAME_BYTES 96
#define FONT_SOURCE_BYTES (2 * FONT_FILE_NAME_BYTES + 1)
_Static_assert(FONT_SOURCE_BYTES > RVT_ID_BYTES, "holds a theme's id");

static inline uint32_t be16(const uint8_t *p)
{
    return (uint32_t)p[0] << 8 | p[1];
}

static inline uint32_t be32(const uint8_t *p)
{
    return be16(p) << 16 | be16(p + 2);
}

#define FONT_ONE(id) +1

enum { FONT_BUNDLED = RVT_FONT_FAMILIES(FONT_ONE) };

extern const char *const font_bundled[FONT_BUNDLED];

/* Opens the font `font` (0 regular, 1 bold) of `source`, a theme's id or a
 * source of this header, and places it in *file: the file is the caller's to
 * close. A theme that names a font family has that font. 0
 * without the theme or the font. A source of this header without a bold font
 * has its regular one there, and its checksum is the table directory's. */
int theme_font(const char *source, uint32_t font, struct rv_file **file,
               struct section *place);
/* Opens the first `length` bytes of `name` as a file of the font folder. */
int font_folder_open(const char *name, uint32_t length, struct rv_file **file);
/* Reads the table directory of font file `file` into `buffer`, which holds
 * RVT_HEADER_MAX_BYTES, and places the font: its size is where its last table
 * ends, its checksum the directory's, which has one for each table. 0 for a
 * directory that does not fit, for a font above RVT_FONT_MAX and for a file
 * that ends before the font does: FreeType opens one and lacks letters. */
int font_place_whole(struct rv_file *file, uint8_t *buffer, struct section *place);

#endif
