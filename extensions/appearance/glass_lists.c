/* SPDX-License-Identifier: GPL-3.0-only */

/* Glass over a list: behind the letter that shows while it scrolls fast, and behind the
 * text and the letters of Search. Both lie on the 32-bit layer of the list itself. A
 * redraw paints that layer from the back to the front, so what is behind a pane is
 * there when its first bitmap is drawn. The part to redraw is often smaller than the
 * pane, and outside it the layer has the pane of the last time. So a redraw that touches
 * a pane is made as large as the pane, its shadow and what the edge takes colours from. */

#include "glass_lists.h"
#include "ext.h"
#include "glass_views.h"
#include "osos-2.0.5.h"
#include "rv_libc.h"
#include "rv_sites.h"
#include "rv_ui.h"
#include "rvt.h"
#include "services.h"

enum {
    MARGIN = GLASS_AROUND * GLASS_CELL, /* what the glass reads around the pane */
    TEXT_LEFT = 4,                      /* of the text from the field's left end */
    TEXT_LEFT_ON_GLASS = 9,
    FIELD_WIDTH = 67,
    FIELD_HEIGHT = 26,
    FIELD_LEFT = 7, /* from the corner of the box */
    FIELD_TOP = 21,
};

struct bounds {
    int32_t top, left, bottom, right;
};

/* A pane is drawn in place of a bitmap view, `at` from its corner. The firmware makes
 * the templates once, when it starts, and keeps them. Its screens are not there from the
 * beginning, so a template is found when it is shown. On a screen that is already
 * open, it is found when the pane is drawn. */
static struct over {
    uint8_t element;
    uint8_t plain;     /* Apple's art is drawn, for want of memory. */
    const void *shown; /* The window whose `area` has the last pane. */
    uint32_t template, view_id;
    struct glass_rect at;
    void *view;
    struct bounds area;
} overs[] = {
    {.element = RVT_GLASS_QUICK_SCROLL,
     .template = RES_QuickScroll_Template,
     .view_id = RES_QuickScroll_Background,
     .at = {0, 0, 74, 70}},
    {.element = RVT_GLASS_SEARCH,
     .template = RES_Search_Keyboard_Template,
     .view_id = RES_Search_Overlay_Left_View,
     .at = {0, 13, 280, 42}},
};

static int bound;
static int text_placed; /* the text of Search is where the glass has it */

/* The template has the text twice, the second for what slides out. */
static void place_text(void *template)
{
    int on = bound && glass_pane(RVT_GLASS_SEARCH) != NULL;
    if (!template || on == text_placed)
        return;
    unsigned count = RV_FIELD(template, View_child_count, uint32_t);
    void **views = RV_FIELD(template, View_child_items, void **);
    for (unsigned i = 0; i < count; i++) {
        if (RV_FIELD(views[i], View_id, uint32_t) != RES_Search_Input_Text)
            continue;
        RV_FIELD(views[i], View_constraints + ViewConstraints_left_offset, int32_t) =
            on ? TEXT_LEFT_ON_GLASS : TEXT_LEFT;
        View_RequestLayout(views[i]);
    }
    text_placed = on;
}

static int meet(const struct bounds *a, const struct bounds *b)
{
    return a->top < b->bottom && b->top < a->bottom && a->left < b->right &&
           b->left < a->right;
}

static void include(struct bounds *a, const struct bounds *b)
{
    a->top = a->top < b->top ? a->top : b->top;
    a->left = a->left < b->left ? a->left : b->left;
    a->bottom = a->bottom > b->bottom ? a->bottom : b->bottom;
    a->right = a->right > b->right ? a->right : b->right;
}

/* Cuts `area` to its window, 0 when nothing is left. */
static int cut_area(struct bounds *area, const uint8_t *window)
{
    const struct bounds *all = &RV_FIELD(window, Window_bounds, const struct bounds);
    area->top = area->top > all->top ? area->top : all->top;
    area->left = area->left > all->left ? area->left : all->left;
    area->bottom = area->bottom < all->bottom ? area->bottom : all->bottom;
    area->right = area->right < all->right ? area->right : all->right;
    return area->top < area->bottom && area->left < area->right;
}

