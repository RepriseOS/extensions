/* SPDX-License-Identifier: GPL-3.0-only */

/* A window keeps one dirty rect, and each invalidated rect grows it. A clock in
 * the title bar and a picture in the preview pane together make the whole
 * screen dirty, and everything between them is drawn again.
 *
 * This remembers the rects of the root window one by one and draws each of
 * them alone when that is clearly less. Rects that touch or overlap are joined
 * when the joined one adds little. When the rect to draw is not the union of
 * the remembered ones, it is drawn whole.
 *
 * A list that slid in hides everything below it, see list_shield. Of a rect
 * that reaches into the list from outside only the outer part is drawn.
 *
 * Outside RootView_Composite views ignore the clip, and a cover drawn with GL
 * is rendered whole for each part. Both are drawn once.
 *
 * Built as ARM (main_ARM_SOURCES). */

#include "osos-2.0.5.h"
#include "../fix.h"

enum { PARTS = 6 };

struct rect {
    int32_t top, left, bottom, right;
};

struct set {
    uint32_t count;
    struct rect rects[PARTS];
};

/* The rects of views below the opaque list, and all others. Joined, a change
 * of the list would look like one from below it. UI task only. */
static struct set below, others;

/* The task that draws the root window. */
static uint32_t ui_task;

/* Another task invalidated a part of the root window. The next rect is drawn
 * whole. */
static volatile uint8_t unknown_part;

static int on_ui_task(void)
{
    return Kernel_GetCurrentTask_thunk() == ui_task;
}

/* The rect being invalidated belongs to a view that does not hold the list, or
 * to a layout request. A request for a view around the list redraws the list
 * too: themes and languages change that way. A layout request that moves the
 * list ends the shield. */
static int from_below, in_layout;

static int empty(const struct rect *rect)
{
    return rect->bottom <= rect->top || rect->right <= rect->left;
}

static int32_t area(const struct rect *rect)
{
    return (rect->bottom - rect->top) * (rect->right - rect->left);
}

static int32_t least(int32_t a, int32_t b)
{
    return a < b ? a : b;
}

static int32_t most(int32_t a, int32_t b)
{
    return a > b ? a : b;
}

static struct rect both(const struct rect *a, const struct rect *b)
{
    return (struct rect){least(a->top, b->top), least(a->left, b->left),
                         most(a->bottom, b->bottom), most(a->right, b->right)};
}

/* Pixels the joined rect has more than the two of them. */
static int32_t waste(const struct rect *a, const struct rect *b)
{
    struct rect joined = both(a, b);
    return area(&joined) - area(a) - area(b);
}

/* A pass over the views costs about as much as drawing this many pixels. */
enum { PASS_PIXELS = 1500 };

static void add(struct set *set, struct rect rect)
{
    if (empty(&rect))
        return;
    for (;;) {
        uint32_t best = set->count;
        int32_t least_waste = PASS_PIXELS;
        for (uint32_t i = 0; i < set->count; i++) {
            int32_t more = waste(&set->rects[i], &rect);
            if (more < least_waste || (best == set->count && set->count == PARTS)) {
                best = i;
                least_waste = more;
            }
        }
        if (best == set->count) {
            set->rects[set->count++] = rect;
            return;
        }
        rect = both(&set->rects[best], &rect);
        set->rects[best] = set->rects[--set->count];
    }
}

static int contains(const struct rect *outer, const struct rect *inner)
{
    return outer->top <= inner->top && outer->left <= inner->left &&
           outer->bottom >= inner->bottom && outer->right >= inner->right;
}

/* Adds what of `rect` lies outside `hole`. */
static void add_outside(struct set *set, const struct rect *rect,
                        const struct rect *hole)
{
    int32_t top = most(rect->top, hole->top),
            bottom = least(rect->bottom, hole->bottom);
    if (top >= bottom ||
        most(rect->left, hole->left) >= least(rect->right, hole->right)) {
        add(set, *rect);
        return;
    }
    add(set, (struct rect){rect->top, rect->left, top, rect->right});
    add(set, (struct rect){bottom, rect->left, rect->bottom, rect->right});
    add(set, (struct rect){top, rect->left, bottom, hole->left});
    add(set, (struct rect){top, hole->right, bottom, rect->right});
}

static uint8_t *root_window(void)
{
    void *view = UI_GetRootView();
    return view ? View_GetWindow(view) : NULL;
}

void dirty_parts_add(const uint8_t *window, const int32_t rect[4])
{
    const struct rect *bounds = (const struct rect *)(window + Window_bounds);
    struct rect part = {most(rect[0], bounds->top), most(rect[1], bounds->left),
                        least(rect[2], bounds->bottom), least(rect[3], bounds->right)};
    if (empty(&part) || window != root_window())
        return;
    if (!on_ui_task()) {
        unknown_part = 1;
        return;
    }
    const struct rect *list = (const struct rect *)list_area();
    add(list && from_below && !contains(list, &part) ? &below : &others, part);
}

