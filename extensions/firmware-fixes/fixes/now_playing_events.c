/* SPDX-License-Identifier: GPL-3.0-only */

/* Each layout change of Now Playing (every volume step, a rating, a shuffle
 * change) hands the layout's merged event table to the controller, which
 * copies it, and then clears the table with its loaded flag. The next change
 * reads and merges the layout's events again. Keeping the table skips that
 * work. The layout's destructor frees it when Now Playing closes. Extension
 * events merge into the table once per Now Playing visit. Other screens keep
 * Apple's clear. */

#include "osos-2.0.5.h"
#include "../fix.h"

static void on_clear(void *layout, const void *next)
{
    const uint32_t *screen = RV_FIELD(layout, Layout_screen, const uint32_t *);
    if (screen && RV_FIELD(screen, LayoutScreen_id, uint32_t) == RES_NowPlaying_Screen)
        return;
    rv_hook_next(next, (uint32_t)layout, 0, 0, 0, 0, 0);
}

static const struct rv_hook hooks[] = {
    RV_HOOK_FILTER(RV_SITE_NowPlaying_ClearEvents_call, on_clear),
};

const struct fix now_playing_events = FIX(hooks);