/* The pane and its margin in its window, 0 when the window does not show it. */
static int find_area(struct over *o, uint8_t *window, struct bounds *area)
{
    if (!glass_pane(o->element))
        return 0;
    if (!o->view || !View_IsVisible(o->view) || View_GetWindow(o->view) != window)
        return 0;
    View_GetWindowBounds(o->view, &area->top);
    area->top += o->at.top - MARGIN;
    area->left += o->at.left - MARGIN;
    area->bottom = area->top + o->at.height + 2 * MARGIN;
    area->right = area->left + o->at.width + 2 * MARGIN;
    return cut_area(area, window);
}

/* (window, rect): the views of a window draw what is inside `rect`. The window has the
 * same rectangle, which their drawing is cut to. The caller puts that one back. */
static uint32_t widen_redraw(uint8_t *window, const struct bounds *rect,
                             const void *next)
{
    struct bounds wide = *rect, area;
    /* Twice: the part of one pane can reach another. */
    for (unsigned i = 0; i < 2 * RV_COUNT(overs); i++) {
        struct over *o = &overs[i % RV_COUNT(overs)];
        int shows = find_area(o, window, &area);
        /* A pane that is gone or has moved leaves its shadow around the view. */
        int left = o->shown == window && cut_area(&o->area, window);
        if (!(shows && meet(&wide, &area)) && !(left && meet(&wide, &o->area)))
            continue;
        if (left)
            include(&wide, &o->area);
        o->shown = NULL;
        if (shows) {
            include(&wide, &area);
            o->shown = window;
            o->area = area;
        }
    }
    struct bounds *cut = &RV_FIELD(window, Window_draw_clip, struct bounds);
    if (wide.top != rect->top || wide.left != rect->left ||
        wide.bottom != rect->bottom || wide.right != rect->right)
        *cut = wide;
    return rv_hook_next(next, (uint32_t)window, (uint32_t)&wide, 0, 0, 0, 0);
}

static int lower(int a, int b)
{
    return a < b ? a : b;
}

static int higher(int a, int b)
{
    return a > b ? a : b;
}

/* The last pane of Search and what was behind it. The letters lie on the pane, so the
 * wheel redraws it over the same list. It is there while Search shows. */
static struct kept {
    int left, top, width, height;
    struct glass_rect pane; /* the part that the glass changed */
    uint32_t pixels[];      /* what was behind, then that part as it became */
} *kept;

static void drop_kept(void)
{
    rv_free(self, kept);
    kept = NULL;
}

/* 1 when the pane is in the layer again. */
static int put_kept(uint8_t *layer, int stride, int left, int top, int width,
                    int height)
{
    if (!kept || kept->left != left || kept->top != top || kept->width != width ||
        kept->height != height ||
        !glass_same(layer, stride, kept->pixels, width, height))
        return 0;
    const struct glass_rect *p = &kept->pane;
    glass_copy(layer + p->top * stride + p->left * 4, stride,
               (const uint8_t *)(kept->pixels + width * height), p->width * 4, p->width,
               p->height);
    return 1;
}

/* Without memory for it, every redraw draws the pane. */
static void keep_behind(const uint8_t *layer, int stride, int left, int top, int width,
                        int height)
{
    if (kept && (kept->width != width || kept->height != height))
        drop_kept();
    if (!kept)
        kept = rv_alloc(self, sizeof *kept + 2 * (uint32_t)(width * height) *
                                                 sizeof *kept->pixels);
    if (!kept)
        return;
    kept->left = left;
    kept->top = top;
    kept->width = width;
    kept->height = height;
    glass_copy((uint8_t *)kept->pixels, width * 4, layer, stride, width, height);
}

