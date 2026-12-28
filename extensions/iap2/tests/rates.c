// SPDX-License-Identifier: GPL-3.0-only
#include "rates.h"
#include <assert.h>
#include <stdio.h>

int main(void)
{
    assert(rates_pick(0, 32000) == 32000);
    assert(rates_pick(RATE_44100, 32000) == 44100);
    assert(rates_pick(RATE_44100, 48000) == 44100);
    assert(rates_pick(RATE_44100 | RATE_48000, 44100) == 44100);
    assert(rates_pick(RATE_44100 | RATE_48000, 32000) == 48000);
    assert(rates_pick(RATE_32000, 44100) == 32000);
    assert(rates_bit(22050) == 0);

    struct rates_watch w = {0};
    uint32_t t = 0xfffffff0u; /* the clock wraps */
    assert(!rates_watch(&w, t, 1, 32000, 32000, 44100));
    assert(!rates_watch(&w, t + 2900000, 1, 32000, 32000, 44100));
    /* A car that follows late starts over. */
    assert(!rates_watch(&w, t + 2950000, 1, 32000, 32000, 32000));
    assert(!rates_watch(&w, t + 3100000, 1, 32000, 32000, 44100));
    /* So does one that stops its stream. */
    assert(!rates_watch(&w, t + 6000000, 0, 32000, 32000, 44100));
    assert(!rates_watch(&w, t + 6200000, 1, 32000, 32000, 44100));
    assert(rates_watch(&w, t + 9200000, 1, 32000, 32000, 44100) == RATE_44100);
    /* Once per rate and connection. */
    assert(!rates_watch(&w, t + 9300000, 1, 32000, 32000, 44100));
    assert(!rates_watch(&w, t + 13000000, 1, 32000, 32000, 44100));
    /* The time counts from the car's last change. */
    assert(!rates_watch(&w, t + 13100000, 1, 32000, 32000, 48000));
    assert(rates_watch(&w, t + 16100000, 1, 32000, 32000, 48000) == RATE_48000);
    /* Before a track the car is told its own rate. */
    struct rates_watch u = {0};
    assert(!rates_watch(&u, 0, 1, 48000, 44100, 48000));
    assert(!rates_watch(&u, 9000000, 1, 48000, 44100, 48000));
    /* A rate the iPod never plays at. */
    struct rates_watch v = {0};
    assert(!rates_watch(&v, 0, 1, 44100, 44100, 22050));
    assert(!rates_watch(&v, 9000000, 1, 44100, 44100, 22050));
    puts("iAP2 rate tests passed");
    return 0;
}
