/* SPDX-License-Identifier: GPL-3.0-only */

/* Sorting names calls a function for the weight of every character. This reads
 * the weight table directly and gives the same order. Building the list of
 * artists compares each song's artist with the one before it, which is mostly
 * the same name. Built as ARM (main_ARM_SOURCES). */

#include "../fix.h"
#include "osos-2.0.5.h"

/* The upper half of an entry is the first-level weight, 0 for a character the
 * order ignores. A character past the table weighs its own code. */
static inline uint32_t weight(const void *weights, uint32_t character)
{
    if ((int32_t)character >= RV_FIELD(weights, SongTextWeights_count, int32_t))
        return character;
    return RV_FIELD(weights, SongTextWeights_entries, const uint32_t *)[character] >>
           16;
}

/* -1, 0 or 1. A name that runs out first with all weights equal comes first. */
static int on_compare(const uint16_t *a, uint32_t a_count, const uint16_t *b,
                      uint32_t b_count, const void *next, const void *weights,
                      uint32_t levels, uint32_t level)
{
    (void)next, (void)levels, (void)level;
    const uint16_t *a_end = a + a_count, *b_end = b + b_count;
    /* Equal characters have equal weights. */
    while (a < a_end && b < b_end && *a == *b)
        a++, b++;
    for (;;) {
        uint32_t left = 0, right = 0;
        while (a < a_end && !(left = weight(weights, *a++)))
            ;
        while (b < b_end && !(right = weight(weights, *b++)))
            ;
        if (left != right)
            return left > right ? 1 : -1;
        if (!left)
            return 0;
    }
}

static const struct rv_hook hooks[] = {
    RV_HOOK_FILTER(RV_SITE_SongText_CompareByWeight_CompareWeights_call, on_compare),
};

const struct fix sort_compare = FIX(hooks);