void dirty_parts_added(const uint8_t *window)
{
    if (window == root_window() && !on_ui_task())
        unknown_part = 1;
}

/* Now Playing's cover or Cover Flow is among the children and visible. */
static int shows_cover(const uint8_t *view)
{
    uint32_t count = RV_FIELD(view, View_child_count, uint32_t);
    const uint8_t *const *items =
        RV_FIELD(view, View_child_items, const uint8_t *const *);
    for (uint32_t i = 0; items && i < count; i++) {
        const uint8_t *child = items[i];
        if (!child || !View_IsVisible((void *)child) ||
            RV_FIELD(child, View_window, const uint8_t *))
            continue;
        const void *kind = RV_FIELD(child, 0, const void *);
        if (kind == (const void *)GLAlbumArtView_vtable ||
            kind == (const void *)CoverFlowView_vtable ||
            (has_children(child) && shows_cover(child)))
            return 1;
    }
    return 0;
}

static void on_redraw(uint8_t *window, const struct rect *rect, const void *next)
{
    if (window != root_window()) {
        rv_hook_next(next, (uint32_t)window, (uint32_t)rect, 0, 0, 0, 0);
        return;
    }
    uint32_t state = rv_irq_save();
    int whole = unknown_part;
    unknown_part = 0;
    rv_irq_restore(state);
    ui_task = Kernel_GetCurrentTask_thunk();
    struct set now = {0};
    struct rect all = {0}, list;
    int shield = list_shield(window, (int32_t *)&list) && !contains(&list, rect);
    for (uint32_t i = 0; i < others.count; i++) {
        all = now.count ? both(&all, &others.rects[i]) : others.rects[i];
        add(&now, others.rects[i]);
    }
    for (uint32_t i = 0; i < below.count; i++) {
        const struct rect *part = &below.rects[i];
        all = empty(&all) ? *part : both(&all, part);
        if (shield)
            add_outside(&now, part, &list);
        else
            add(&now, *part);
    }
    below.count = others.count = 0;
    int32_t sum = 0;
    for (uint32_t i = 0; i < now.count; i++)
        sum += area(&now.rects[i]) + PASS_PIXELS;
    if (whole || !now.count || !contains(&all, rect) || !contains(rect, &all) ||
        sum - PASS_PIXELS >= area(rect) ||
        !RV_FIELD(UI_GetRootView(), RootView_compositing, uint8_t) ||
        shows_cover(UI_GetRootView())) {
        rv_hook_next(next, (uint32_t)window, (uint32_t)rect, 0, 0, 0, 0);
        return;
    }
    /* Views draw inside this clip during the pass. */
    struct rect *clip = (struct rect *)(window + Window_draw_clip);
    const struct rect kept = *clip;
    for (uint32_t i = 0; i < now.count; i++) {
        *clip = now.rects[i];
        rv_hook_next(next, (uint32_t)window, (uint32_t)&now.rects[i], 0, 0, 0, 0);
    }
    *clip = kept;
}

static void on_invalidate_view(const uint8_t *view, const struct rect *rect,
                               const void *next)
{
    if (!on_ui_task()) {
        rv_hook_next(next, (uint32_t)view, (uint32_t)rect, 0, 0, 0, 0);
        return;
    }
    int before = from_below;
    from_below = in_layout || !holds_list(view);
    rv_hook_next(next, (uint32_t)view, (uint32_t)rect, 0, 0, 0, 0);
    from_below = before;
}

static void on_layout(uint8_t *view, const struct rect *rect, const void *next)
{
    int counts = on_ui_task();
    if (counts)
        in_layout++;
    rv_hook_next(next, (uint32_t)view, (uint32_t)rect, 0, 0, 0, 0);
    if (counts)
        in_layout--;
}

static void on_container_layout(uint8_t *view, const void *next)
{
    int counts = on_ui_task();
    if (counts)
        in_layout++;
    rv_hook_next(next, (uint32_t)view, 0, 0, 0, 0, 0);
    if (counts)
        in_layout--;
}

/* Outside every other filter, so each of them sees the part it changes. */
static const struct rv_hook hooks[] = {
    RV_HOOK_FILTER_AT(RV_SITE_Window_Redraw_entry, on_redraw, -30),
    RV_HOOK_FILTER(RV_SITE_View_InvalidateRect_entry, on_invalidate_view),
    RV_HOOK_FILTER(RV_SITE_View_RequestLayout_InvalidateRect_call, on_layout),
    RV_HOOK_FILTER(RV_SITE_CompositeView_HandleChildLayoutRequest_InvalidateBounds_call,
                   on_container_layout),
};

const struct fix dirty_parts = FIX(hooks);
