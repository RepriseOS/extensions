/* SPDX-License-Identifier: GPL-3.0-only */

#ifndef FONTS_H
#define FONTS_H
#include "rv_api.h"
#include "rvt.h"
#include <stdint.h>

/* A theme's fonts, in the order of the file's font sections: the one for
 * Helvetica, then Helvetica Bold. */
enum { FONT_REGULAR, FONT_BOLD, FONT_COUNT };

/* The Font setting: the theme's fonts, or Helvetica throughout. */
enum { FONT_THEME, FONT_HELVETICA };
extern const rv_text_id font_labels[2];
extern const rv_text_id font_captions[2];
/* The Font setting's caption for `value`: the restart and missing-font notes,
 * else NULL for font_captions. */
const char *fonts_caption(const struct rv_context *ctx, uint32_t value);

/* The fonts this session draws with: theme `id`'s while `theme_font` is set,
 * which binds the font hooks, else Helvetica. Called once, at load, before
 * Apple opens a font file. */
void fonts_boot(const char *id, int theme_font);
/* FontFile_Construct_FT_New_Face_call: (library, path, face index, face). */
uint32_t fonts_open_face(uint32_t library, uint32_t path, uint32_t index, uint32_t face,
                         const void *next);
/* The ScalableFont glyph slots: characters the theme's font lacks take
 * Helvetica's glyph. (font, character); (font, index, metrics out);
 * (font, unused, index, dest, stride). */
uint32_t fonts_glyph_index(uint32_t font, uint32_t character, const void *next);
uint32_t fonts_glyph_metrics(uint32_t font, uint32_t index, uint32_t out, const void *next);
uint32_t fonts_glyph_render(uint32_t font, uint32_t unused, uint32_t index, uint32_t dest,
                            const void *next, uint32_t stride);
/* System_PrepareDiskMode_FontCacheCloseAll_call. */
uint32_t fonts_close_all(const void *next);

#endif
