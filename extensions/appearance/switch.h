/* SPDX-License-Identifier: GPL-3.0-only */

/* The switch module: loaded by main for one switch, accent change, font
 * change or unload, it streams a pack into the resident bitmaps and restores
 * stock artwork from the firmware file. Its files reach the themed module's
 * catalog, style and tint code through that module's service table.
 *
 * A switch streams the pack's artwork straight into the firmware's resident
 * bitmaps and restores what the previous look changed from the firmware
 * file, reading only the bitmaps that need it and checking each against its
 * stock checksum, so nothing is staged in memory. A failure part way through
 * restores every bitmap either look touched and brings back the stock light
 * look; when that restore fails too, theming is off for the session.
 *
 * It also reopens Apple's Helvetica fonts on another font file while they are
 * in use (font_switch.c). */

#ifndef SWITCH_H
#define SWITCH_H
#include "services.h"

/* The themed module's table, fetched by the module's entry. NULL while no look has
 * been on: main loads this module for a font alone then. */
extern const struct themed_service *themed_module;

/* switch_service.fonts, fonts_begin, fonts_step and fonts_percent. */
int fonts_reopen(const char *id);
void fonts_begin(const char *id);
int fonts_step(void);
uint32_t fonts_percent(void);

#endif
