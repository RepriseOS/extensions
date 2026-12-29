/* SPDX-License-Identifier: GPL-3.0-only */

#ifndef PLAYBACK_QUEUE_H
#define PLAYBACK_QUEUE_H

#include "rv_api.h"
#include <stdint.h>

/* The queue as Up Next shows it: row 0 is the item after the current one, or the
 * first item when nothing plays. From the UI task. */

extern rv_extension_handle self;

/* 1 while the queue takes items. */
int queue_editable(void);
int queue_can_add(void);

/* The items after the current one. */
uint32_t queue_rows(void);

/* 1 when the rows may have changed since the last call. */
int queue_changed(void);

/* Title of the item at `row`, or its artist, into `out`. Empty for a missing row. */
void queue_text(uint32_t row, int artist, char *out, uint32_t capacity);

/* The item at `row` into `item`, a struct rv_media_item, which is not valid for a
 * missing row. */
void queue_item(uint32_t row, void *item);

/* Plays the item at `row`. The items before it stay in the list, so Previous goes
 * back through them. */
void queue_play(uint32_t row);

/* Notes the item a context menu opens on; 0 for a missing row. Playback can go on
 * while the menu is open, so the calls below find the item again. */
int queue_capture(int32_t row);

/* The noted item's media record, NULL once the item has left the queue. */
void *queue_record(void);

/* Moves the noted item by one row, or to the first or last row. */
enum queue_step { QUEUE_TOP, QUEUE_UP, QUEUE_DOWN, QUEUE_BOTTOM };

void queue_move(enum queue_step step);

void queue_remove(void);

#endif
