/* SPDX-License-Identifier: GPL-3.0-only */

#ifndef LIST_ROWS_H
#define LIST_ROWS_H
#include "rv_api.h"
#include <stdint.h>

/* The shape of the selection bar in lists, and of the bar in Now Playing and
 * the video player. The setting is Theme (what the look says; stock is square),
 * Square, Rounded or Pill. */
enum { BAR_THEME, BAR_SQUARE, BAR_ROUNDED, BAR_PILL, BARS };

extern const rv_text_id selection_bar_labels[BARS];
extern const rv_text_id selection_bar_captions[BARS];
/* The caption of the setting while its module did not load, or NULL. */
const char *selection_bar_trouble(const struct rv_context *ctx, uint32_t value);
void list_rows_set(int choice);

/* The largest curve of the bar in tall rows, and where the pictures in them start. */
enum { ROWS_TALL_RADIUS_MAX = 10, ROWS_PICTURE_INSET = 4 };

/* Brings the lists and the playback bar to the shape the setting and the look ask
 * for. */
void list_rows_follow(void);
/* Gives the lists Apple's rows back. */
void list_rows_restore(void);

/* The rows module, as rows_service describes. */
void rows_shape(int radius, int pictures, const uint8_t *glass);
void rows_restore(void);
/* Rounds the bar of Now Playing and of the video player while there is a radius. */
void playback_bar_shape(int radius);

#endif
