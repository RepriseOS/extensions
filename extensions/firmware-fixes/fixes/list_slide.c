/* SPDX-License-Identifier: GPL-3.0-only */

/* A list that changes its rows slides: UI_AnimateSharedInstance puts the old
 * rows (the linked view) and the new ones in a window each, draws both and
 * copies them into the root window on every tick. When the slide ends it
 * deletes the windows and draws the new rows again into the root window.
 *
 * The root window shows the old rows when the slide starts, so their window
 * gets its pixels from there. When the slide ends, the window of the new rows
 * is copied to its place and the root window draws nothing. In both cases the
 * rows that changed since they were drawn are drawn again. Both need a list
 * that fills its area with opaque pixels and has nothing visible above it.
 * Everything else takes Apple's way.
 *
 * Built as ARM (main_ARM_SOURCES). */

#include "osos-2.0.5.h"
#include "../fix.h"

/* View_IsVisible tests these bits of View_flags. */
enum { VISIBLE_MASK = 0x1800, VISIBLE = 0x800 };

/* A view with any of these draws a background or a frame. */
enum {
    DRAWS = ViewFlags_FrameColor | ViewFlags_FrameStyle | ViewFlags_BackgroundStyle |
    0x4
};

struct rect {
    int32_t top, left, bottom, right;
};

typedef const uint8_t *(*linked_view_fn)(const uint8_t *view);

/* The parts of a window drawn too early, in window coordinates. */
struct changes {
    uint32_t count;
    struct rect rects[4];
};

/* The window of the new rows while they slide. */
static struct {
    uint8_t *window;
    struct changes changes;
} incoming;

/* The list whose last copy into the root window was opaque throughout. */
static const uint8_t *opaque_view;
static struct rect opaque_area;

/* The views around that list, up to the root view. */
static const uint8_t *holders[6];

/* Where something else was drawn over that list, until the root window draws
 * there again. A pane can leave a shadow around it when it is hidden. */
static struct rect overdrawn;

/* The end of a slide invalidates a list that is already in the root window. */
static int in_place;

/* The place of that list in the root window when the transition began, empty
 * when the root window did not show it whole, and the part still to draw. */
static struct rect outgoing_area, outgoing_dirty;

static int empty(const struct rect *rect)
{
    return rect->bottom <= rect->top || rect->right <= rect->left;
}

static int overlaps(const struct rect *a, const struct rect *b)
{
    return a->top < b->bottom && b->top < a->bottom && a->left < b->right &&
           b->left < a->right;
}

static int contains(const struct rect *outer, const struct rect *inner)
{
    return outer->top <= inner->top && outer->left <= inner->left &&
           outer->bottom >= inner->bottom && outer->right >= inner->right;
}

static int visible(const uint8_t *view)
{
    return (RV_FIELD(view, View_flags, uint32_t) & VISIBLE_MASK) == VISIBLE;
}

static int same(const struct rect *a, const struct rect *b)
{
    return contains(a, b) && contains(b, a);
}

static void unite(struct rect *to, const struct rect *rect)
{
    if (empty(to)) {
        *to = *rect;
        return;
    }
    to->top = to->top < rect->top ? to->top : rect->top;
    to->left = to->left < rect->left ? to->left : rect->left;
    to->bottom = to->bottom > rect->bottom ? to->bottom : rect->bottom;
    to->right = to->right > rect->right ? to->right : rect->right;
}

static void clip_to(struct rect *rect, const struct rect *outer)
{
    rect->top = rect->top > outer->top ? rect->top : outer->top;
    rect->left = rect->left > outer->left ? rect->left : outer->left;
    rect->bottom = rect->bottom < outer->bottom ? rect->bottom : outer->bottom;
    rect->right = rect->right < outer->right ? rect->right : outer->right;
}

static void add_change(struct changes *changes, const struct rect *rect)
{
    if (empty(rect))
        return;
    for (uint32_t i = 0; i < changes->count; i++)
        if (contains(&changes->rects[i], rect))
            return;
    if (changes->count < 4)
        changes->rects[changes->count++] = *rect;
    else
        unite(&changes->rects[3], rect);
}

int has_children(const uint8_t *view)
{
    uint32_t clipped = (uint32_t)RV_METHOD(view, View_draw_clipped_method, void *);
    return clipped == ADDR_CompositeView_DrawClipped ||
           clipped == ADDR_TemplateView_DrawClipped;
}

