/* SPDX-License-Identifier: GPL-3.0-only */

/* Date & Time > Time in Title: a TitleClock answers for the title's model with
 * the time after two seconds without input. It only invalidates the view. The
 * title of the black bar is a scrolling text view, which keeps a copy of its
 * text until View_refresh_method drops it, so the bar draws the title again.
 * The copy is dropped here before each draw of a view with a TitleClock. */

#include "../fix.h"
#include "osos-2.0.5.h"

static uint32_t draw_title(void *view, const char *text, void *clip, const void *next)
{
    const void *model = RV_FIELD(view, View_model, const void *);
    if (model && RV_FIELD(model, 0, const void *) == TitleClock_vtable) {
        RV_FIELD(view, TextView_cached_text_valid, uint8_t) = 0;
        TextView_LoadText(view);
        text = RV_FIELD(view, TextView_text, const char *);
    }
    return rv_hook_next(next, (uint32_t)view, (uint32_t)text, (uint32_t)clip, 0, 0, 0);
}

static const struct rv_hook hooks[] = {
    RV_HOOK_FILTER(RV_SITE_MarqueeTextView_Draw_slot, draw_title),
};

const struct fix title_clock = FIX(hooks);
