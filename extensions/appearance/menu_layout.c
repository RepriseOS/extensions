/* SPDX-License-Identifier: GPL-3.0-only */

/* Menu Layout. A split menu and a full-width one differ in two instances of
 * their layout: the white status bar and the list each name a VLyt for half
 * or for the full width. While the menus are full width, a filter on
 * UI_ApplyInstanceResources gives the menus below the full-width VLyt. The
 * pane is still a live view: the service behind it can draw into it at any
 * time, over the list. It waits one screen to the right until a split screen
 * uses it again. Every other split screen keeps its pane:
 * Settings and the extensions' own lists, whose pane describes the row, and
 * the World Clock, Voice Memos, Alarms and Stopwatch menus, whose pane shows
 * times and details.
 *
 * From a full-width menu to a split one, the list slides in from the right and
 * the bar narrows with it. Back again, both lists slide out over the pane and
 * the bar widens with them. The pane moves away once the slide is over.
 *
 * Stopwatch and Screen Lock open from the pane: their picture starts where
 * the pane shows the same one, and returns there. Beside a full-width list
 * they slide in from the right edge and out to it, as Brightness does. */

#include "menu_layout.h"
#include "ext.h"
#include "osos-2.0.5.h"
#include "rv_libc.h"
#include "rv_sites.h"
#include "rv_ui.h"
#include "rvt.h"
#include "style.h"

const rv_text_id menu_layout_labels[3] = {RV_TEXT(theme), RV_TEXT(menu_layout, split),
                                          RV_TEXT(menu_layout, full_width)};
const rv_text_id menu_layout_captions[3] = {RV_TEXT(covers, use_theme_default),
                                            RV_TEXT(menu_layout, list_and_preview),
                                            RV_TEXT(menu_layout, list_only)};
static int layout_choice; /* the setting */
static int hooked;
static int list_full;   /* a menu's list last got the full width */
static int list_resize; /* that change: -1 full to half, 1 half to full, else 0 */

/* The panes of the full-width menus. Templates are built once and stay. */
enum { SCREEN_WIDTH = 320, PANES = 40 };

static struct {
    void *view;
    int off; /* moved off the screen; else once the slide ends */
} parked[PANES];

/* The slide from a split menu to a full-width one. */
enum { SLIDE_MS = 270, SETTLE_MS = SLIDE_MS + 330 };

static uint32_t shown_screen, shown_layout; /* the ones last applied */
static struct rv_timer *widening;           /* runs until that slide is over */

/* A relayout keeps a pane out of sight: its left edge moves along, its right
 * edge stays, and nothing is drawn. */
static void move_pane(int i, int off)
{
    if (parked[i].off != off)
        View_OffsetBounds(parked[i].view, off ? SCREEN_WIDTH : -SCREEN_WIDTH, 0, 1);
    parked[i].off = off;
}

/* Takes pane `view` off the screen, or back onto it. */
static void park(void *view, int off)
{
    int slot = -1;
    for (int i = 0; i < PANES; i++) {
        if (parked[i].view == view) {
            slot = i;
            break;
        }
        if (!parked[i].view)
            slot = i;
    }
    if (slot < 0)
        return;
    if (off) {
        parked[slot].view = view;
        if (!widening)
            move_pane(slot, 1);
    } else if (parked[slot].view) {
        move_pane(slot, 0);
        parked[slot].view = NULL;
    }
}

static void settle(void)
{
    for (int i = 0; i < PANES; i++)
        if (parked[i].view)
            move_pane(i, 1);
}

static void widened(void *arg)
{
    (void)arg;
    widening = NULL;
    settle();
}

/* The bar and the list fill the screen, and the backgrounds never redraw. */
static int is_pane(uint32_t template)
{
    return template != RES_StatusBarWhite_Template &&
           template != RES_SettingsList_Template &&
           template != RES_Background_Template &&
           template != RES_ExtrasPreview_Clocks_Backdrop_Template;
}

