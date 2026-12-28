/* SPDX-License-Identifier: GPL-3.0-only */

#ifndef CROSSFEED_H
#define CROSSFEED_H

#include "dsp.h"
#include <stdint.h>

enum { CROSSFEED_OFF, CROSSFEED_SIMPLE, CROSSFEED_CUSTOM };

/* The Custom cross path at one sample rate: the direct gain and the first-order
 * shelf's b0, b1 and negated a1, all Q31, and the precut both carry in tenths
 * of a decibel, at most 0. */
struct crossfeed_custom {
    int32_t gain;
    int32_t coefs[3];
    int16_t precut_tenths;
};

/* A precut in tenths above zero, which no fixed precut is: the design picks
 * the smallest half-decibel step that keeps the largest output, direct plus
 * the cross path's summed impulse response, at or below 0 dB. */
enum { CROSSFEED_PRECUT_AUTO = 1 };

/* What the settings say: the mode, and the Custom values in Rockbox's units,
 * gains in tenths of a decibel (at most 0) and the cutoff in hertz, plus the
 * precut that lowers both paths, in tenths or CROSSFEED_PRECUT_AUTO. */
struct crossfeed_set {
    uint8_t mode;
    int16_t direct_tenths, cross_tenths, hf_tenths;
    uint16_t cutoff_hz;
    int16_t precut_tenths;
};

/* design.c: the Custom cross path for `rate` from a set's values. */
void crossfeed_design(struct crossfeed_custom *out, unsigned int rate,
                      int direct_tenths, int cross_tenths, int hf_tenths,
                      unsigned int cutoff_hz, int precut_tenths);

/* crossfeed.c: the slot the pump task runs. `publish` leaves a set for it, on the
 * UI task. */
extern struct dsp_effect_slot crossfeed_slot;
void crossfeed_publish(const struct crossfeed_set *set);

#endif
