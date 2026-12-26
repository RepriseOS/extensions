/* SPDX-License-Identifier: GPL-3.0-only */

/* The round corners Appearance gives the covers in space, for extensions that work on
 * the finished picture. Its service starts with this struct. An Appearance without it
 * has another first word there. */

#ifndef COVER_CURVE_H
#define COVER_CURVE_H
#include <stdint.h>

#define COVER_CURVE_EXTENSION "appearance"

enum {
    COVER_CURVE_ID = 0x31435643, /* "CVC1" */
    COVER_CURVE_SIDE = 128,      /* steps along the side of a cover */
    COVER_CURVE_POINTS = COVER_CURVE_SIDE / 2 + 1,
};

struct cover_curve_service {
    uint32_t id;
    /* How far the curve lies below the upper edge, in 1/65536 of the cover's height, at
     * each step from the side to the middle. It is that of the cover drawn last, NULL
     * for square corners. The values stay until the next cover is drawn with another
     * radius. */
    const uint16_t *(*drops)(void);
    /* Blends the pixels on the curves once all covers are drawn. Work on the finished
     * picture comes after it. */
    void (*blend)(void);
};

#endif
