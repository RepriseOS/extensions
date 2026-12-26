/* SPDX-License-Identifier: GPL-3.0-only */

/* Apple fills a rectangle one word at a time and counts each word. This writes
 * the same words eight to a step. Built as ARM (main_ARM_SOURCES). */

#include <stddef.h>

#include "osos-2.0.5.h"
#include "../fix.h"

/* Surface_FillRect's FillState, after clipping. A row has last_word_index + 1
 * words; the first and last change only under their masks. The colour and the
 * masks are big-endian. */
struct fill {
    uint32_t unknown_00, color;
    uint8_t mode, unknown_09[3];
    int32_t top, left, bottom, right;
    uint32_t surface;
    uint32_t *first_word;
    uint32_t stride;
    int32_t last_word_index;
    uint32_t left_bit, right_bit;
    uint32_t first_mask, last_mask;
};

_Static_assert(offsetof(struct fill, mode) == FillState_mode, "fill");
_Static_assert(offsetof(struct fill, top) == FillState_rect, "fill");
_Static_assert(offsetof(struct fill, first_word) == FillState_first_word, "fill");
_Static_assert(offsetof(struct fill, last_word_index) == FillState_last_word_index,
               "fill");
_Static_assert(offsetof(struct fill, last_mask) == FillState_last_mask, "fill");

static void on_fill(const struct fill *fill, const void *next)
{
    int32_t rows = fill->bottom - fill->top, words = fill->last_word_index;
    if (words < 1 || (fill->mode != 0 && fill->mode != 4) || rows < 0 ||
        (((uintptr_t)fill->first_word | fill->stride) & 3)) {
        rv_hook_next(next, (uint32_t)fill, 0, 0, 0, 0, 0);
        return;
    }
    uint32_t color = __builtin_bswap32(fill->color);
    uint32_t first = __builtin_bswap32(fill->first_mask);
    uint32_t last = __builtin_bswap32(fill->last_mask);
    uint32_t *row = fill->first_word;
    for (; rows > 0; rows--) {
        uint32_t *at = row;
        *at = (*at & ~first) | (color & first);
        at++;
        int32_t left = words - 1;
        for (; left >= 8; left -= 8, at += 8) {
            at[0] = color, at[1] = color, at[2] = color, at[3] = color;
            at[4] = color, at[5] = color, at[6] = color, at[7] = color;
        }
        for (; left > 0; left--)
            *at++ = color;
        *at = (*at & ~last) | (color & last);
        row = (uint32_t *)((uint8_t *)row + fill->stride);
    }
}

static const struct rv_hook hooks[] = {
    RV_HOOK_FILTER(RV_SITE_Surface_FillRect_FillRows_call, on_fill),
};

const struct fix fill_rows = FIX(hooks);
