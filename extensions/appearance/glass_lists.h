/* SPDX-License-Identifier: GPL-3.0-only */

/* What glass_views.c and glass_lists.c share. */

#ifndef GLASS_LISTS_H
#define GLASS_LISTS_H
#include "glass.h"
#include "rv_api.h"

/* The pixels a view draws on, and the part of them to draw, both from the view's
 * corner. */
struct surface {
    uint8_t *pixels;
    int stride;
    struct glass_rect clip;
    struct glass_rect all; /* the bitmap, which can go on around the view */
};

int glass_surface(const void *view, const void *context, struct surface *s);
/* Whether glass_paint has its memory, asked before each call of it. */
int glass_ready(void);
/* Draws a pane, the bytes of an element, into an RGB565 picture. */
struct glass_rect glass_paint(uint16_t *picture, int width, int height, int across,
                              const struct glass_rect *at, const uint8_t *pane);
/* All of the hooks, or none; whether they are bound now. */
int glass_bind(const struct rv_hook *hooks, unsigned count, int bound, int wanted);

/* The panes over lists. Follow binds their hooks, and whether they are bound now. */
int glass_lists_follow(int wanted);
int glass_lists_hold(const void *view);

#endif
