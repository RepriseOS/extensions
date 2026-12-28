/* SPDX-License-Identifier: GPL-3.0-only */

/* The box with the letter or the year. */

#ifndef COVER_FLOW_QUICK_SCROLL_BOX_H
#define COVER_FLOW_QUICK_SCROLL_BOX_H
#include <stdint.h>

enum { SCREEN_WIDTH = 320, SCREEN_HEIGHT = 240 };

/* Draws the box for `label`, see labels.h, into an RGB565 picture of the screen's size.
 * Without memory the picture stays as it is. */
void box_draw(uint16_t *picture, uint32_t label);

/* Frees what box_draw keeps from picture to picture. */
void box_free(void);

#endif
