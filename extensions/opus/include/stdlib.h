/* SPDX-License-Identifier: GPL-3.0-only */

/* The freestanding toolchain has no stdlib.h; libopus takes only abs from it. */
#ifndef OPUS_STDLIB_H
#define OPUS_STDLIB_H
#include <stddef.h>
static inline int abs(int value)
{
    return value < 0 ? -value : value;
}
#endif
