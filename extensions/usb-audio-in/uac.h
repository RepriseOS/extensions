/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include <stdint.h>
#include "rv_pcm.h"

/* USB Audio 2.0, stereo signed 16-bit PCM on one adaptive iso endpoint, one
 * packet per millisecond with room for one extra frame. The volume runs from
 * UAC_MIN_DB to 0 in steps of 1 dB (UAC_STEP units). */
enum {
    UAC_PACKET_BYTES = 49 * 4,
    UAC_CLOCK = 1, UAC_INPUT = 2, UAC_FEATURE = 3, UAC_HEADPHONES = 4,
    UAC_CUR = 1, UAC_RANGE = 2, UAC_MUTE = 1, UAC_VOLUME = 2,
    UAC_MIN_DB = -64, UAC_STEP = 256,
};

struct uac_control {
    uint32_t rate;
    int16_t volume; /* dB in UAC_STEP units */
    uint8_t muted, streaming;
    uint8_t host_volume; /* route volume keys to the host while streaming */
};

/* A GET request's reply into `out`; its length, 0 to stall. */
unsigned uac_get(const struct uac_control *, uint16_t index, uint16_t value,
                 uint8_t request, uint8_t *out);
/* The PCM level (rv_pcm.h) for a volume in UAC_STEP units, and back. */
static inline uint32_t uac_level(int16_t volume)
{
    return (uint32_t)(volume / UAC_STEP - UAC_MIN_DB) * RV_PCM_VOLUME_MAX / -UAC_MIN_DB;
}

static inline int16_t uac_volume(uint32_t level)
{
    return (int16_t)(((int)(level * -UAC_MIN_DB / RV_PCM_VOLUME_MAX) + UAC_MIN_DB) * UAC_STEP);
}

/* A SET_CUR request; 1 when it took the value. */
int uac_set(struct uac_control *, uint16_t index, uint16_t value, const uint8_t *data,
            unsigned bytes);
