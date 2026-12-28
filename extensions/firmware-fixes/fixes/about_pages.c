/* SPDX-License-Identifier: GPL-3.0-only */

/* The pages of Settings > About slide to the left for every button, also for
 * Previous. Next, Select and Previous all run navigator.SwitchLayout, and the
 * styles in the templates of the pages ignore the direction.
 *
 * InstanceStyle_ListSlide goes to the right after SwitchLayout, so a step back
 * takes it. UI_TransitionToLayout stores the new layout, asks for the enter
 * style of the new page and then for the leave style of the old one. */

#include "../fix.h"
#include "osos-2.0.5.h"

/* The page on the screen, the last transition seen and whether it went back. */
static uint32_t page;
static uint32_t serial;
static int back;

static int about_pages_open(const void *manager)
{
    uint32_t screen = RV_FIELD(manager, LayoutManager_screen, uint32_t);
    return screen == RES_About_Screen || screen == RES_About_Accessory_Screen;
}

/* The layout ids of a screen's pages follow each other, and there are three
 * pages or more. A step past an end of the row goes to the other end. */
static int steps_back(uint32_t from, uint32_t to)
{
    return to + 1 == from || to > from + 1;
}

/* The styles are asked for every part of a page. The first one of a transition
 * decides for all of them. */
static int slides_back(const void *manager, uint32_t kind)
{
    if (!about_pages_open(manager))
        return 0;
    uint32_t now = RV_FIELD(manager, LayoutManager_transition_serial, uint32_t);
    if (now != serial) {
        uint32_t layout = RV_FIELD(manager, LayoutManager_layout, uint32_t);
        back =
            kind == LayoutKind_FullScreen && layout != page && steps_back(page, layout);
        page = layout;
        serial = now;
    }
    return back;
}

static uint32_t page_style(void *manager, uint32_t instance, uint32_t transition,
                           uint32_t kind, const void *next)
{
    uint32_t style =
        rv_hook_next(next, (uint32_t)manager, instance, transition, kind, 0, 0);
    return slides_back(manager, kind) ? InstanceStyle_ListSlide : style;
}

static const struct rv_hook hooks[] = {
    RV_HOOK_FILTER(RV_SITE_UI_InstanceEnterStyle_entry, page_style),
    RV_HOOK_FILTER(RV_SITE_UI_InstanceLeaveStyle_entry, page_style),
};

const struct fix about_pages = FIX(hooks);
