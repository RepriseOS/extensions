/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include <stdint.h>

struct home_icon {
    uint32_t symbol;   /* the resource id of a square bitmap */
    uint8_t side;      /* its size */
    uint8_t left, top; /* its place in the picture of 119 x 119 */
    /* Tells the asset from other pictures: the alpha of its first four pixels is
     * mark, mark + 1, mark + 2 and mark + 3, small numbers that nobody sees. */
    uint8_t mark;
};

/* For a filter of RV_SITE_Settings_Property_slot, after rv_hook_next has found a
 * property of this type: draws the icon if *out is the asset that holds its place. */
void home_icon_draw(const struct home_icon *icon, uint32_t type, const uintptr_t *out);
