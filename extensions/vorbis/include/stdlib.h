/* SPDX-License-Identifier: GPL-3.0-only */

/* The freestanding toolchain has no stdlib.h; Tremor takes abs, labs and qsort from it; qsort.c supplies qsort. */
#ifndef OPUS_STDLIB_H
#define OPUS_STDLIB_H
#include <stddef.h>
static inline int abs(int value)
{
    return value < 0 ? -value : value;
}
static inline long labs(long value)
{
    return value < 0 ? -value : value;
}
void qsort(void *array, size_t count, size_t size,
           int (*compare)(const void *, const void *));
#endif
