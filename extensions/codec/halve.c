/* SPDX-License-Identifier: GPL-3.0-only */

/* Halves the sample rate: a 63-tap half-band low-pass, Kaiser window with
 * beta 8, and every second output dropped. At 96 kHz in it is flat within
 * 0.001 dB to 20 kHz and at least 80 dB down from 28 kHz. A half-band filter
 * has only its centre tap among the even ones, so one output costs 16
 * multiplies for 63 taps. ARM: the accumulation is 32 by 32 to 64 bits, one
 * instruction in ARM and a library call in Thumb.
 *
 * Based on morgenman/repriseos-with-more-codecs payload/codecs/convert.c
 * (fca3a74) by morgenman. */

#include "halve.h"

/* The odd taps outwards from the centre, Q30; the centre tap is 0.5. */
static const int32_t taps[HALVE_PAIRS] = {
    340454426, -109996813, 61980725, -40253920, 27528257, -19117653, 13223757, -8993888,
    5952446,   -3795049,   2304152,  -1312194,  685162,   -315208,   117077,   -25786,
};

void halve_block(const int32_t *in, int32_t *out, uint32_t count)
{
    for (const int32_t *centre = in + HALVE_REACH; count--; centre += 2) {
        int64_t sum = (int64_t)*centre << 29;
        for (int i = 0; i < HALVE_PAIRS; i++)
            sum += (int64_t)taps[i] * (centre[-1 - 2 * i] + centre[1 + 2 * i]);
        *out++ = (int32_t)((sum + (1 << 29)) >> 30);
    }
}
