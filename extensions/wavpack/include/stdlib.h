/* SPDX-License-Identifier: GPL-3.0-only */

/* The freestanding toolchain has no stdlib.h; libwavpack takes only labs from it. */
#ifndef WAVPACK_STDLIB_H
#define WAVPACK_STDLIB_H
#include <stddef.h>
static inline long labs(long value)
{
    return value < 0 ? -value : value;
}
#endif
