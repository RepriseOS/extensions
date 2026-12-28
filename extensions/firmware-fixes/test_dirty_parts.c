/* SPDX-License-Identifier: GPL-3.0-only */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "fixes/dirty_parts.c"

void *const GLAlbumArtView_vtable[1];
void *const CoverFlowView_vtable[1];

enum { WIDTH = 320, HEIGHT = 240 };

static uint8_t view[1024], window[1024], other_window[1024];
static uint32_t task = 7;
static struct rect list;
static int has_list;
static char redraw_site, view_site, layout_site;
/* The rect Apple keeps, and which pixels were drawn. */
static struct rect dirty, invalid;
static uint8_t drawn[HEIGHT][WIDTH];
static int passes;

uint32_t(rv_irq_save)(void)
{
    return 0;
}

void(rv_irq_restore)(uint32_t state)
{
}

uint32_t Kernel_GetCurrentTask_thunk(void)
{
    return task;
}

void *UI_GetRootView(void)
{
    return view;
}

void *View_GetWindow(void *v)
{
    return window;
}

int View_IsVisible(void *v)
{
    return 1;
}

int has_children(const uint8_t *v)
{
    return 0;
}

int holds_list(const uint8_t *v)
{
    return v == view + 1;
}

const int32_t *list_area(void)
{
    return has_list ? (const int32_t *)&list : NULL;
}

int list_shield(const uint8_t *w, int32_t area[4])
{
    memcpy(area, &list, sizeof list);
    return has_list;
}

uint32_t rv_hook_next(const void *next, uint32_t a, uint32_t b, uint32_t c, uint32_t d,
                      uint32_t e, uint32_t f)
{
    if (next == &view_site) {
        dirty = empty(&dirty) ? invalid : both(&dirty, &invalid);
        dirty_parts_add(window, (const int32_t *)&invalid);
        dirty_parts_added(window);
    } else if (next == &redraw_site) {
        const struct rect *clip = (const struct rect *)(window + Window_draw_clip);
        passes++;
        for (int32_t y = clip->top; y < clip->bottom; y++)
            memset(&drawn[y][clip->left], 1, (size_t)(clip->right - clip->left));
    }
    return 0;
}

/* A view invalidates a rect: one that holds the list, or one below it. */
static void change(struct rect rect, int from_list)
{
    invalid = rect;
    on_invalidate_view(view + (from_list ? 1 : 2), &invalid, &view_site);
}

static void draw(void)
{
    struct rect *clip = (struct rect *)(window + Window_draw_clip);
    const struct rect kept = *clip = dirty;
    memset(drawn, 0, sizeof drawn);
    passes = 0;
    on_redraw(window, &dirty, &redraw_site);
    assert(!memcmp(clip, &kept, sizeof kept));
    assert(!below.count && !others.count);
    dirty = (struct rect){0};
}

static int inside(const struct rect *rect, int32_t y, int32_t x)
{
    return y >= rect->top && y < rect->bottom && x >= rect->left && x < rect->right;
}

static int32_t pick(int32_t limit)
{
    return rand() % limit;
}

static struct rect any(void)
{
    int32_t top = pick(HEIGHT), left = pick(WIDTH);
    return (struct rect){top, left, top + 1 + pick(HEIGHT - top),
                         left + 1 + pick(WIDTH - left)};
}

int main(void)
{
    *(struct rect *)(window + Window_bounds) = (struct rect){0, 0, HEIGHT, WIDTH};
    RV_FIELD(view, RootView_compositing, uint8_t) = 1;
    dirty = (struct rect){0, 0, HEIGHT, WIDTH};
    draw(); /* notes the UI task */

    /* Two small places far apart are drawn alone. */
    change((struct rect){0, 280, 20, 320}, 0);
    change((struct rect){200, 0, 240, 60}, 0);
    draw();
    assert(passes == 2 && drawn[0][300] && drawn[239][0] && !drawn[120][160]);

    /* Cover Flow renders all of its picture for each part, so it is drawn once. */
    static uint8_t covers[256];
    static uint8_t *const children[] = {covers};
    RV_FIELD(covers, 0, const void *) = CoverFlowView_vtable;
    RV_FIELD(view, View_child_items, uint8_t *const *) = children;
    RV_FIELD(view, View_child_count, uint32_t) = 1;
    change((struct rect){0, 280, 20, 320}, 0);
    change((struct rect){200, 0, 240, 60}, 0);
    draw();
    assert(passes == 1);
    RV_FIELD(view, View_child_count, uint32_t) = 0;

    /* A part of another task makes the whole rect drawn. */
    change((struct rect){0, 280, 20, 320}, 0);
    task = 8;
    change((struct rect){100, 100, 110, 110}, 0);
    task = 7;
    change((struct rect){200, 0, 240, 60}, 0);
    draw();
    assert(passes == 1 && drawn[105][105] && drawn[120][160]);

    /* The UI draws while another task is between the two calls. The next rect is
     * drawn whole again. */
    task = 8;
    dirty_parts_add(window, (const int32_t *)&(struct rect){100, 100, 110, 110});
    task = 7;
    change((struct rect){0, 280, 20, 320}, 0);
    draw();
    task = 8;
    dirty_parts_added(window);
    task = 7;
    change((struct rect){0, 280, 20, 320}, 0);
    change((struct rect){200, 0, 240, 60}, 0);
    draw();
    assert(passes == 1 && drawn[105][105]);

    /* A layout request of another task leaves the count alone. */
    on_container_layout(view, &layout_site);
    task = 8;
    on_container_layout(view, &layout_site);
    task = 7;
    assert(!in_layout);

    /* Another window is left alone. */
    dirty_parts_add(other_window, (const int32_t *)&(struct rect){0, 0, 9, 9});
    assert(!others.count && !below.count);

    /* Every changed pixel is drawn, except where the list hides a change below
     * it. Nothing outside Apple's rect is drawn. */
    for (int round = 0; round < 4000; round++) {
        struct rect rects[12];
        int from_list[12], count = 1 + pick(12);
        has_list = pick(2);
        list = any();
        for (int i = 0; i < count; i++) {
            rects[i] = any();
            from_list[i] = pick(2);
            if (from_list[i] && has_list) {
                rects[i].top = most(rects[i].top, list.top);
                rects[i].left = most(rects[i].left, list.left);
                rects[i].bottom = least(rects[i].bottom, list.bottom);
                rects[i].right = least(rects[i].right, list.right);
                if (empty(&rects[i]))
                    rects[i] = list;
            }
            change(rects[i], from_list[i]);
            assert(others.count <= PARTS && below.count <= PARTS);
        }
        const struct rect all = dirty;
        draw();
        for (int i = 0; i < count; i++)
            for (int32_t y = rects[i].top; y < rects[i].bottom; y++)
                for (int32_t x = rects[i].left; x < rects[i].right; x++)
                    assert(drawn[y][x] ||
                           (has_list && !from_list[i] && inside(&list, y, x)));
        for (int32_t y = 0; y < HEIGHT; y++)
            for (int32_t x = 0; x < WIDTH; x++)
                assert(!drawn[y][x] || inside(&all, y, x));
    }
    puts("dirty parts: ok");
}
