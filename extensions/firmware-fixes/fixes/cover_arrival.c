/* SPDX-License-Identifier: GPL-3.0-only */

/* The covers in Cover Flow slow down as they arrive: the way that is left falls with
 * the fifth power of the time that is left. Over the last third of a second a cover
 * moves by about half a pixel. To the eye it has stopped, and then its sides and its
 * picture jump by whole pixels. This lets a cover arrive where that part starts.
 *
 * Screen slides use the same easing with an exponent of their own. They keep it. */

#include "../fix.h"
#include "cover_arrival.h"
#include "osos-2.0.5.h"

static void ease_out(void *ease, const void *next)
{
    rv_hook_next(next, (uint32_t)ease, 0, 0, 0, 0, 0);
    if (RV_FIELD(ease, AnimationEase_exponent, const uint8_t *) ==
        CoverFlow_EaseExponent)
        RV_FIELD(ease, AnimationNode_value, int32_t) =
            cover_progress(RV_FIELD(ease, AnimationNode_value, int32_t));
}

static const struct rv_hook hooks[] = {
    RV_HOOK_FILTER(RV_SITE_AnimationEaseOut_Update_slot, ease_out),
};

const struct fix cover_arrival = FIX(hooks);
