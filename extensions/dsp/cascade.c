/* SPDX-License-Identifier: GPL-3.0-only */

/* The biquad cascade. Apple's EQ saturates to 16 bits after every stage, so a boost
 * clips before a later cut or the next stage's precut can undo it. This one
 * carries samples with nine fraction bits in 32, which leaves 42 dB of headroom
 * between stages, and leaves its output wide for the limiter. */

#include "dsp.h"

enum {
    HALF_STEP = 1 << 23, /* the error at rest, so the first output rounds */
};

void dsp_cascade_rest(struct dsp_stage *stages, unsigned int count)
{
    for (unsigned int i = 0; i < count; i++)
        for (unsigned int channel = 0; channel < 2; channel++) {
            for (unsigned int n = 0; n < 4; n++)
                stages[i].history[channel][n] = 0;
            stages[i].error[channel] = HALF_STEP;
        }
}

/* Direct form I. The 24 bits each output drops go into the next one (first-order
 * error feedback), so low-frequency poles do not amplify the rounding noise. */
#ifdef DSP_ARM_CASCADE
void dsp_cascade_channel(struct dsp_stage *stage, int32_t *samples, uint32_t frames,
                         unsigned int channel);
void dsp_cascade_widen(const int16_t *in, int32_t *out, uint32_t frames);
void dsp_cascade_narrow(int32_t *samples, uint32_t frames);

_Static_assert(offsetof(struct dsp_stage, history) == 20 &&
                   offsetof(struct dsp_stage, error) == 52,
               "ARM cascade state layout");

static void run(struct dsp_stage *stage, int32_t *samples, unsigned int frames)
{
    dsp_cascade_channel(stage, samples, frames, 0);
    dsp_cascade_channel(stage, samples + 1, frames, 1);
}
#else
/* S16 to nine fraction bits. */
static void dsp_cascade_widen(const int16_t *in, int32_t *out, uint32_t frames)
{
    for (uint32_t i = 0; i < frames * 2; i++)
        out[i] = (int32_t)in[i] * 512;
}

/* Back to the S16 scale, rounded. */
static void dsp_cascade_narrow(int32_t *samples, uint32_t frames)
{
    for (uint32_t i = 0; i < frames * 2; i++)
        samples[i] = (samples[i] >> 9) + ((samples[i] >> 8) & 1);
}

static void run(struct dsp_stage *stage, int32_t *samples, unsigned int frames)
{
    const int32_t b0 = stage->b0, b1 = stage->b1, b2 = stage->b2, a1 = stage->a1,
                  a2 = stage->a2;
    for (unsigned int channel = 0; channel < 2; channel++) {
        int32_t *history = stage->history[channel];
        int32_t x1 = history[0], x2 = history[1], y1 = history[2], y2 = history[3];
        int32_t e = stage->error[channel];
        for (int32_t *sample = samples + channel, *end = samples + frames * 2;
             sample < end; sample += 2) {
            int32_t x = *sample;
            int64_t sum = (int64_t)b0 * x + (int64_t)b1 * x1 + (int64_t)b2 * x2 +
                          (int64_t)a1 * y1 + (int64_t)a2 * y2 + e;
            int64_t scaled = sum >> 24;
            int32_t y = (int32_t)scaled;
            e = (int32_t)sum & 0xffffff;
            if (scaled != y) {
                y = scaled < 0 ? INT32_MIN : INT32_MAX;
                e = HALF_STEP;
            }
            x2 = x1;
            x1 = x;
            y2 = y1;
            y1 = y;
            *sample = y;
        }
        history[0] = x1;
        history[1] = x2;
        history[2] = y1;
        history[3] = y2;
        stage->error[channel] = e;
    }
}
#endif

void dsp_cascade_run(struct dsp_stage *stages, unsigned int count, const int16_t *in,
                     int32_t *out, uint32_t frames)
{
    if (!frames)
        return;
    dsp_cascade_widen(in, out, frames);
    for (unsigned int i = 0; i < count; i++)
        if (!stages[i].bypass)
            run(&stages[i], out, frames);
    dsp_cascade_narrow(out, frames);
}
