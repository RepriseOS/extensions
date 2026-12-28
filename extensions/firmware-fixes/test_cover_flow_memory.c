/* SPDX-License-Identifier: GPL-3.0-only */

/* When the extensions that draw in Cover Flow have their memory. */

#include <assert.h>
#include <stdio.h>

#include "../shared/cover_flow_memory.c"

enum { MENU, FLOW, BACKSIDE, CANVAS, BYTES = 100 };

static const struct {
    uint8_t kind;
    uint32_t id;
} layouts[] = {
    [MENU] = {LayoutKind_Menu, RES_CoverFlow_Screen_Default - 1},
    [FLOW] = {LayoutKind_CoverFlow, RES_CoverFlow_Screen_Default},
    [BACKSIDE] = {LayoutKind_CoverFlow, RES_CoverFlow_Screen_BacksideForCapture},
    [CANVAS] = {LayoutKind_CoverFlow, 0x71000001},
};

static uint8_t manager[256], layout[64], heap[BYTES];
static int allocations, frees, refuse, no_site;
static void *given;
static void (*fire)(void *);

void *UI_GetLayoutManager(void)
{
    return manager;
}

void *(rv_alloc)(rv_extension_handle extension, uint32_t size)
{
    assert(!extension && size == BYTES && allocations == frees);
    if (refuse)
        return NULL;
    allocations++;
    return heap;
}

void(rv_free)(rv_extension_handle extension, void *freed)
{
    assert(!extension && freed == heap && !given);
    frees++;
}

struct rv_timer *(rv_timer_start)(rv_extension_handle extension, uint32_t ms,
                                  void (*callback)(void *arg), void *arg)
{
    assert(!extension && ms == LEFT_MS && !arg && !fire);
    fire = callback;
    return (struct rv_timer *)&fire;
}

void(rv_timer_stop)(rv_extension_handle extension, struct rv_timer **stopped)
{
    assert(!extension);
    if (!*stopped)
        return;
    assert(*stopped == (struct rv_timer *)&fire && fire);
    *stopped = NULL;
    fire = NULL;
}

int(rv_hook_bind)(rv_extension_handle extension, const struct rv_hook *with)
{
    assert(!extension && with == &hook);
    return no_site ? RV_BAD_SITE : RV_OK;
}

uint32_t(rv_hook_next)(const void *next, uint32_t a, uint32_t b, uint32_t c, uint32_t d,
                       uint32_t e, uint32_t f)
{
    (void)a;
    assert(next == manager && !b && !c && !d && !e && !f);
    return 0;
}

static void changed(void *with)
{
    given = with;
}

static void is_shown(int which)
{
    manager[LayoutManager_kind] = layouts[which].kind;
    RV_FIELD(manager, LayoutManager_layout, uint32_t) = layouts[which].id;
}

static void show(int which)
{
    layout[Layout_kind] = layouts[which].kind;
    RV_FIELD(layout, Layout_id, uint32_t) = layouts[which].id;
    on_layout(layout, manager);
    is_shown(which);
}

static void run_timer(void)
{
    void (*callback)(void *) = fire;
    assert(callback);
    fire = NULL;
    callback(NULL);
}

int main(void)
{
    cover_flow_memory_start(NULL, BYTES, changed);
    show(MENU);
    assert(!allocations && !fire);
    refuse = 1;
    show(FLOW);
    show(MENU);
    assert(!given && !fire);
    refuse = 0;
    show(FLOW);
    show(BACKSIDE);
    show(FLOW);
    assert(given == heap && allocations == 1 && !fire);
    show(MENU); /* back before the timer */
    show(FLOW);
    assert(given && allocations == 1 && !fire);
    show(MENU);
    show(MENU);
    assert(given);
    run_timer();
    assert(!given && frees == 1);
    show(FLOW);
    assert(given && allocations == 2);
    show(MENU);
    is_shown(FLOW); /* Cover Flow stayed */
    run_timer();
    assert(given && frees == 1);
    show(MENU);
    run_timer();
    assert(!given && frees == 2);

    /* A canvas with Cover Flow's kind needs no block and keeps none. */
    show(CANVAS);
    assert(!given && !fire);
    show(FLOW);
    show(CANVAS);
    run_timer();
    assert(!given && allocations == 3 && frees == 3);

    no_site = 1; /* an older core */
    cover_flow_memory_start(NULL, BYTES, changed);
    assert(given && allocations == 4);
    puts("cover flow memory passed");
}