static void keep_pane(const uint8_t *layer, int stride, const struct glass_rect *pane)
{
    if (!kept)
        return;
    kept->pane = *pane;
    glass_copy((uint8_t *)(kept->pixels + kept->width * kept->height), pane->width * 4,
               layer + pane->top * stride + pane->left * 4, stride, pane->width,
               pane->height);
}

/* The part of the layer from (left, top) of the view on, with the pane drawn over it; 0
 * without memory. `field` is the view's surface when the text field of Search is on the
 * pane, which is then kept. */
static int draw_new(const struct over *o, const uint8_t *pane, uint8_t *layer,
                    int stride, int left, int top, int width, int height,
                    const struct surface *field)
{
    int across = (width + 1) & ~1;
    if (!glass_ready())
        return 0;
    uint16_t *picture = rv_alloc(self, (uint32_t)(across * height) * sizeof *picture);
    if (!picture)
        return 0;
    if (field)
        keep_behind(layer, stride, left, top, width, height);
    struct glass_rect at = {(int16_t)(o->at.left - left), (int16_t)(o->at.top - top),
                            o->at.width, o->at.height};
    glass_take(picture, across, width, height, layer, stride);
    struct glass_rect new = glass_paint(picture, width, height, across, &at, pane);
    glass_put(picture + new.top * across + new.left, across, new.width, new.height,
              layer + new.top * stride + new.left * 4, stride);
    rv_free(self, picture);
    if (field) {
        struct glass_bar bar = {.radius = pane[RVT_GLASS_EXTRA + 4]};
        const struct glass_rect place = {FIELD_LEFT, FIELD_TOP, FIELD_WIDTH,
                                         FIELD_HEIGHT};
        memcpy(bar.groove, pane + RVT_GLASS_EXTRA, 4);
        glass_draw_bar(field->pixels, field->stride, &place, 0, &bar, &field->all);
        keep_pane(layer, stride, &new);
    }
    return 1;
}

/* The pane between the list and what is on it; 0 without memory. A view's clip ends at
 * its own edges, but the redraw has all around it, see widen_redraw(). */
static int draw_over(const struct over *o, const uint8_t *pane, const void *view,
                     const void *context)
{
    struct surface s;
    if (!glass_surface(view, context, &s))
        return 1;
    int left = higher(o->at.left - MARGIN, s.all.left);
    int top = higher(o->at.top - MARGIN, s.all.top);
    int width =
        lower(o->at.left + o->at.width + MARGIN, s.all.left + s.all.width) - left;
    int height =
        lower(o->at.top + o->at.height + MARGIN, s.all.top + s.all.height) - top;
    if (width < MARGIN || height < MARGIN)
        return 1;
    uint8_t *layer = s.pixels + top * s.stride + left * 4;
    if (o->element != RVT_GLASS_SEARCH)
        return draw_new(o, pane, layer, s.stride, left, top, width, height, NULL);
    if (!put_kept(layer, s.stride, left, top, width, height))
        return draw_new(o, pane, layer, s.stride, left, top, width, height, &s);
    return 1;
}

static uint32_t show_template(void *view, uint32_t shown, const void *next)
{
    uint32_t id = RV_FIELD(view, View_id, uint32_t);
    for (struct over *o = overs; o < overs + RV_COUNT(overs); o++) {
        if (id != o->template)
            continue;
        o->view = View_FindViewById(view, o->view_id);
        if (o->element != RVT_GLASS_SEARCH)
            continue;
        place_text(view);
        if (!shown)
            drop_kept();
    }
    return rv_hook_next(next, (uint32_t)view, shown, 0, 0, 0, 0);
}

static uint32_t parent_id(const void *view)
{
    const void *parent = RV_FIELD(view, View_parent, const void *);
    return parent ? RV_FIELD(parent, View_id, uint32_t) : 0;
}

/* (context, source, source_rect, rect, alpha, flags): a bitmap view's blit; the site
 * adds the view. The box of Search is made of six. */
