/* SPDX-License-Identifier: GPL-3.0-only */

/* The listener's own fonts: TrueType and OpenType files in /Reprise/Fonts/.
 * The Font screen lists them by family. The chosen one is kept by its file
 * names, so it draws from load on without a look at the folder. */

#ifndef FONT_FOLDER_H
#define FONT_FOLDER_H
#include "font_source.h"
#include "rv_api.h"
#include <stdint.h>

/* Values of the Font setting after the bundled fonts: the chosen font of the
 * folder, then the others while the Font screen lists them. The setting never
 * rests on one of those. */
enum {
    FONT_OWN = 2 + FONT_BUNDLED,
    FONT_FOUND,
    FONTS_LISTED = 64,
    FONT_CHOICES = FONT_FOUND + FONTS_LISTED
};

/* The chosen font from its setting, at load and after a reset. */
void font_own_load(void);
/* Its source for font_folder_font, "" for none. */
const char *font_own_source(void);
/* Another font was chosen: none of the folder is. */
void font_own_forget(void);

/* Whether value `value` from FONT_OWN on is a font. From FONT_FOUND on none is
 * until the folder is read. */
int font_folder_has(uint32_t value);
/* Its family, or the file name of a font the iPod cannot use. */
const char *font_folder_name(uint32_t value);
int font_folder_usable(uint32_t value);
/* Keeps the listed font `value` as the chosen one; 0 when it cannot be used
 * or kept. */
int font_folder_choose(uint32_t value);

/* The family of the font at `offset` of `file` in `out`, which holds
 * RVT_NAME_BYTES; 0 without one. `buffer` holds RVT_HEADER_MAX_BYTES. */
int font_family_read(struct rv_file *file, uint32_t offset, uint8_t *buffer, char *out);

/* The Font screen opened, which reads the folder a file at a time and then
 * refreshes the screen, and closed. A closed screen reads its rows once more as
 * it slides out: the list goes a while after. */
void font_folder_opened(const struct rv_context *ctx);
void font_folder_released(const struct rv_context *ctx);
/* The list goes now: the files may have changed. */
void font_folder_drop(void);
/* Another font of the folder is the chosen one: an open screen lists them anew. */
void font_folder_restart(void);

#endif
