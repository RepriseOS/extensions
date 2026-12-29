/* SPDX-License-Identifier: GPL-3.0-only */

#include "../fix.h"
#include "rv_audio.h"
#include "rv_system.h"

/* Audio_FillOutputBuffer still calls the mixer with silence when paused.
 * Keep the last few milliseconds of music here so a stop can fade real
 * samples. Apple adds volume, balance and voices after this filter. */
struct stereo {
    int16_t left, right;
} __attribute__((may_alias));

struct music {
    struct stereo tail[RV_FADE_FRAMES];
    uint32_t head, gain, read, time, drain;
    int playing;
};

static struct music music;

static struct stereo scale(struct stereo pair, int32_t gain)
{
    return (struct stereo){pair.left * gain >> RV_FADE_SHIFT,
                           pair.right * gain >> RV_FADE_SHIFT};
}

static void fade_tail(struct music *m)
{
    for (unsigned i = 0; i < RV_FADE_FRAMES; i++) {
        unsigned n = (m->head + i) & (RV_FADE_FRAMES - 1);
        m->tail[n] = scale(m->tail[n], RV_FADE_FRAMES - 1 - i);
    }
    m->gain = 0;
    m->drain = RV_FADE_FRAMES;
}

typedef uint32_t __attribute__((may_alias)) frame_word;

/* Swaps frames of two word-aligned buffers. */
static void swap_frames(frame_word *a, frame_word *b, uint32_t frames)
{
    for (; frames >= 4; frames -= 4, a += 4, b += 4) {
        uint32_t a0 = a[0], a1 = a[1], a2 = a[2], a3 = a[3];
        uint32_t b0 = b[0], b1 = b[1], b2 = b[2], b3 = b[3];
        a[0] = b0, a[1] = b1, a[2] = b2, a[3] = b3;
        b[0] = a0, b[1] = a1, b[2] = a2, b[3] = a3;
    }
    while (frames--) {
        uint32_t word = *a;
        *a++ = *b;
        *b++ = word;
    }
}

static void delay(struct music *m, struct stereo *pcm, uint32_t frames)
{
    /* At full gain the block and the ring only trade frames. */
    if (m->gain == RV_FADE_FRAMES && !((uintptr_t)pcm & 3)) {
        while (frames) {
            uint32_t count = RV_FADE_FRAMES - m->head;
            if (count > frames)
                count = frames;
            swap_frames((frame_word *)pcm, (frame_word *)&m->tail[m->head], count);
            pcm += count;
            frames -= count;
            m->head = (m->head + count) & (RV_FADE_FRAMES - 1);
        }
        return;
    }
    unsigned head = m->head;
    while (frames--) {
        struct stereo input = *pcm;
        /* Rebuild primes the ring with silence. Start the ramp with music. */
        if (m->gain < RV_FADE_FRAMES && (m->gain || input.left || input.right))
            input = scale(input, ++m->gain);
        *pcm++ = m->tail[head];
        m->tail[head] = input;
        head = (head + 1) & (RV_FADE_FRAMES - 1);
    }
    m->head = head;
}

static uint32_t mix(void *mixer, int16_t *pcm, uint32_t frames, const void *next)
{
    if (frames && pcm) {
        struct music *m = &music;
        uint32_t now = rv_clock_us();
        uint32_t read =
            RV_FIELD(AudioOutputQueue, AudioOutputQueue_read, volatile uint32_t);
        uint32_t size =
            RV_FIELD(AudioOutputQueue, AudioOutputQueue_ring_bytes, volatile uint32_t);
        /* The route may have stopped calling us entirely. Never play its tail
         * into a later session. */
        if (now - m->time > 250000)
            *m = (struct music){0};
        m->time = now;
        /* Empty reads leave the cursor in place. A gapless join advances
         * exactly like any other read, even across ring wrap. */
        int playing = AudioMixer_IsMusicActive(mixer) && read != m->read;
        uint32_t step = read - m->read;
        if (read < m->read)
            step += size;
        int jump = m->playing && playing && step != frames * 4;
        if (m->playing && (!playing || jump))
            fade_tail(m);
        m->read = read;
        m->playing = playing;
        if (playing) {
            delay(m, (struct stereo *)pcm, frames);
            m->drain = 0;
        } else if (m->drain) {
            uint32_t n = frames < m->drain ? frames : m->drain;
            delay(m, (struct stereo *)pcm, n);
            m->drain -= n;
        }
    }
    return rv_hook_next(next, (uint32_t)mixer, (uint32_t)pcm, frames, 0, 0, 0);
}

static const struct rv_hook hooks[] = {
    RV_HOOK_FILTER(RV_SITE_AudioMixer_MixOutputBuffer_entry, mix),
};

const struct fix music_fade = FIX(hooks);
