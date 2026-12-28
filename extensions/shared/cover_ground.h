/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef COVER_GROUND_H
#define COVER_GROUND_H

#include <stdint.h>

/* The background of Cover Flow, painted by Firmware Fixes only where no cover hides it.
 * Firmware Fixes gives this as its service. */

#define COVER_GROUND_EXTENSION "firmware-fixes"

enum { COVER_GROUND_ID = 0x31474743 /* "CGG1" */ };

/* Paints `count` tiles of 8 by 8 pixels side by side. */
typedef void cover_ground_fn(uint16_t *picture, int column, int row, int count);

struct cover_ground_service {
    uint32_t id;
    /* Before the covers of a frame are drawn. Returns 0 where the picture is cleared
     * already and the caller has to paint it at once. The first pixel of the picture
     * has the colour of the cleared background in both cases. */
    int (*paint_with)(cover_ground_fn *paint);
    /* Returns 1 during a frame whose depths have to be read and written with the two
     * functions below, and 0 where the depth buffer holds them. */
    int (*has_depths)(void);
    uint16_t (*depth)(int x, int y);
    void (*set_depth)(int x, int y, uint16_t depth);
};

#endif
