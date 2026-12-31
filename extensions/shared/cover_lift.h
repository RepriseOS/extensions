/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef COVER_LIFT_H
#define COVER_LIFT_H

#include <stdint.h>

/* The glow in the reflections of Cover Flow. Album Glow gives this as its service, and
 * Firmware Fixes adds the glow while it draws a tile. */

#define COVER_LIFT_EXTENSION "album-glow"

enum { COVER_LIFT_ID = 0x31474c43 /* "CLG1" */ };

struct cover_lift_service {
    uint32_t id;
    void *draw; /* the GL's draw function while a reflection is drawn with glow */
    /* What two pixels side by side get added in each row of the tile at `color`. `t` is
     * the place in the picture at the left side, its step down a pixel, and both for
     * the right side. Returns 0 where it is nothing. */
    int (*lift)(const uint16_t *color, const int32_t t[4], uint32_t rows[8]);
};

#endif
