/* SPDX-License-Identifier: GPL-3.0-only */

/* Hands Apple's blit core the loops in bitmap_blits.c. */

#include "bitmap_blits.h"
#include "../fix.h"

static void on_blend(const struct blit *blit, const void *next)
{
    if (!blit_blend(blit))
        rv_hook_next(next, (uint32_t)blit, 0, 0, 0, 0, 0);
}

static void on_convert(const struct blit *blit, uint32_t color,
                       const int32_t *fade_rect, const void *next)
{
    if (!blit_convert(blit, fade_rect))
        rv_hook_next(next, (uint32_t)blit, color, (uint32_t)fade_rect, 0, 0, 0);
}

static const struct rv_hook hooks[] = {
    RV_HOOK_FILTER(RV_SITE_Surface_CopyRect_BlendAlpha_call, on_blend),
    RV_HOOK_FILTER(RV_SITE_Surface_CopyRect_ConvertFormat_call, on_convert),
};

const struct fix bitmap_blits = FIX(hooks);
