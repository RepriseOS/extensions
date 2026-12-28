/* SPDX-License-Identifier: GPL-3.0-only */

/* The USB Audio 2.0 requests of uac.c, and the volume's way to the PCM level
 * and back. */
#include <assert.h>
#include <string.h>
#include "uac.h"

enum { CLOCK = UAC_CLOCK << 8, FEATURE = UAC_FEATURE << 8, RATE = 0x100, VALID = 0x200,
       MUTE = UAC_MUTE << 8, VOLUME = UAC_VOLUME << 8 };

static void test_get(void)
{
    struct uac_control s = {.rate = 44100, .volume = -20 * UAC_STEP, .muted = 1};
    uint8_t out[64];
    static const uint8_t rate[] = {0x44, 0xac, 0, 0};
    static const uint8_t rates[] = {
        2, 0,
        0x44, 0xac, 0, 0, 0x44, 0xac, 0, 0, 0, 0, 0, 0,
        0x80, 0xbb, 0, 0, 0x80, 0xbb, 0, 0, 0, 0, 0, 0,
    };
    static const uint8_t volumes[] = {1, 0, 0, 0xc0, 0, 0, 0, 1};
    assert(uac_get(&s, CLOCK, RATE, UAC_CUR, out) == 4 && !memcmp(out, rate, 4));
    assert(uac_get(&s, CLOCK, RATE, UAC_RANGE, out) == 26 && !memcmp(out, rates, 26));
    assert(uac_get(&s, CLOCK, VALID, UAC_CUR, out) == 1 && out[0] == 1);
    assert(uac_get(&s, FEATURE, MUTE, UAC_CUR, out) == 1 && out[0] == 1);
    assert(uac_get(&s, FEATURE, VOLUME, UAC_CUR, out) == 2 && out[0] == 0 && out[1] == 0xec);
    assert(uac_get(&s, FEATURE, VOLUME, UAC_RANGE, out) == 8 && !memcmp(out, volumes, 8));
    /* Stalls: an unknown entity, control, channel and request. */
    assert(!uac_get(&s, UAC_INPUT << 8, RATE, UAC_CUR, out));
    assert(!uac_get(&s, CLOCK, 0x300, UAC_CUR, out));
    assert(!uac_get(&s, FEATURE, VOLUME | 1, UAC_CUR, out));
    assert(!uac_get(&s, FEATURE, MUTE, UAC_RANGE, out));
}

static void test_set(void)
{
    struct uac_control s = {.rate = 48000};
    assert(uac_set(&s, CLOCK, RATE, (const uint8_t[]){0x44, 0xac, 0, 0}, 4) && s.rate == 44100);
    assert(!uac_set(&s, CLOCK, RATE, (const uint8_t[]){0, 0x77, 1, 0}, 4) && s.rate == 44100);
    assert(!uac_set(&s, CLOCK, RATE, (const uint8_t[]){0x80, 0xbb}, 2) && s.rate == 44100);
    assert(uac_set(&s, FEATURE, MUTE, (const uint8_t[]){1}, 1) && s.muted && !s.host_volume);
    assert(!uac_set(&s, FEATURE, MUTE, (const uint8_t[]){2}, 1) && s.muted == 1);
    /* -20.5 dB rounds to the 1 dB step above it. */
    assert(uac_set(&s, FEATURE, VOLUME, (const uint8_t[]){0x80, 0xeb}, 2));
    assert(s.volume == -20 * UAC_STEP && s.host_volume);
    assert(!uac_set(&s, FEATURE, VOLUME, (const uint8_t[]){0, 1}, 2));
    assert(!uac_set(&s, FEATURE, VOLUME, (const uint8_t[]){0, 0xbf}, 2));
    assert(s.volume == -20 * UAC_STEP);
}

static void test_level(void)
{
    assert(uac_level(UAC_MIN_DB * UAC_STEP) == 0);
    assert(uac_level(0) == RV_PCM_VOLUME_MAX);
    for (int db = UAC_MIN_DB; db <= 0; db++)
        assert(uac_volume(uac_level((int16_t)(db * UAC_STEP))) == db * UAC_STEP);
}

int main(void)
{
    test_get();
    test_set();
    test_level();
    return 0;
}