static int full_width_screen(uint32_t screen)
{
    switch (screen) {
    case RES_MainMenus_Main_Screen:
    case RES_MainMenus_Music_Screen:
    case RES_VideosMenu_Screen:
    case RES_PhotosMenu_Screen:
    case RES_No_Photos_Screen:
    case RES_ExtrasMenu_Screen:
    case RES_Calendar_Menu_Screen:
        return 1;
    default:
        return 0;
    }
}

/* The first pass of a new layout. Every change of the layout first ends the
 * slide that still runs. */
static void layout_changes(uint32_t screen, uint32_t layout)
{
    if (screen == shown_screen && layout == shown_layout)
        return;
    int widens =
        shown_screen && full_width_screen(screen) && !full_width_screen(shown_screen);
    shown_screen = screen;
    shown_layout = layout;
    if (widening) {
        rv_timer_cancel(self, &widening);
        settle();
    }
    if (widens)
        widening = rv_timer_start(self, SETTLE_MS, 0, widened, NULL);
}

static uint32_t full_width_layout(uint32_t id)
{
    switch (id) {
    case RES_StatusBarWhite_Template_HalfWidth:
        return RES_StatusBarWhite_Template_FullWidth;
    case RES_SettingsList_Template_HalfWidth:
        return RES_SettingsList_Template_FullWidth;
    default:
        return id;
    }
}

/* The VLyt pass reads nothing of the instance but the id, so a copy with the
 * other id stands in for it. */
static uint32_t apply_resources(void *manager, uint32_t screen, void *view,
                                const uint32_t *instance, const void *next,
                                uint32_t type, uint32_t own_views)
{
    int wide = full_width_screen(screen) && menu_layout_full();
    if (own_views)
        layout_changes(screen, RV_FIELD(manager, LayoutManager_layout, uint32_t));
    uint32_t template = instance ? instance[SsinInstance_template / 4] : 0;
    uint32_t copy[SsinInstance_layout_events_id / 4 + 1];
    const uint32_t *source = instance;
    if (type == Resource_VLyt && instance) {
        if (own_views && template == RES_SettingsList_Template) {
            list_resize = wide - list_full;
            list_full = wide;
        }
        if (wide) {
            memcpy(copy, instance, sizeof copy);
            uint32_t *id = &copy[SsinInstance_layout_events_id / 4];
            *id = full_width_layout(*id);
            source = copy;
        }
    }
    uint32_t result = rv_hook_next(next, (uint32_t)manager, screen, (uint32_t)view,
                                   (uint32_t)source, type, own_views);
    if (type == Resource_VCvs && instance && own_views && is_pane(template))
        park(view, wide);
    return result;
}

static int from_pane(uint32_t style)
{
    return style == InstanceStyle_FromPane || style == InstanceStyle_FromPaneClear140 ||
           style == InstanceStyle_FromPaneClear130;
}

/* The screen left is still the one whose list was laid out last. */
static uint32_t enter_style(void *manager, uint32_t instance, uint32_t transition,
                            uint32_t kind, const void *next)
{
    uint32_t style =
        rv_hook_next(next, (uint32_t)manager, instance, transition, kind, 0, 0);
    return list_full && from_pane(style) ? InstanceStyle_SlideRight : style;
}

/* The manager already names the screen that comes back. A list of the library
 * slides over a copy of the whole menu on layer 3. The pane's background would
 * stay on layer 2 above that copy and cover the menu; the copy shows it too. */
static uint32_t leave_style(void *manager, uint32_t instance, uint32_t transition,
                            uint32_t kind, const void *next)
{
    uint32_t style =
        rv_hook_next(next, (uint32_t)manager, instance, transition, kind, 0, 0);
    if (style == InstanceStyle_StillLayer2 &&
        RV_FIELD(manager, LayoutManager_transition_window, void *))
        return InstanceStyle_InPlace;
    uint32_t screen = RV_FIELD(manager, LayoutManager_screen, uint32_t);
    return full_width_screen(screen) && menu_layout_full() && from_pane(style)
               ? InstanceStyle_SlideRightLayer2
               : style;
}

