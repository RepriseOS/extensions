/* SPDX-License-Identifier: GPL-3.0-only */

/* Apple copies a picture one pixel at a time and converts the first and last
 * pixel of a row for masks that 32-bit pictures do not need. A sliding menu
 * copies both menus for every step. Built as ARM (main_ARM_SOURCES). */

#include "bitmap_blits.h"
#include "../fix.h"

/* Within one picture the order of the rows matters, so that goes to Apple. */
static void on_copy(const struct blit *blit, const void *next)
{
    const struct surface *source = blit->source, *destination = blit->destination;
    int32_t width = blit->right - blit->left;
    uint32_t from = (uint32_t)source->pixels + (uint32_t)blit->source_left * 4 +
                    (uint32_t)blit->source_top * blit->source_stride;
    uint32_t to = (uint32_t)destination->pixels + (uint32_t)blit->left * 4 +
                  (uint32_t)blit->top * blit->stride;
    if (source->depth != 32 || destination->depth != 32 || width <= 0 ||
        source->pixels == destination->pixels ||
        ((from | to | blit->source_stride | blit->stride) & 3)) {
        rv_hook_next(next, (uint32_t)blit, 0, 0, 0, 0, 0);
        return;
    }
    for (int32_t rows = blit->bottom - blit->top; rows > 0; rows--) {
        copy_words((uint32_t *)to, (const uint32_t *)from, (uint32_t)width);
        from += blit->source_stride;
        to += blit->stride;
    }
}

static const struct rv_hook hooks[] = {
    RV_HOOK_FILTER(RV_SITE_Surface_CopyRect_CopyRows_call, on_copy),
};

const struct fix copy_rows = FIX(hooks);
