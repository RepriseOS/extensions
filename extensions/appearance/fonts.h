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
/* The Font setting's caption for `value`: the missing-font note, else NULL
 * for font_captions. */
const char *fonts_caption(const struct rv_context *ctx, uint32_t value);

/* The fonts the session draws with at load: theme `id`'s while `theme_font`
 * is set, else Helvetica. Called before Apple opens a font file. */
void fonts_boot(const char *id, int theme_font);
/* Theme `id`'s fonts from the next font file open on, Helvetica for "". The
 * fallback faces close; the font hooks are bound while a theme's fonts draw.
 * The switch module closes Apple's fonts before and reopens them after. */
void fonts_use(const char *id);
/* The theme whose fonts draw, "" for Helvetica and for a theme font refused
 * after disk mode. */
const char *fonts_drawn(void);
/* The theme whose fonts the Font setting and the look on the screen ask for,
 * "" for Helvetica. */
const char *fonts_wanted(void);
/* Which of the theme's fonts replaces the font file at `path`: FONT_REGULAR
 * for Helvetica.ttf, FONT_BOLD for HelveticaBold.ttf, the name after the last
 * ':' or '/'; -1 for any other file. */
int fonts_file(const char *path);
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
