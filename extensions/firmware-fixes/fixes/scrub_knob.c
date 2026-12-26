/* SPDX-License-Identifier: GPL-3.0-only */

/* ProgressBar_Draw centres the scrubbing knob on the position in the song. Near
 * the start and the end of the song half of it lies beyond the bar's view and is
 * cut off. The knob stops at the ends of the bar here. Other bars draw a cap or a
 * knob of their own through the same call and keep its place. */

#include "../fix.h"
#include "osos-2.0.5.h"

static uint32_t draw_knob(const void *cache, const void *context, uint32_t source,
                          int32_t *target, const void *next, uint32_t alpha)
{
    if (RV_FIELD(cache, BitmapCache_resource_id, uint32_t) !=
        RES_NowPlaying_ProgressBar_Scrub_Image)
        return rv_hook_next(next, (uint32_t)cache, (uint32_t)context, source,
                            (uint32_t)target, alpha, 0);
    /* The clip is the view, in pixels of the bitmap. */
    int32_t origin = RV_FIELD(context, GraphicsContext_origin_x, int32_t);
    int32_t left = RV_FIELD(context, GraphicsContext_clip_left, int32_t) - origin;
    int32_t right = RV_FIELD(context, GraphicsContext_clip_right, int32_t) - origin;
    int32_t width = target[3] - target[1];
    if (target[3] > right)
        target[1] = right - width;
    if (target[1] < left)
        target[1] = left;
    target[3] = target[1] + width;
    return rv_hook_next(next, (uint32_t)cache, (uint32_t)context, source,
                        (uint32_t)target, alpha, 0);
}

static const struct rv_hook hooks[] = {
    RV_HOOK_FILTER(RV_SITE_ProgressBar_Draw_Thumb_call, draw_knob),
};

const struct fix scrub_knob = FIX(hooks);
