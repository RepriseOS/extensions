/* SPDX-License-Identifier: GPL-3.0-only */

/* The card an album opens as: its cover grows out of the grid and fades to the
 * album's tracks. The grid draws itself dimmed around it. */

#ifndef COVER_GRID_CARD_H
#define COVER_GRID_CARD_H
#include "rv_api.h"
#include <stdint.h>

/* What the grid does after the card saw an input. */
enum card_result {
    CARD_IGNORED, /* the system handles it */
    CARD_CONSUMED,
    CARD_PLAY, /* card_track() plays */
    CARD_MENU, /* the song menu for card_track() */
};

/* Opens the album whose lifted cover is at (x, y) in a canvas of `width` by
 * `height`. The browser has the album selected. */
void card_open(rv_extension_handle self, void *model, int album, int x, int y,
               int width, int height);
/* The grid's: the 128 px RGB565 cover of an album into `out`, or with
 * `placeholder` Apple's note while it has none. 0 without either. */
int grid_copy_cover(int album, uint8_t *out, int placeholder);
/* The card is on screen, moving or not. */
int card_shown(void);
/* The album whose cell is empty while its cover is the card. */
int card_album(void);
int card_track(void);

enum card_result card_input(const struct rv_input *in);
/* Before anything else of the canvas is drawn. */
void card_prepare(const struct rv_rect *clip);
void card_draw(const struct rv_rect *clip);
/* The card and its edge hide all of the rectangle. */
int card_hides(int x, int y, int width, int height);
/* The up to four parts of `clip` outside the card and its edge; `clip` itself
 * without a card. Returns their number. */
int card_around(const struct rv_rect *clip, struct rv_rect *parts);

/* The part of 256 of its brightness the grid around the card keeps. */
uint32_t card_keep(void);
rv_color card_dimmed(rv_color color);
/* The part of `distance` that the caption strip has left the screen by. */
int card_slid(int distance);

/* Another screen covers the card, or it shows again. */
void card_covered(void);
void card_uncovered(void);
/* Once a second while the card shows: the mark of the playing track. */
void card_tick(void);
/* Closes without an animation and frees what the card holds. */
void card_release(void);

#endif
