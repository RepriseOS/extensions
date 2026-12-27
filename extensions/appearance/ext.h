/* SPDX-License-Identifier: GPL-3.0-only */

#ifndef EXT_H
#define EXT_H
#include "rv_api.h"
#include <stdint.h>

/* This extension's handle, set by each module's entry. */
extern rv_extension_handle self;

/* The settings. KEY_AVAILABLE shows the Appearance row: on from load until a
 * failed restore turns theming off for the session. */
enum {
    KEY_THEME = 1,         /* string: the theme id, empty for Classic */
    KEY_DARK,              /* choice: Auto, On, Off */
    KEY_ACCENT,            /* choice */
    KEY_MENU_COVERS,       /* choice: Theme, On, Off */
    KEY_AVAILABLE,         /* bool without a row */
    KEY_NOW_PLAYING_COVER, /* choice: Theme, Tilted, Flat */
    KEY_FONT,              /* choice: font_labels in fonts.h */
    KEY_FONT_FILES,        /* blob: the chosen font of the folder, font_folder.c */
    KEY_MENU_LAYOUT,       /* choice: Theme, Split, Full */
    KEY_SELECTION_BAR,     /* choice: Theme, Square, Rounded, Pill */
    KEY_COVER_CORNERS,     /* choice: Theme, Square, Rounded */
    KEY_GLASS,             /* choice: Theme, On, Off */

    /* A range of settings each for the choices of the themes that are not on,
     * choices.c. */
    KEY_CHOICES = 0x4000,      /* blobs: the choices */
    KEY_CHOICES_FONT = 0x8000, /* blobs: KEY_FONT_FILES */
};

/* The manual module that streams a switch, by its index in the manifest. */
#define SWITCH_MODULE 1

/* Exactly `bytes` of `file` into `out`. */
static inline int read_exact(struct rv_file *file, void *out, uint32_t bytes)
{
    uint32_t got = 0;
    return rv_file_read(self, file, out, bytes, &got) == RV_OK && got == bytes;
}

#endif
