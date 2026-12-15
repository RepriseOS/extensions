/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include <stdint.h>

struct wheel_state {
    uint32_t position, contact, last;
    int remainder;
};

static inline int wheel_turn(struct wheel_state *wheel, uint32_t position,
                             uint32_t contact, uint32_t now, int busy)
{
    /* The counter is cumulative, in 96ths of a turn. RVX menu deltas accelerate. */
    int delta = (int32_t)(position - wheel->position);
    int reset = wheel->contact != contact || now - wheel->last > 400000;
    wheel->position = position;
    wheel->contact = contact;
    wheel->last = now;
    if (busy) {
        wheel->remainder = 0;
        return 0;
    }
    if (reset || (delta < 0 && wheel->remainder > 0) ||
        (delta > 0 && wheel->remainder < 0))
        wheel->remainder = 0;
    wheel->remainder += delta;
    if (wheel->remainder > -12 && wheel->remainder < 12)
        return 0;
    wheel->remainder = 0;
    return delta < 0 ? -1 : 1;
}
