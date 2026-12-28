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

/* folder_service, see services.h. */
void font_folder_read(void (*done)(void));
void font_folder_forget(void);
const char *font_folder_family(uint32_t at, int *usable);
int font_folder_take(uint32_t at, char *name, char *source);
int font_folder_find(const char *own, char *source);
int font_theme_name(const char *id, char *out, const char **family);

#endif
