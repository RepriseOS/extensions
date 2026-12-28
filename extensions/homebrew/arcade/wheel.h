/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once

#include <stdint.h>

#define WHEEL_CLICKS 96 /* a turn */

/* The engine's position, 0 to 95 clockwise from the top, for one of
 * eapp_wheel. InputWheel_ConvertPosition makes that one from the controller's:
 * (119 - position) * 8 / 3, of which it keeps eight bits. */
static inline int wheel_engine_position(uint8_t position)
{
    return (119 - (position * 3 + 7) / 8) % WHEEL_CLICKS;
}

/* The clicks from *last to `position`, the shorter way round and clockwise
 * positive. Either is -1 without a finger on the wheel; that is no motion. */
static inline int wheel_moved(int *last, int position)
{
    int clicks = 0;
    if (position >= 0 && *last >= 0) {
        clicks = position - *last;
        if (clicks > WHEEL_CLICKS / 2)
            clicks -= WHEEL_CLICKS;
        else if (clicks < -WHEEL_CLICKS / 2)
            clicks += WHEEL_CLICKS;
    }
    *last = position;
    return clicks;
}