/* A container that draws its children and nothing else. */
static int plain_container(const uint8_t *view)
{
    return has_children(view) &&
           (uint32_t)RV_METHOD(view, View_draw_method, void *) == ADDR_View_Draw &&
           !(RV_FIELD(view, View_flags, uint32_t) & DRAWS);
}

struct search {
    const uint8_t *view;
    const struct rect *area;
    int found;
    struct rect cover; /* the views above it, empty when there are none */
};

static void search_view(const uint8_t *view, struct search *search);

static void search_children(const uint8_t *view, struct search *search)
{
    uint32_t count = RV_FIELD(view, View_child_count, uint32_t);
    const uint8_t *const *items =
        RV_FIELD(view, View_child_items, const uint8_t *const *);
    for (uint32_t i = 0; items && i < count; i++)
        if (items[i])
            search_view(items[i], search);
}

static void search_view(const uint8_t *view, struct search *search)
{
    if (!visible(view))
        return;
    if (view == search->view)
        search->found = 1;
    else if (RV_FIELD(view, View_window, const uint8_t *))
        return;
    else if (plain_container(view))
        search_children(view, search);
    else if (search->found &&
             overlaps((const struct rect *)(view + View_bounds), search->area))
        unite(&search->cover, (const struct rect *)(view + View_bounds));
}

/* The list is on the screen and no visible view reaches into its area from
 * above. Views are drawn in the order of View_child_items. The search compares
 * the address of the list only, so a deleted one is not found. */
static int on_top(const uint8_t *view, const struct rect *area)
{
    struct search search = {view, area, 0, {0}};
    search_children(UI_GetRootView(), &search);
    return search.found && empty(&search.cover);
}

typedef int (*match_fn)(const uint8_t *view, const uint8_t *wanted);

/* One of the children matches. */
static int any_child(const uint8_t *view, match_fn match, const uint8_t *wanted)
{
    uint32_t count = RV_FIELD(view, View_child_count, uint32_t);
    const uint8_t *const *items =
        RV_FIELD(view, View_child_items, const uint8_t *const *);
    for (uint32_t i = 0; items && i < count; i++)
        if (items[i] && match(items[i], wanted))
            return 1;
    return 0;
}

static int is_view(const uint8_t *view, const uint8_t *wanted)
{
    return view == wanted;
}

static int linked_into(const uint8_t *list, const uint8_t *wanted)
{
    const uint8_t *linked =
        RV_METHOD(list, View_linked_view_method, linked_view_fn)(list);
    const uint8_t *parent =
        linked ? RV_FIELD(linked, View_parent, const uint8_t *) : NULL;
    return parent && RV_FIELD(parent, View_parent, const uint8_t *) == wanted;
}

static int holds_link(const uint8_t *view, const uint8_t *wanted)
{
    return has_children(view) && any_child(view, linked_into, wanted);
}

/* The view shows the old rows of the opaque list. A window belongs to a
 * container two levels above its list, and the list of the opaque view is
 * linked to the one in this view. Both containers have the same parent. */
static int shows_old_rows(const uint8_t *view)
{
    const uint8_t *parent = RV_FIELD(view, View_parent, const uint8_t *);
    return parent && opaque_view && any_child(parent, is_view, opaque_view) &&
           has_children(opaque_view) && any_child(opaque_view, holds_link, view);
}

/* Adds the area of each visible view in this one that covers only a part of
 * `area`. The scroll indicator is one, and the old rows slide without it. */
static void add_small_views(const uint8_t *view, const struct rect *area,
                            struct rect *to)
{
    uint32_t count = RV_FIELD(view, View_child_count, uint32_t);
    const uint8_t *const *items =
        RV_FIELD(view, View_child_items, const uint8_t *const *);
    for (uint32_t i = 0; items && i < count; i++) {
        const uint8_t *child = items[i];
        if (!child || !visible(child))
            continue;
        if (plain_container(child))
            add_small_views(child, area, to);
        else if (!contains((const struct rect *)(child + View_bounds), area))
            unite(to, (const struct rect *)(child + View_bounds));
    }
}

