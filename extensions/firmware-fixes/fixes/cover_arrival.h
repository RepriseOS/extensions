/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once

#include <stdint.h>

/* The part of its way a cover has gone, 16.16, for the part in the firmware. Both start
 * at 0. This one ends where 1/256 is left in the firmware. */
static inline int32_t cover_progress(int32_t gone)
{
    enum { WHOLE_WAY = 1 << 16, LEFT_OUT = WHOLE_WAY / 256 };

    int32_t left = WHOLE_WAY - gone - LEFT_OUT;
    if (left <= 0)
        return WHOLE_WAY;
    /* left / 255, exact below WHOLE_WAY - 1 */
    return WHOLE_WAY - left - ((left + 1 + (left >> 8)) >> 8);
}
