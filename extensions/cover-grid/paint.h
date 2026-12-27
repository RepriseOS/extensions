/* SPDX-License-Identifier: GPL-3.0-only */

/* Drawing shared by the grid and the card. */

#ifndef COVER_GRID_PAINT_H
#define COVER_GRID_PAINT_H
#include "rv_api.h"
#include <stdint.h>

const uint8_t *stock_bitmap(uint32_t id);
int bmap_width(const uint8_t *bmap);
int bmap_height(const uint8_t *bmap);

/* The two rectangles overlap. */
int meets(const struct rv_rect *clip, int x, int y, int width, int height);
/* All of the rectangle is inside `clip`. */
int rect_inside(const struct rv_rect *clip, int x, int y, int width, int height);
void fill(int x, int y, int width, int height, rv_color color);
/* A rectangle's outline `thickness` px wide, inside it. */
void frame(int x, int y, int width, int height, int thickness, rv_color color);
/* GRID_SHADOW px of shadow around a rectangle, a pixel lower than it. */
void shadow(int x, int y, int width, int height);

/* Pictures go to the screen as opaque 32-bit strips: Apple draws one of those
 * three times as fast as an RGB565 picture. `strip` gives the pixels of one of
 * `width` by `rows`, at most STRIP_PIXELS of them, and strip_draw draws it. */
enum { STRIP_PIXELS = 2048 };

uint32_t *strip(int width, int rows);
void strip_draw(int x, int y, int rows);
/* RGB565 pixels into a strip, at keep/256 of their brightness. */
void strip_fill(uint32_t *out, const uint16_t *in, int count, uint32_t keep);
/* A square RGB565 BMap of `side` px, its first `rows` rows, at keep/256 of its
 * brightness, and only the part inside `clip`. */
void draw_cover(const struct rv_rect *clip, int x, int y, const void *bmap, int side,
                int rows, uint32_t keep);

/* The stock scrollbar's thumb from y0 to y1, its right edge at `right`. */
void scrollbar_thumb(const struct rv_rect *clip, int right, int y0, int y1,
                     uint8_t alpha);
int scrollbar_width(void);

/* Like the stock lists, the scrollbar shows when its list scrolls, holds for
 * 1.5 s and fades over 0.5 s. Its opacity `ms` after the last scroll. */
enum { SCROLLBAR_HOLD_MS = 1500, SCROLLBAR_FADE_MS = 500, SCROLLBAR_TICK_MS = 50 };

uint32_t scrollbar_alpha(uint32_t ms);
/* The rows of the thumb's two caps, 0 when its art is missing. */
int scrollbar_caps(void);

/* A text too long for its place holds, scrolls by a pixel each tick and starts
 * over after a gap: the caption, and the title of the selected track. */
enum { MARQUEE_TICK_MS = 40, MARQUEE_HOLD_TICKS = 25, MARQUEE_GAP = 40 };

#endif
