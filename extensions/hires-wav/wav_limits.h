/* SPDX-License-Identifier: GPL-3.0-only */

#ifndef HIRES_WAV_LIMITS_H
#define HIRES_WAV_LIMITS_H

/* The highest rate the library takes, halved once, and the deepest
 * samples: 32-bit integers and floats keep their top bits. */
enum { RATE_MAX = 96000, BITS_MAX = 32 };

#endif
