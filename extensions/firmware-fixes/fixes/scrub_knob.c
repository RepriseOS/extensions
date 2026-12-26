/* SPDX-License-Identifier: GPL-3.0-only */

/* ProgressBar_Draw centres the scrubbing knob on the position in the song. Near
 * the start and the end of the song half of it lies beyond the bar's view and is
 * cut off. The knob stops at the ends of the bar here. Other bars draw a cap or a
 * knob of their own through the same call and keep its place.
 *
 * The knob's call has no view, so the bar's draw keeps its bounds. The context's clip
 * may be less than the bar: it is the part a redraw covers. */

#include "../fix.h"
#include "osos-2.0.5.h"

static int32_t bar[4]; /* top, left, bottom, right of the bar in its view */

static uint32_t draw_bar(void *view, void *argument, const int32_t *clip,
                         const void *next)
{
    View_GetLocalBounds(view, bar);
    return rv_hook_next(next, (uint32_t)view, (uint32_t)argument, (uint32_t)clip, 0, 0,
                        0);
}

static uint32_t draw_knob(const void *cache, const void *context, uint32_t source,
                          int32_t *target, const void *next, uint32_t alpha)
{
    if (RV_FIELD(cache, BitmapCache_resource_id, uint32_t) !=
        RES_NowPlaying_ProgressBar_Scrub_Image)
        return rv_hook_next(next, (uint32_t)cache, (uint32_t)context, source,
                            (uint32_t)target, alpha, 0);
    int32_t width = target[3] - target[1];
    if (target[3] > bar[3])
        target[1] = bar[3] - width;
    if (target[1] < bar[1])
        target[1] = bar[1];
    target[3] = target[1] + width;
    return rv_hook_next(next, (uint32_t)cache, (uint32_t)context, source,
                        (uint32_t)target, alpha, 0);
}

static const struct rv_hook hooks[] = {
    RV_HOOK_FILTER(RV_SITE_ProgressBar_Draw_slot, draw_bar),
    RV_HOOK_FILTER(RV_SITE_ProgressBar_Draw_Thumb_call, draw_knob),
};

const struct fix scrub_knob = FIX(hooks);
