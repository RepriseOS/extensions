/* SPDX-License-Identifier: GPL-3.0-only */

#ifndef BATTERY_PERCENTAGE_PERCENT_H
#define BATTERY_PERCENTAGE_PERCENT_H

#include <stdint.h>

enum { BATTERY_ICON_GAP = 3 };

#define BATTERY_DARK_BAR_STOCK_TEXT 0xffd3d3d3u

/* Formats 0..100 with an optional % suffix. Invalid values produce empty text. */
void battery_percent_format(int percent, int show_symbol, char out[8]);

/* Convert black-on-white BGRA to coverage. edges holds count + 1 x positions.
 * Return the ink height, or zero to retry if any glyph is missing. */
int battery_glyph_mask(const uint8_t *bgra, uint8_t *mask, int width, int height,
                       const uint8_t *edges, unsigned count, int *top);

int battery_percent_engraved(uint32_t view_id, uint32_t background);

/* Computes the baseline Y inside a `view_h`-tall box so ink of height `ink_h`
 * whose top sits `cap_above` pixels above the baseline is vertically centred. */
int battery_percent_baseline(int view_h, int ink_h, int cap_above);

/* Intersects `dst` with `clip` in place (`top, left, bottom, right`).
 * Returns 1 when the resulting rect is non-empty. */
int battery_percent_intersect_rect(int32_t dst[4], const int32_t clip[4]);

/* Picks a readable text colour for a dark status bar (`NowPlaying_StatusBar_Image`).
 * Returns stock light grey on dark bars; if a custom theme replaced the bar
 * with light artwork, picks whichever of `text_color` or `bg_color` contrasts
 * more with the artwork behind the percentage. */
uint32_t battery_percent_dark_bar_color(const uint8_t *bmap, uint32_t text_color,
                                        uint32_t bg_color);

#endif