static uint32_t draw_bitmap(uint32_t context, uint32_t source, uint32_t source_rect,
                            uint32_t rect, const void *next, uint32_t alpha,
                            uint32_t flags)
{
    const void *view = (const void *)rv_hook_added(next);
    uint32_t id = RV_FIELD(view, View_id, uint32_t);
    for (struct over *o = overs; o < overs + RV_COUNT(overs); o++) {
        const uint8_t *pane = glass_pane(o->element);
        int here = id == o->view_id;
        if (!pane)
            continue;
        if (here && !o->view) {
            o->view = (void *)view;
            if (o->element == RVT_GLASS_SEARCH)
                place_text(RV_FIELD(view, View_parent, void *));
        }
        if (here)
            o->plain = !draw_over(o, pane, view, (const void *)context);
        else if (o->element != RVT_GLASS_SEARCH || parent_id(view) != o->template)
            continue;
        if (!o->plain)
            return 0;
    }
    return rv_hook_next(next, context, source, source_rect, rect, alpha, flags);
}

int glass_lists_hold(const void *view)
{
    if (!bound)
        return 0;
    uint32_t id = RV_FIELD(view, View_id, uint32_t);
    if (id == RES_QuickScroll_Text || id == RES_QuickScroll_123)
        return glass_pane(RVT_GLASS_QUICK_SCROLL) && !overs[0].plain;
    return (id == RES_Search_Input_Text || parent_id(view) == RES_Search_Keyboard) &&
           glass_pane(RVT_GLASS_SEARCH) && !overs[1].plain;
}

/* (context, rgba, view): a text or a mask. */
static uint32_t draw_color(uint32_t context, uint32_t rgba, uint32_t view,
                           const void *next)
{
    if (glass_lists_hold((const void *)view))
        rgba = (uint32_t)main_module->style_color(RVT_ROLE_TEXT);
    return rv_hook_next(next, context, rgba, view, 0, 0, 0);
}

/* (context, rgba, view): a letter to choose. */
static uint32_t key_color(uint32_t context, uint32_t rgba, uint32_t view,
                          const void *next)
{
    if (glass_lists_hold((const void *)view))
        rgba = (uint32_t)main_module->style_color(
            rgba == view + KeyboardView_selected_letter_color ? RVT_ROLE_ON_ACCENT
                                                              : RVT_ROLE_TEXT);
    return rv_hook_next(next, context, rgba, view, 0, 0, 0);
}

/* The dark well behind the letters. */
static uint32_t draw_well(void *view, uint32_t context, uint32_t rect, const void *next)
{
    if (glass_lists_hold(view))
        return 0;
    return rv_hook_next(next, (uint32_t)view, context, rect, 0, 0, 0);
}

static const struct rv_hook hooks[] = {
    /* Before Firmware Fixes, which copies the part that is drawn. */
    RV_HOOK_FILTER_AT(RV_SITE_Window_Redraw_entry, widen_redraw, -20),
    RV_HOOK_FILTER(RV_SITE_TemplateView_SetShown_slot, show_template),
    RV_HOOK_FILTER_AT(RV_SITE_BitmapView_Blit_call, draw_bitmap, -20),
    RV_HOOK_FILTER_AT(RV_SITE_BitmapView_TileBlit_call, draw_bitmap, -20),
    /* Before the colours of render.c. */
    RV_HOOK_FILTER_AT(RV_SITE_TextView_DrawColor_call, draw_color, -20),
    RV_HOOK_FILTER_AT(RV_SITE_BitmapView_DrawColor_call, draw_color, -20),
    RV_HOOK_FILTER_AT(RV_SITE_KeyboardView_DrawColor_call, key_color, -20),
    RV_HOOK_FILTER(RV_SITE_KeyboardView_Draw_Well_call, draw_well),
};

int glass_lists_follow(int wanted)
{
    bound = glass_bind(hooks, RV_COUNT(hooks), bound, wanted);
    drop_kept(); /* the look can be another */
    const void *box = overs[1].view;
    if (box)
        place_text(RV_FIELD(box, View_parent, void *));
    return bound;
}