static uint8_t *root_window(void)
{
    void *view = UI_GetRootView();
    return view ? View_GetWindow(view) : NULL;
}

/* Draws a part of the window, given in window coordinates, the way
 * RootView_Composite does. */
static void redraw_part(uint8_t *window, const struct rect *rect)
{
    uint8_t *composing = (uint8_t *)UI_GetRootView() + RootView_compositing;
    struct rect *clip = (struct rect *)(window + Window_draw_clip);
    const uint8_t was = *composing;
    const struct rect kept = *clip;
    *composing = 1;
    *clip = *rect;
    Window_Redraw(window, (const int32_t *)rect);
    *clip = kept;
    *composing = was;
}

/* Copies width by height pixels and returns the AND of all of them. */
static uint32_t copy_area(uint8_t *to, uint32_t to_stride, const uint8_t *from,
                          uint32_t from_stride, uint32_t width, uint32_t height)
{
    uint32_t all = 0xffffffff;
    while (height--) {
        uint32_t *target = (uint32_t *)to;
        const uint32_t *source = (const uint32_t *)from;
        uint32_t words = width;
#ifdef __arm__
        for (; words >= 8; words -= 8)
            __asm__ volatile("ldmia %1!, {r3-r6, r8-r10, r12}\n\t"
                             "and %2, %2, r3\n\t"
                             "and %2, %2, r4\n\t"
                             "and %2, %2, r5\n\t"
                             "and %2, %2, r6\n\t"
                             "and %2, %2, r8\n\t"
                             "and %2, %2, r9\n\t"
                             "and %2, %2, r10\n\t"
                             "and %2, %2, r12\n\t"
                             "stmia %0!, {r3-r6, r8-r10, r12}"
                             : "+r"(target), "+r"(source), "+r"(all)
                             :
                             : "r3", "r4", "r5", "r6", "r8", "r9", "r10", "r12",
                               "memory");
#endif
        while (words--) {
            all &= *source;
            *target++ = *source++;
        }
        to += to_stride;
        from += from_stride;
    }
    return all;
}

/* The list window's bitmap and the part of the root bitmap below it, when both
 * have 32-bit pixels and the part lies inside. */
struct surfaces {
    uint8_t *root, *list;
    uint32_t root_stride, list_stride, width, height;
    const uint8_t *root_bitmap;
};

static int find_surfaces(const uint8_t *window, const struct rect *area,
                         struct surfaces *out)
{
    const uint8_t *root = RV_FIELD(window, Window_parent_window, const uint8_t *);
    if (!root || root != root_window())
        return 0;
    const uint8_t *to = RV_FIELD(root, Window_draw_bitmap, const uint8_t *);
    const uint8_t *from = RV_FIELD(window, Window_draw_bitmap, const uint8_t *);
    if (!to || !from || RV_FIELD(to, Bitmap_bits_per_pixel, uint32_t) != 32 ||
        RV_FIELD(from, Bitmap_bits_per_pixel, uint32_t) != 32)
        return 0;
    const struct rect *outer = (const struct rect *)(to + Bitmap_bounds);
    const struct rect *inner = (const struct rect *)(from + Bitmap_bounds);
    if (empty(area) || !contains(outer, area) || inner->top || inner->left ||
        inner->bottom != area->bottom - area->top ||
        inner->right != area->right - area->left)
        return 0;
    out->root_bitmap = to;
    out->root_stride = RV_FIELD(to, Bitmap_stride, uint32_t);
    out->list_stride = RV_FIELD(from, Bitmap_stride, uint32_t);
    out->root = RV_FIELD(to, Bitmap_pixels, uint8_t *) +
                (uint32_t)(area->top - outer->top) * out->root_stride +
                (uint32_t)(area->left - outer->left) * 4;
    out->list = RV_FIELD(from, Bitmap_pixels, uint8_t *);
    out->width = (uint32_t)inner->right;
    out->height = (uint32_t)inner->bottom;
    return 1;
}

/* The view is the opaque list or holds it. Only addresses are compared. */
int holds_list(const uint8_t *view)
{
    if (view == opaque_view)
        return 1;
    for (uint32_t i = 0; i < sizeof(holders) / sizeof(holders[0]); i++)
        if (holders[i] == view)
            return 1;
    return 0;
}

