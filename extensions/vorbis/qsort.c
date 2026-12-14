/* SPDX-License-Identifier: GPL-3.0-only */

/* qsort for Tremor, which sorts floor posts and codebook entries once per
 * stream: a heapsort, in place and without recursion.
 *
 * Adapted from morgenman/repriseos-with-more-codecs payload/codecs/runtime.c
 * (fca3a74) by morgenman. */

#include <stddef.h>

static void swap(unsigned char *a, unsigned char *b, size_t size)
{
    while (size--) {
        unsigned char t = *a;
        *a++ = *b;
        *b++ = t;
    }
}

static void sift(unsigned char *base, size_t root, size_t count, size_t size,
                 int (*compare)(const void *, const void *))
{
    for (size_t child; (child = 2 * root + 1) < count; root = child) {
        if (child + 1 < count && compare(base + child * size, base + (child + 1) * size) < 0)
            child++;
        if (compare(base + root * size, base + child * size) >= 0)
            return;
        swap(base + root * size, base + child * size, size);
    }
}

void qsort(void *array, size_t count, size_t size, int (*compare)(const void *, const void *))
{
    unsigned char *base = array;
    for (size_t i = count / 2; i-- > 0;)
        sift(base, i, count, size, compare);
    for (size_t end = count; end > 1; end--) {
        swap(base, base + (end - 1) * size, size);
        sift(base, 0, end - 1, size, compare);
    }
}
