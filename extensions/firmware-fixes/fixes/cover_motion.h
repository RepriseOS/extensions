/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once

#include <stdint.h>

#include "cover_arrival.h"

/* The motion of a cover after a wheel step: a critically damped spring. Distances and
 * speeds are 16.16. A speed is the way a value would go in the time the spring takes
 * for one unit of phase, so it stays below the largest distance. */

/* Phase units in a second. A larger value makes the covers follow the wheel closer. */
#ifndef COVER_MOTION_RATE
#define COVER_MOTION_RATE 11
#endif

enum {
    COVER_MOTION_ONE = 1 << 16,
    /* 1/256 of the way is left here. */
    COVER_MOTION_END = 7 * COVER_MOTION_ONE + COVER_MOTION_ONE * 3 / 4,
};

struct cover_motion {
    int32_t value, speed;
};

/* e^-phase for a phase of 0 to 8, 2.30. */
static inline uint32_t cover_motion_decay(uint32_t phase)
{
    /* e^-n and e^-(n/8). */
    static const uint32_t whole[] = {1073741824, 395007542, 145315154, 53458458,
                                     19666268,   7234816,   2661540,   979126};
    static const uint32_t eighth[] = {1073741824, 947573834, 836230973, 737971244,
                                      651257337,  574732583, 507199724, 447602185};
    uint32_t f = phase & (COVER_MOTION_ONE / 8 - 1);
    /* 1 - f + f^2/2 - f^3/6, with f below 1/8. */
    uint32_t square = f * f >> 16;
    uint32_t cube = square * f >> 16;
    uint32_t rest = (1u << 30) - (f << 14) + (square << 13) - (cube << 14) / 6;
    uint64_t decay = (uint64_t)whole[phase >> 16] * eighth[phase >> 13 & 7] >> 30;
    return (uint32_t)(decay * rest >> 30);
}

/* The firmware's clock in milliseconds returns to 0 after this. */
#define COVER_MOTION_CLOCK_END (UINT32_MAX / 1000)

static inline uint32_t cover_motion_since(uint32_t start_ms, uint32_t ms)
{
    return ms >= start_ms ? ms - start_ms : ms + COVER_MOTION_CLOCK_END + 1 - start_ms;
}

/* The same speed, measured with another factor. */
static inline int32_t cover_motion_with_factor(int32_t speed, uint32_t from,
                                               uint32_t to)
{
    return from == to || !to ? speed : (int32_t)((int64_t)speed * from / to);
}

/* The phase after a time. `factor` is 16.16. */
static inline uint32_t cover_motion_phase(uint32_t ms, uint32_t factor)
{
    if (ms > 1000)
        return COVER_MOTION_END;
    uint32_t phase = (uint32_t)((uint64_t)(ms * COVER_MOTION_RATE) * factor / 1000);
    return phase < COVER_MOTION_END ? phase : COVER_MOTION_END;
}

static inline struct cover_motion cover_motion_at(int32_t from, int32_t to,
                                                  int32_t speed, uint32_t phase)
{
    if (phase >= COVER_MOTION_END)
        return (struct cover_motion){to, 0};
    int64_t decay = cover_motion_decay(phase);
    int64_t left = (int64_t)from - to;
    int64_t push = (left + speed) * (int64_t)phase >> 16;
    return (struct cover_motion){to + (int32_t)((left + push) * decay >> 30),
                                 (int32_t)((speed - push) * decay >> 30)};
}

/* The part of its way a cover that started at rest has gone, 16.16. */
static inline int32_t cover_motion_progress(uint32_t phase)
{
    return cover_progress(cover_motion_at(0, COVER_MOTION_ONE, 0, phase).value);
}