const int32_t *list_area(void)
{
    return opaque_view ? (const int32_t *)&opaque_area : NULL;
}

/* The opaque list still hides everything below it in the root window. During a
 * slide it has a window of its own and does not. */
int list_shield(const uint8_t *window, int32_t area[4])
{
    if (!opaque_view || window != root_window() || !empty(&overdrawn) ||
        !on_top(opaque_view, &opaque_area) ||
        RV_FIELD(opaque_view, View_window, const uint8_t *) ||
        !same((const struct rect *)(opaque_view + View_bounds), &opaque_area))
        return 0;
    *(struct rect *)area = opaque_area;
    return 1;
}

/* Something that is no view was drawn into this part of a bitmap. */
void list_overdrawn(const uint8_t *bitmap, const int32_t rect[4])
{
    const struct rect *drawn = (const struct rect *)rect;
    const uint8_t *root = opaque_view ? root_window() : NULL;
    if (root && bitmap == RV_FIELD(root, Window_draw_bitmap, const uint8_t *) &&
        overlaps(drawn, &opaque_area))
        unite(&overdrawn, drawn);
}

/* UI_TransitionToLayout ends a running transition first, then changes views. */
static void on_finish_running(void *manager, const void *next)
{
    rv_hook_next(next, (uint32_t)manager, 0, 0, 0, 0, 0);
    outgoing_area = (struct rect){0};
    const uint8_t *root = root_window();
    if (!opaque_view || !root || !empty(&overdrawn))
        return;
    struct rect area = opaque_area;
    if (!on_top(opaque_view, &area) ||
        !same((const struct rect *)(opaque_view + View_bounds), &area))
        return;
    outgoing_area = area;
    outgoing_dirty = *(const struct rect *)(root + Window_dirty_rect);
    add_small_views(opaque_view, &area, &outgoing_dirty);
}

static void on_draw_outgoing(uint8_t *window, const void *next)
{
    const uint8_t *view = RV_FIELD(window, Window_view, const uint8_t *);
    struct surfaces at;
    if (view && !empty(&outgoing_area) && shows_old_rows(view) &&
        same((const struct rect *)(view + View_bounds), &outgoing_area) &&
        !RV_FIELD(window, Window_redraw_held, uint8_t) &&
        find_surfaces(window, &outgoing_area, &at)) {
        copy_area(at.list, at.list_stride, at.root, at.root_stride, at.width,
                  at.height);
        if (overlaps(&outgoing_dirty, &outgoing_area)) {
            struct rect part = {outgoing_dirty.top - outgoing_area.top,
                                outgoing_dirty.left - outgoing_area.left,
                                outgoing_dirty.bottom - outgoing_area.top,
                                outgoing_dirty.right - outgoing_area.left};
            clip_to(&part, (const struct rect *)(window + Window_bounds));
            redraw_part(window, &part);
        }
        RV_FIELD(window, Window_redraw_held, uint8_t) = 1;
        return;
    }
    rv_hook_next(next, (uint32_t)window, 0, 0, 0, 0, 0);
}

/* Creating the window marked all of it dirty, and drawing it leaves that. A
 * rect invalidated during the draw or after it is a change. */
static void on_draw_incoming(uint8_t *window, const void *next)
{
    incoming.window = window;
    incoming.changes.count = 0;
    rv_hook_next(next, (uint32_t)window, 0, 0, 0, 0, 0);
    Lock_Acquire(window + Window_dirty_lock);
    RV_FIELD(window, Window_dirty_rect, struct rect) = (struct rect){0};
    Lock_Release(window + Window_dirty_lock);
}

static void on_invalidate(uint8_t *window, const struct rect *rect, const void *next)
{
    if (window == incoming.window)
        add_change(&incoming.changes, rect);
    if (!in_place)
        dirty_parts_add(window, (const int32_t *)rect);
    rv_hook_next(next, (uint32_t)window, (uint32_t)rect, 0, 0, 0, 0);
    dirty_parts_added(window);
}

