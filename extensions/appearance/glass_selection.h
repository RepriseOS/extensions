/* SPDX-License-Identifier: GPL-3.0-only */

/* The selection bar of a list as glass, in the rows module. */

#ifndef GLASS_SELECTION_H
#define GLASS_SELECTION_H
#include "glass.h"

/* An opaque pane on one colour. */
struct glass_selection {
    int width, height, radius;
    uint8_t under[3]; /* the list's colour */
    struct glass_look look;
};

/* Pixel (x, y) of the bar for a 32-bit layer. */
uint32_t glass_selection_color(const struct glass_selection *s, int x, int y);

#endif
