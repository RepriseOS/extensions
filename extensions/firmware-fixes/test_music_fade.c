/* SPDX-License-Identifier: GPL-3.0-only */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "fixes/music_fade.c"

_Alignas(4) uint8_t AudioOutputQueue[AudioOutputQueue_ring_bytes + sizeof(uint32_t)];
static uint32_t now, active;
static _Alignas(4) struct stereo block[1025];

uint32_t Clock_GetMicroseconds(void)
{
    return now;
}

uint32_t AudioMixer_IsMusicActive(void *mixer)
{
    return active;
}

uint32_t rv_hook_next(const void *next, uint32_t a, uint32_t b, uint32_t frames,
                      uint32_t d, uint32_t e, uint32_t f)
{
    assert(next == &music && b == (uint32_t)block);
    return frames;
}

static void submit(uint32_t frames, int enabled, uint32_t advance, int value)
{
    active = enabled;
    now += 5000;
    RV_FIELD(AudioOutputQueue, AudioOutputQueue_ring_bytes, uint32_t) = 8192;
    uint32_t *read = &RV_FIELD(AudioOutputQueue, AudioOutputQueue_read, uint32_t);
    *read = 8192 + ((*read + advance * 4) % 8192);
    for (unsigned i = 0; i < frames; ++i)
        block[i] = (struct stereo){value, -value};
    assert(mix(NULL, (int16_t *)block, frames, &music) == frames);
}

static void check(unsigned start, unsigned length, int value, int step)
{
    for (unsigned i = start; i < start + length; i++, value += step) {
        assert(block[i].left == value);
        assert(block[i].right == -value);
    }
}

/* The word path and the frame loop give the same samples and the same ring. An
 * offset of one int16_t takes the loop. */
static void compare_paths(void)
{
    static struct music fast, slow;
    static _Alignas(4) int16_t words[2 * 1024], loose[2 * 1024 + 1];
    uint32_t seed = 1;
    fast.gain = slow.gain = RV_FADE_FRAMES;
    for (unsigned round = 0; round < 2000; round++) {
        seed = seed * 1103515245 + 12345;
        uint32_t frames = (seed >> 16) % (round % 2 ? 1025 : 12);
        for (unsigned i = 0; i < 2 * frames; i++) {
            seed = seed * 1103515245 + 12345;
            words[i] = loose[i + 1] = (int16_t)(seed >> 16);
        }
        delay(&fast, (struct stereo *)words, frames);
        delay(&slow, (struct stereo *)(loose + 1), frames);
        assert(!memcmp(words, loose + 1, frames * 4));
        assert(!memcmp(&fast, &slow, sizeof fast));
    }
}

int main(void)
{
    compare_paths();
    submit(240, 0, 0, 0);
    submit(240, 1, 240, 0);
    submit(1024, 1, 1024, 16384);
    check(0, 128, 0, 0);
    check(128, 128, 128, 128);
    check(256, 768, 16384, 0);
    /* Uninterrupted gapless join across the ring boundary. */
    submit(1024, 1, 1024, -16384);
    check(0, 128, 16384, 0);
    check(128, 896, -16384, 0);
    /* Pause over multiple short callbacks, then resume queued music. */
    submit(48, 0, 0, 0);
    check(0, 48, -16256, 128);
    submit(240, 0, 0, 0);
    check(0, 80, -10112, 128);
    check(80, 160, 0, 0);
    submit(256, 1, 256, 16384);
    check(128, 128, 128, 128);
    /* Discontinuous read without an intervening silent callback. */
    submit(256, 1, 100, -16384);
    check(0, 128, 16256, -128);
    check(128, 128, -128, -128);
    submit(240, 1, 0, 0);
    check(0, 128, -16256, 128);
    submit(240, 1, 240, 16384);
    now += 1000000;
    submit(1024, 0, 0, 0);
    check(0, 1024, 0, 0);
    puts("Music fade, queue wrap, pause, skip, underrun and route restart passed");
    return 0;
}
