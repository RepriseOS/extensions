/* SPDX-License-Identifier: GPL-3.0-only */

#ifndef VORBIS_LIMITS_H
#define VORBIS_LIMITS_H

/* The rates Tremor decodes in real time; faster files are refused, and the
 * player passes over them. */
enum { RATE_MAX = 48000 };

#endif
