/* SPDX-License-Identifier: GPL-3.0-only */

#ifndef FONTS_H
#define FONTS_H
#include "font_folder.h"
#include "font_source.h"
#include "rv_api.h"
#include "rvt.h"
#include <stdint.h>

/* A source's fonts, in the order of a theme file's font sections: the one for
 * Helvetica, then Helvetica Bold. */
enum { FONT_REGULAR, FONT_BOLD, FONT_COUNT };

/* The Font setting: the theme's fonts, Helvetica throughout, a font that
 * ships with the extension, font_bundled from FONT_FIRST_BUNDLED on, or one of
 * the listener's from FONT_OWN on. */
enum { FONT_THEME, FONT_HELVETICA, FONT_FIRST_BUNDLED };

_Static_assert(FONT_OWN == FONT_FIRST_BUNDLED + FONT_BUNDLED,
               "follows the bundled fonts");

extern const rv_text_id font_labels[FONT_CHOICES];
/* The names of the listener's fonts; NULL for the other values. */
const char *fonts_label(const struct rv_context *ctx, uint32_t value);
int fonts_available(const struct rv_context *ctx, uint32_t value);
/* The Font setting's caption for `value`: what it draws, a failed change, a
 * font that did not open or a theme without one. */
const char *fonts_caption(const struct rv_context *ctx, uint32_t value);

/* The Font setting changed, or all of them were read or reset. A listed font of
 * the folder becomes the chosen one; one the iPod cannot use puts the setting
 * back. */
void fonts_chosen(void);
/* The font the Font setting names draws at load. A theme's font comes with the look at
 * load. Both are called before Apple opens a font file. */
void fonts_boot(void);
/* Loads what drawing with source `id` needs: the fonts module, and the themed one
 * for a theme's font. "" needs neither. 0 without the memory. */
int fonts_ready(const char *id);
/* The fonts of source `id` from the next font file open on: a theme's id, a
 * source of font_source.h, or "" for Helvetica. Without the fonts module Helvetica
 * draws. The font hooks are bound for a source. The switch module closes Apple's
 * fonts before and reopens them after. */
void fonts_use(const char *id);
/* Whether the fonts of source `id` draw, "" for Helvetica. 0 for every id once
 * a font file opened on another font after disk mode: its letters can be wrong
 * until the fonts reopen. */
int fonts_drawn(const char *id);
/* Whether a source's fonts were asked for: an open font may read through this
 * extension's code. */
int fonts_streamed(void);
/* The fonts may close and reopen: they are open, and the glyph pass after a
 * library load is done. In disk mode they are closed. Before Apple makes its
 * first font there is nothing to wait for. */
int fonts_settled(void);
/* The source whose fonts the Font setting and the look on the screen ask for,
 * "" for Helvetica. */
const char *fonts_wanted(void);
/* Which of the source's fonts replaces the font file at `path`: FONT_REGULAR
 * for Helvetica.ttf, FONT_BOLD for HelveticaBold.ttf, the name after the last
 * ':' or '/'; -1 for any other file. */
int fonts_file(const char *path);

/* The chosen font of the folder from its setting, at load and after a reset. */
void font_own_load(void);
/* The Font screen opened, which reads the folder a file at a time and then
 * refreshes the screen, and closed. A closed screen reads its rows once more as
 * it slides out: the list goes a while after. */
void font_folder_opened(const struct rv_context *ctx);
void font_folder_released(const struct rv_context *ctx);
/* The list goes now: the files may have changed. */
void font_folder_drop(void);
/* Another font of the folder is the chosen one: an open screen lists them anew. */
void font_folder_restart(void);

/* In the fonts module, for fonts_service: */

void fonts_module_use(const char *id);
int fonts_module_drawn(const char *id);
int fonts_module_streamed(void);
int fonts_module_missing(const char *id);
int fonts_module_hold(const char *id, int font, void (*ready)(void));
void fonts_module_release(void);
/* FontFile_Construct_FT_New_Face_call: (library, path, face index, face). */
uint32_t fonts_open_face(uint32_t library, uint32_t path, uint32_t index, uint32_t face,
                         const void *next);
/* The ScalableFont glyph slots: characters the theme's font lacks take
 * Helvetica's glyph. (font, character); (font, index, metrics out);
 * (font, unused, index, dest, stride). */
uint32_t fonts_glyph_index(uint32_t font, uint32_t character, const void *next);
uint32_t fonts_glyph_metrics(uint32_t font, uint32_t index, uint32_t out,
                             const void *next);
uint32_t fonts_glyph_render(uint32_t font, uint32_t unused, uint32_t index,
                            uint32_t dest, const void *next, uint32_t stride);

#endif
