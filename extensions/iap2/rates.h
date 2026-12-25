/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef IAP2_RATES_H
#define IAP2_RATES_H

#include <stdint.h>

/* The playback rates of digital audio. Apple's audio driver takes PCM from
 * the player only while the car reads at the rate the iPod plays at. In a car
 * that stays at another rate the song stands still, and so does every later
 * one. rates.c keeps the playback to rates the car has. */

/* Bits of a set of rates. The empty set leaves every rate as it is. */
enum { RATE_32000 = 1, RATE_44100 = 2, RATE_48000 = 4 };

/* The set with `rate` alone; 0 for another rate. */
uint8_t rates_bit(uint32_t rate);

/* `rate` when the set has it or is empty, else the highest one the set has. */
uint32_t rates_pick(uint8_t set, uint32_t rate);

/* A car that streams at another rate than the one the iPod announced and
 * plays at. */
struct rates_watch {
    uint32_t since, car;
    uint8_t apart, tried;
};

/* Feeds the rates of now; `announced` is the one the car was last told, 0
 * before the first. Returns the set to keep the playback to once the
 * car stayed at a rate of its own for 3 s, else 0. It returns each set once
 * per connection. */
uint8_t rates_watch(struct rates_watch *w, uint32_t now_us, int streaming,
                    uint32_t announced, uint32_t ipod, uint32_t car);

#endif
