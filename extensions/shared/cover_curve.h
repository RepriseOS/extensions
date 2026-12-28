/* SPDX-License-Identifier: GPL-3.0-only */

/* The round corners Appearance gives the covers in space, for extensions that work on
 * the finished picture. Its service starts with this struct. An Appearance without it
 * has another first word there. */

#ifndef COVER_CURVE_H
#define COVER_CURVE_H
#include <stdint.h>

#define COVER_CURVE_EXTENSION "appearance"

enum {
    COVER_CURVE_ID = 0x32435643, /* "CVC2" */
    COVER_CURVE_SIDE = 128,      /* steps along the side of a cover */
    COVER_CURVE_POINTS = COVER_CURVE_SIDE / 2 + 1,
};

enum cover_tile_place { COVER_TILE_INSIDE, COVER_TILE_CUT, COVER_TILE_OUTSIDE };

/* The quad being drawn, a cover or its reflection. `draw` is the GL's function for the
 * pixels of a tile without the corners. A tile whose s and t stay further than `reach`
 * and `reach_down` from the ends of the picture has no part of a curve. */
struct cover_quad {
    void *draw;
    int32_t reach, reach_down;
    int both_ends; /* 0 where only the start of t has corners */
    /* Where a tile of an upright quad lies. `s` and `t` each have a value at the left
     * side, its step down a pixel, and both for the right side. In a tile that is cut
     * `shown`, a byte to a row with the leftmost pixel in bit 0, loses the pixels
     * outside the curve. `kept` gets those of the rest that hide what lies behind. */
    enum cover_tile_place (*cut)(const int32_t s[4], const int32_t t[4],
                                 const uint16_t *color, uint8_t shown[8],
                                 uint8_t kept[8]);
    /* After the pixels of a cut tile at x, y are drawn. `depth` is that of a row. */
    void (*cut_drawn)(const void *tile, int x, int y, const uint16_t depth[8]);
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
    /* NULL for a quad without round corners. */
    const struct cover_quad *(*quad)(void);
};

#endif
