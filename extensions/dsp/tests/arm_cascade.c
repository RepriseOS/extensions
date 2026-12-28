/* SPDX-License-Identifier: GPL-3.0-only */

#include "dsp.h"

void reference_run(struct dsp_stage *, unsigned int, const int16_t *, int32_t *,
                   uint32_t);

void reference_limiter_run(struct dsp_limiter *, const int32_t *, int16_t *, uint32_t);

static struct dsp_stage reference[3], optimized[3];
static struct dsp_limiter reference_limiter, optimized_limiter;
static uint32_t seed = 43;

static uint32_t random_word(void)
{
    seed = seed * 1664525u + 1013904223u;
    return seed;
}

/* Calls of 0 to 64 frames: quiet ones, with single samples at and over full
 * scale, and with long pauses that let the cut return to 0. */
static int limiter_differs(void)
{
    unsigned int released = 0;
    for (unsigned int call = 0; call < 20000; call++) {
        int32_t input[128], cut = optimized_limiter.cut;
        int16_t expected[128], actual[128];
        uint32_t frames = random_word() >> 16 & 63;
        frames += random_word() >> 31;
        for (unsigned int i = 0; i < 128; i++) {
            input[i] = (int32_t)random_word() >> 17;
            actual[i] = expected[i] = 0x1234;
        }
        if (call % 4000 < 40 && !(call & 3)) {
            static const int32_t edges[] = {32767, -32767, -32768, 32768};
            uint32_t at = random_word() >> 25, kind = random_word() >> 29;
            input[at] = kind < 4 ? edges[kind] : (int32_t)random_word() >> (kind * 2);
        }
        reference_limiter_run(&reference_limiter, input, expected, frames);
        dsp_limiter_run(&optimized_limiter, input, actual, frames);
        if (memcmp(expected, actual, sizeof expected) ||
            memcmp(&reference_limiter, &optimized_limiter, sizeof reference_limiter))
            return 2;
        released += cut && !optimized_limiter.cut;
    }
    return released ? 0 : 3;
}

int main(void)
{
    unsigned int clipped = 0;
    int differs = limiter_differs();
    if (differs)
        return differs;
    for (unsigned int trial = 0; trial < 64; trial++) {
        for (unsigned int stage = 0; stage < 3; stage++) {
            int32_t coefficients[5];
            for (unsigned int i = 0; i < 5; i++)
                coefficients[i] = (int32_t)(random_word() >> 3) - (1 << 28);
            dsp_stage_set(&reference[stage], coefficients);
            reference[stage].bypass = trial % 7 == stage;
        }
        dsp_cascade_rest(reference, 3);
        memcpy(optimized, reference, sizeof reference);

        for (unsigned int frames = 0; frames <= 64; frames++) {
            int16_t input[128];
            int32_t expected[128], actual[128];
            for (unsigned int i = 0; i < 128; i++) {
                input[i] = (int16_t)(random_word() >> 16);
                actual[i] = expected[i] = 0x12345678;
            }
            reference_run(reference, 3, input, expected, frames);
            dsp_cascade_run(optimized, 3, input, actual, frames);
            if (memcmp(expected, actual, sizeof expected) ||
                memcmp(reference, optimized, sizeof reference))
                return 1;
            for (unsigned int i = 0; i < 3; i++)
                for (unsigned int ch = 0; ch < 2; ch++) {
                    int32_t y = optimized[i].history[ch][2];
                    clipped += y == INT32_MIN || y == INT32_MAX;
                }
        }
    }
    return clipped == 0;
}
