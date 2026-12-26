/* SPDX-License-Identifier: GPL-3.0-only */

/* From a menu into a full-width list or a calendar, UI_TransitionToLayout copies the
 * whole menu into LayoutManager_transition_window on compositor layer 3 and
 * slides that. The background behind the menu's pane leaves with
 * InstanceStyle_StillLayer2, which holds a full-screen copy of it on layer 2,
 * above the menu. The slide then shows only the background. The copy on layer 3
 * has the background too, so it can go at once.
 *
 * UI_TransitionToLayout clears the window field first, so a window there means
 * this slide made the copy. */

#include "../fix.h"
#include "osos-2.0.5.h"

static uint32_t leave_style(void *manager, uint32_t instance, uint32_t transition,
                            uint32_t kind, const void *next)
{
    uint32_t style =
        rv_hook_next(next, (uint32_t)manager, instance, transition, kind, 0, 0);
    if (style == InstanceStyle_StillLayer2 &&
        RV_FIELD(manager, LayoutManager_transition_window, void *))
        return InstanceStyle_InPlace;
    return style;
}

static const struct rv_hook hooks[] = {
    RV_HOOK_FILTER(RV_SITE_UI_InstanceLeaveStyle_entry, leave_style),
};

const struct fix menu_slide = FIX(hooks);
