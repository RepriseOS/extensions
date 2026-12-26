/* SPDX-License-Identifier: GPL-3.0-only */

#pragma once

#include "osos-2.0.5.h"
#include "rv_api.h"
#include "rv_ui.h"

/* Text views lay their text out again, marquees measure it again.
 * They do so at their next draw. */
static inline void text_views_forget(void *view)
{
    void *const *vtable = *(void *const *const *)view;
    if (vtable == (void *const *)SelectedRowTextView_vtable)
        RV_FIELD(view, MarqueeTextView_measured_for, int32_t) = -1;
    if (vtable == (void *const *)SelectedRowTextView_vtable ||
        vtable == (void *const *)TextView_vtable)
        RV_FIELD(view, TextView_text_changed, uint8_t) = 1;
    if (vtable[View_find_view_method / 4] != (void *)View_FindViewById)
        return;
    void **children = RV_FIELD(view, View_child_items, void **);
    for (uint32_t i = 0; children && i < RV_FIELD(view, View_child_count, uint32_t);
         i++)
        if (children[i])
            text_views_forget(children[i]);
}