/* The firmware moves the right clip edge of both sliding lists from 135 to
 * 335 ms, but frees one of their windows when the slide ends at 270 ms. The
 * later writes damage the heap. The lists need no clip: the half-width one ends
 * at its own edge. */
static void list_clips(uint32_t manager, void *linked, void *view, uint32_t argument,
                       const void *next)
{
    (void)manager, (void)argument, (void)next;
    void *lists[] = {linked, view};
    for (unsigned i = 0; i < RV_COUNT(lists); i++) {
        void *window = View_GetWindow(lists[i]);
        if (window)
            RV_FIELD(window, Window_clip + 12, int32_t) = SCREEN_WIDTH;
    }
}

/* The bar follows the right edge of the half-width list, which is on screen
 * for a part of the slide: after the first 79 ms when it comes in, up to then
 * when it goes out. The slides ease out quadratically. What is left of one after
 * 79 ms has the same shape as a whole one. Its start is close to the start of a
 * 95 ms one. */
enum { EDGE_IN_MS = 79, EDGE_OUT_MS = 95 };

static uint32_t bar_edge(uint32_t manager, uint32_t view, uint32_t window,
                         uint32_t duration, const void *next, uint32_t delay,
                         uint32_t ease_out)
{
    if (list_resize && delay) {
        delay = list_resize < 0 ? EDGE_IN_MS : 0;
        duration = list_resize < 0 ? SLIDE_MS - EDGE_IN_MS : EDGE_OUT_MS;
    }
    return rv_hook_next(next, manager, view, window, duration, delay, ease_out);
}

static const struct rv_hook layout_hooks[] = {
    RV_HOOK_FILTER(RV_SITE_UI_ApplyInstanceResources_entry, apply_resources),
    RV_HOOK_FILTER(RV_SITE_UI_InstanceEnterStyle_entry, enter_style),
    RV_HOOK_FILTER(RV_SITE_UI_InstanceLeaveStyle_entry, leave_style),
    RV_HOOK_FILTER(RV_SITE_UI_AnimateViewEdge_CreateAnimation_call, bar_edge),
    RV_HOOK_FILTER(RV_SITE_UI_AnimateListClips_entry, list_clips),
};

void menu_layout_set(int value)
{
    layout_choice = value;
}

static int full_wanted(void)
{
    if (layout_choice == LAYOUT_THEME)
        return !!(style_flags() & RVT_FLAG_FULL_WIDTH_MENUS);
    return layout_choice == LAYOUT_FULL;
}

int menu_layout_full(void)
{
    return hooked && full_wanted();
}

static void unhook(unsigned hooks)
{
    hooked = 0;
    while (hooks--)
        rv_hook_unbind(self, &layout_hooks[hooks]);
    rv_timer_cancel(self, &widening);
    for (int i = 0; i < PANES; i++)
        if (parked[i].view)
            park(parked[i].view, 0);
}

void menu_layout_follow(void)
{
    static int announced;
    int full = full_wanted();
    if (full && !hooked) {
        list_full = list_resize = 0;
        shown_screen = shown_layout = 0;
        unsigned hooks = 0;
        while (hooks < RV_COUNT(layout_hooks) &&
               rv_hook_bind(self, &layout_hooks[hooks]) == RV_OK)
            hooks++;
        hooked = hooks == RV_COUNT(layout_hooks);
        if (!hooked)
            unhook(hooks);
    } else if (!full && hooked && !list_full) {
        /* Dark Mode on Auto can change the theme's choice under a full-width
         * menu. Its pane would come back over the list. The hooks stay until a
         * later call, and the next layout brings the pane back. */
        unhook(RV_COUNT(layout_hooks));
    }
    if (menu_layout_full() != announced) {
        announced = !announced;
        rv_ui_refresh(self, "appearance"); /* the Menu Covers row comes or goes */
    }
}
