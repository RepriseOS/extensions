/* SPDX-License-Identifier: GPL-3.0-only */

#ifndef LIST_ROWS_H
#define LIST_ROWS_H
#include "rv_api.h"

/* The shape of the selection bar in lists, and of the bar in Now Playing and
 * the video player. The setting is Theme (what the look says; stock is square),
 * Square, Rounded or Pill. */
enum { BAR_THEME, BAR_SQUARE, BAR_ROUNDED, BAR_PILL, BARS };

extern const rv_text_id selection_bar_labels[BARS];
extern const rv_text_id selection_bar_captions[BARS];
void list_rows_set(int choice);
/* Brings the lists to the shape the setting and the look ask for. */
void list_rows_follow(void);
/* Gives the lists Apple's rows back; the hooks go with the module. */
void list_rows_restore(void);

#endif
