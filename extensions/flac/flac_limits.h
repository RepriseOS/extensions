/* SPDX-License-Identifier: GPL-3.0-only */

#ifndef FLAC_LIMITS_H
#define FLAC_LIMITS_H

/* What decodes with CPU to spare for the screen: up to 32 bits at 96 kHz.
 * Files above 96 kHz are refused, and the player passes over them. */
enum { RATE_MAX = 96000, BITS_MAX = 32 };

#endif
