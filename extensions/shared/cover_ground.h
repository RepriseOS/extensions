/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef COVER_GROUND_H
#define COVER_GROUND_H

#include <stdint.h>

/* How Firmware Fixes draws Cover Flow, for extensions that draw there too. It paints the
 * background only where no cover hides it and keeps the depths in a form of its own.
 * Firmware Fixes gives this as its service. */

#define COVER_GROUND_EXTENSION "firmware-fixes"

enum { COVER_GROUND_ID = 0x32474743 /* "CGG2" */ };

enum { COVER_SOFTEST = 0x100 /* half a texel */ };

/* The rows of the tile with pixel x, y whose depth at x is below `least` or above
 * `most`, the first in bit 0. */
struct depth_rows {
    unsigned nearer, further;
};

/* Paints `count` tiles of 8 by 8 pixels side by side. */
typedef void cover_ground_fn(uint16_t *picture, int column, int row, int count);

struct cover_ground_service {
    uint32_t id;
    /* Before the covers of a frame are drawn. Returns 0 where the picture is cleared
     * already and the caller has to paint it at once. The first pixel of the picture
     * has the colour of the cleared background in both cases. */
    int (*paint_with)(cover_ground_fn *paint);
    /* Returns 1 during a frame whose depths have to be read and written with the
     * functions below, and 0 where the depth buffer holds them. */
    int (*has_depths)(void);
    uint16_t (*depth)(int x, int y);
    void (*set_depth)(int x, int y, uint16_t depth);
    struct depth_rows (*compare)(int x, int y, int32_t least, int32_t most);
    /* Pixels get the average of two texels from now on, the lower one `down` in 1/512
     * texel below the upper one, up to COVER_SOFTEST. 0 for the nearest texel alone.
     * Every GL picture follows it, so it goes back to 0 after a cover. */
    void (*soften)(int down);
};

#endif
