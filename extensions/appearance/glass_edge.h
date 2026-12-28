/* SPDX-License-Identifier: GPL-3.0-only */

/* The light and the shade along the edge of a pane, for glass.c and
 * glass_selection.c. */

#ifndef GLASS_EDGE_H
#define GLASS_EDGE_H

static inline int clip_to(int value, int low, int high)
{
    return value < low ? low : value > high ? high : value;
}

static inline int root(int value)
{
    int out = 0;
    for (int bit = 1 << 14; bit; bit >>= 1)
        if ((out + bit) * (out + bit) <= value)
            out += bit;
    return out;
}

/* One pixel of light, then a soft glow. `depth` is in 1/32 pixels from the outline. */
static inline int rim_at(int depth)
{
    return depth < 48 ? 255 - clip_to(depth - 16, 0, 32) * 215 / 32
                      : 40 - clip_to(depth - 48, 0, 96) * 40 / 96;
}

/* The edge of a lens is darker just inside its light. */
static inline int shade_at(int depth, int shade)
{
    int ring = depth < 40 ? 0 : clip_to(200 - depth, 0, 160) * 255 / 160;
    return 255 - ring * shade / 255;
}

/* How deep a point lies inside a corner of radius `round`, all in 1/32 pixels, negative
 * outside. (x, y) is its distance from the two edges. `far_x` and `far_y` get the
 * direction to the outline, with the length that is returned. */
static inline int corner_depth(int x, int y, int round, int *far_x, int *far_y,
                               int *far)
{
    if (x < round && y < round) {
        *far_x = round - x;
        *far_y = round - y;
        *far = root(*far_x * *far_x + *far_y * *far_y);
        return round - *far;
    }
    *far = 32;
    *far_x = x < y ? 32 : 0;
    *far_y = x < y ? 0 : 32;
    return x < y ? x : y;
}

#endif
