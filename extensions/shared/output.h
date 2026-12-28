/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once

#include "dsp.h"

/* Pump task. AudioOutputQueue_Write advances the producer by exactly four
 * bytes per frame, even across a ring wrap. A pause, a read underrun and a
 * gapless track change can all leave this sequence intact. A rebuilt queue
 * discards the old sequence, including any delayed audio in the effects. */
struct output_cursor {
    uint32_t expected;
};

static inline uint32_t output_write(void)
{
    return RV_FIELD(AudioOutputQueue, AudioOutputQueue_write, volatile uint32_t);
}

static inline int output_changed(const struct output_cursor *cursor)
{
    return cursor->expected && cursor->expected != output_write();
}

static inline void output_expect(struct output_cursor *cursor, uint32_t frames)
{
    uint32_t start = RV_FIELD(AudioOutputQueue, AudioOutputQueue_ring_start, volatile uint32_t);
    uint32_t size = RV_FIELD(AudioOutputQueue, AudioOutputQueue_ring_bytes, volatile uint32_t);
    uint32_t offset = output_write() - start;
    if (!start || offset >= size || frames >= size / 4) {
        cursor->expected = 0;
        return;
    }
    offset += frames * 4;
    cursor->expected = start + (offset >= size ? offset - size : offset);
}

static inline void output_begin(struct output_cursor *cursor, struct rv_effect *effect,
                                struct dsp_limiter *limiter, uint32_t frames)
{
    if (output_changed(cursor)) {
        /* Re-take the current settings with fresh filter and delay histories. */
        effect->rate = 0;
        effect->fade = (struct rv_fade){0};
        dsp_limiter_rest(limiter);
    }
    output_expect(cursor, frames);
}
