/* SPDX-License-Identifier: GPL-3.0-only */

#include "glass_selection.h"
#include "glass_edge.h"

/* a and b by `part` of 255. */
static int between(int a, int b, int part)
{
    return a + (b - a) * part / 255;
}

/* How deep a pixel lies inside a rounded rectangle, in 1/32 pixels, negative outside,
 * and how far its nearest edge faces up or down, of 256. */
static int depth_of(const struct glass_selection *s, int x, int y, int *up)
{
    int dx, dy, far;
    x = x < s->width - 1 - x ? x : s->width - 1 - x;
    y = y < s->height - 1 - y ? y : s->height - 1 - y;
    int depth = corner_depth(32 * x + 16, 32 * y + 16, 32 * s->radius, &dx, &dy, &far);
    *up = far ? 256 * dy / far : 0;
    return depth;
}

uint32_t glass_selection_color(const struct glass_selection *s, int x, int y)
{
    const struct glass_look *look = &s->look;
    int up;
    int depth = depth_of(s, x, y, &up), cover = clip_to(depth + 16, 0, 32) * 255 / 32;
    int below = 2 * y >= s->height;
    int tint =
        look->tint_top + (look->tint_bottom - look->tint_top) * y / (s->height - 1);
    int light = (look->light_side * (256 - up) +
                 (below ? look->light_bottom : look->light_top) * up) /
                256 * rim_at(depth) / 255;
    int shade = shade_at(depth, look->shade);
    uint32_t color = 0xff;
    for (int c = 0; c < 3; c++) {
        int bar = between(s->under[c], look->tint[c], tint) * shade / 255;
        color = color << 8 |
                (uint32_t)between(s->under[c], between(bar, 255, light), cover);
    }
    return color;
}
