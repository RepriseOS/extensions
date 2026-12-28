/* SPDX-License-Identifier: GPL-3.0-only */
#include "rates.h"

enum { APART_US = 3000000 };

uint8_t rates_bit(uint32_t rate)
{
    return rate == 32000 ? RATE_32000 : rate == 44100 ? RATE_44100 : rate == 48000 ? RATE_48000 : 0;
}

uint32_t rates_pick(uint8_t set, uint32_t rate)
{
    if (!set || (set & rates_bit(rate)))
        return rate;
    return set & RATE_48000 ? 48000 : set & RATE_44100 ? 44100 : 32000;
}

uint8_t rates_watch(struct rates_watch *w, uint32_t now_us, int streaming,
                    uint32_t announced, uint32_t ipod, uint32_t car)
{
    if (!streaming || announced != ipod || ipod == car) {
        w->apart = 0;
        return 0;
    }
    if (!w->apart || car != w->car) {
        w->apart = 1;
        w->car = car;
        w->since = now_us;
    }
    uint8_t bit = rates_bit(car);
    if (now_us - w->since < APART_US || !bit || (w->tried & bit))
        return 0;
    w->apart = 0;
    w->tried |= bit;
    return bit;
}