static void on_redraw(uint8_t *window, const struct rect *rect, const void *next)
{
    rv_hook_next(next, (uint32_t)window, (uint32_t)rect, 0, 0, 0, 0);
    if (opaque_view && window == root_window() && overlaps(rect, &opaque_area)) {
        struct search search = {opaque_view, &opaque_area, 0, {0}};
        search_children(UI_GetRootView(), &search);
        if (!search.found ||
            !same((const struct rect *)(opaque_view + View_bounds), &opaque_area))
            opaque_view = NULL;
        else if (!empty(&search.cover))
            unite(&overdrawn, &search.cover);
        else if (contains(rect, &overdrawn))
            overdrawn = (struct rect){0};
    }
}

/* Draws the changed rows of the new list in its window, unless that is most of
 * the list. */
static int bring_up_to_date(uint8_t *window)
{
    const struct changes *changes = &incoming.changes;
    const struct rect *bounds = (const struct rect *)(window + Window_bounds);
    int32_t height = 0;
    for (uint32_t i = 0; i < changes->count; i++)
        height += changes->rects[i].bottom - changes->rects[i].top;
    if (height * 4 > (bounds->bottom - bounds->top) * 3)
        return 0;
    RV_FIELD(window, Window_redraw_held, uint8_t) = 0;
    for (uint32_t i = 0; i < changes->count; i++) {
        struct rect part = changes->rects[i];
        clip_to(&part, bounds);
        if (!empty(&part))
            redraw_part(window, &part);
    }
    return 1;
}

static void on_delete_window(uint8_t *view, const void *next)
{
    uint8_t *window = RV_FIELD(view, View_window, uint8_t *);
    if (!window || window != incoming.window) {
        rv_hook_next(next, (uint32_t)view, 0, 0, 0, 0, 0);
        return;
    }
    const struct rect area = *(const struct rect *)(view + View_bounds);
    const uint8_t *parent = RV_FIELD(view, View_parent, const uint8_t *);
    struct surfaces at;
    int copied = 0;
    if (RV_FIELD(window, Window_alpha, uint8_t) == 0xff && parent &&
        contains((const struct rect *)(parent + CompositeView_visible_bounds), &area) &&
        on_top(view, &area) && find_surfaces(window, &area, &at) &&
        bring_up_to_date(window)) {
        uint32_t all = copy_area(at.root, at.root_stride, at.list, at.list_stride,
                                 at.width, at.height);
        frame_copy_changed(at.root_bitmap, (const int32_t *)&area);
        copied = all >> 24 == 0xff;
    }
    incoming.window = NULL;
    opaque_view = copied ? view : NULL;
    for (uint32_t i = 0; i < sizeof(holders) / sizeof(holders[0]); i++) {
        holders[i] = parent;
        parent = parent ? RV_FIELD(parent, View_parent, const uint8_t *) : NULL;
    }
    if (parent)
        opaque_view = NULL;
    opaque_area = area;
    overdrawn = (struct rect){0};
    if (!copied) {
        rv_hook_next(next, (uint32_t)view, 0, 0, 0, 0, 0);
        return;
    }
    uint8_t *root = root_window();
    struct rect *dirty = (struct rect *)(root + Window_dirty_rect);
    const struct rect before = *dirty;
    in_place = 1;
    rv_hook_next(next, (uint32_t)view, 0, 0, 0, 0, 0);
    in_place = 0;
    Lock_Acquire(root + Window_dirty_lock);
    /* The union with the list, and nothing another task added. */
    struct rect joined = before;
    unite(&joined, &area);
    if (same(&joined, dirty))
        *dirty = before;
    RV_FIELD(root, Window_force_present, uint8_t) = 1;
    Lock_Release(root + Window_dirty_lock);
}

static const struct rv_hook hooks[] = {
    RV_HOOK_FILTER(RV_SITE_UI_TransitionToLayout_FinishRunningAnimations_call,
                   on_finish_running),
    RV_HOOK_FILTER(RV_SITE_UI_AnimateSharedInstance_HoldLinkedWindow_call,
                   on_draw_outgoing),
    RV_HOOK_FILTER(RV_SITE_UI_AnimateSharedInstance_HoldWindow_call, on_draw_incoming),
    RV_HOOK_FILTER(RV_SITE_Window_Redraw_entry, on_redraw),
    RV_HOOK_FILTER(RV_SITE_AnimationEndAction_Run_DeleteWindow_call, on_delete_window),
    RV_HOOK_FILTER(RV_SITE_Window_InvalidateRect_entry, on_invalidate),
};

const struct fix list_slide = FIX(hooks);
