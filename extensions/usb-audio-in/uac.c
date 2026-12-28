/* SPDX-License-Identifier: GPL-3.0-only */
#include "uac.h"

static void put(uint8_t *out, uint32_t v, unsigned bytes)
{
    for (unsigned i = 0; i < bytes; ++i)
        out[i] = v >> (8 * i);
}

unsigned uac_get(const struct uac_control *s, uint16_t index, uint16_t value,
                 uint8_t request, uint8_t *out)
{
    if (index == UAC_CLOCK << 8) {
        if (value == 0x200 && request == UAC_CUR) {
            out[0] = 1; /* the clock is valid */
            return 1;
        }
        if (value != 0x100)
            return 0;
        if (request == UAC_CUR) {
            put(out, s->rate, 4);
            return 4;
        }
        if (request == UAC_RANGE) {
            put(out, 2, 2);
            for (unsigned i = 0; i < 2; ++i) {
                unsigned rate = i ? 48000 : 44100;
                put(out + 2 + i * 12, rate, 4);
                put(out + 6 + i * 12, rate, 4);
                put(out + 10 + i * 12, 0, 4);
            }
            return 26;
        }
        return 0;
    }
    if (index != UAC_FEATURE << 8)
        return 0;
    if (value == UAC_MUTE << 8 && request == UAC_CUR) {
        out[0] = s->muted;
        return 1;
    }
    if (value != UAC_VOLUME << 8)
        return 0;
    if (request == UAC_CUR) {
        put(out, (uint16_t)s->volume, 2);
        return 2;
    }
    if (request == UAC_RANGE) {
        put(out, 1, 2);
        put(out + 2, (uint16_t)(UAC_MIN_DB * UAC_STEP), 2);
        put(out + 4, 0, 2);
        put(out + 6, UAC_STEP, 2);
        return 8;
    }
    return 0;
}

int uac_set(struct uac_control *s, uint16_t index, uint16_t value, const uint8_t *data,
            unsigned bytes)
{
    if (index == UAC_CLOCK << 8 && value == 0x100 && bytes == 4) {
        uint32_t rate = data[0] | data[1] << 8 | data[2] << 16 | (uint32_t)data[3] << 24;
        if (rate != 44100 && rate != 48000)
            return 0;
        s->rate = rate;
        return 1;
    }
    if (index != UAC_FEATURE << 8)
        return 0;
    if (value == UAC_VOLUME << 8 && bytes == 2) {
        int16_t v = (int16_t)(data[0] | data[1] << 8);
        if (v > 0 || v < UAC_MIN_DB * UAC_STEP)
            return 0;
        s->volume = v - v % UAC_STEP;
        s->host_volume = 1;
        return 1;
    }
    if (value == UAC_MUTE << 8 && bytes == 1 && data[0] <= 1) {
        s->muted = data[0];
        return 1;
    }
    return 0;
}
