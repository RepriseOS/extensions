/* SPDX-License-Identifier: GPL-3.0-only */

#ifndef WAVPACK_LIMITS_H
#define WAVPACK_LIMITS_H

/* What decodes with CPU to spare for the screen. Up to 48 kHz: beyond 16
 * bits at most the ten decorrelation terms of WavPack's high mode. Above
 * 48 kHz, up to 96 kHz: files with at most the five terms of normal mode.
 * A 24-bit 48 kHz file in very high mode, 16 terms, takes half the CPU and
 * drops out while Cover Flow scrolls. The terms are the first block's.
 * Other files are refused. The player passes over them. */
enum {
    RATE_MAX = 96000,
    BITS_MAX = 32,
    WIDE_BITS = 16,
    WIDE_TERMS_MAX = 10,
    HIGH_RATE = 48000,
    HIGH_RATE_TERMS_MAX = 5,
};

#endif
