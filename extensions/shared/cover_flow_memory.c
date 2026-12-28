/* SPDX-License-Identifier: GPL-3.0-only */

#include "cover_flow_memory.h"
#include "osos-2.0.5.h"
#include "rv_sites.h"
#include "rv_ui.h"

enum { LEFT_MS = 3000 };

static rv_extension_handle self;
static uint32_t bytes;
static void (*on_change)(void *block);
static void *block;
static struct rv_timer *timer;

/* Canvases that open like Cover Flow have its kind and ids of their own. */
static int is_cover_flow(uint8_t kind, uint32_t id)
{
    return kind == LayoutKind_CoverFlow && id >= RES_CoverFlow_Screen_Default &&
           id <= RES_CoverFlow_Screen_BacksideForCapture;
}

static void allocate(void)
{
    if (block)
        return;
    block = rv_alloc(self, bytes);
    if (block)
        on_change(block);
}

/* The message loop calls it, so no frame of Cover Flow is on the stack. */
static void on_left(void *arg)
{
    (void)arg;
    timer = NULL;
    const void *manager = UI_GetLayoutManager();
    if (is_cover_flow(RV_FIELD(manager, LayoutManager_kind, uint8_t),
                      RV_FIELD(manager, LayoutManager_layout, uint32_t)))
        return;
    on_change(NULL);
    rv_free(self, block);
    block = NULL;
}

/* Before each layout is shown, on the UI task. */
static void on_layout(void *layout, const void *next)
{
    if (is_cover_flow(RV_FIELD(layout, Layout_kind, uint8_t),
                      RV_FIELD(layout, Layout_id, uint32_t))) {
        rv_timer_cancel(self, &timer);
        allocate();
    } else if (block && !timer) {
        timer = rv_timer_start(self, LEFT_MS, 0, on_left, NULL);
    }
    rv_hook_next(next, (uint32_t)layout, 0, 0, 0, 0, 0);
}

static const struct rv_hook hook =
    RV_HOOK_FILTER_AT(RV_SITE_UI_LoadLayoutEvents_call, on_layout, -10);

void cover_flow_memory_start(rv_extension_handle handle, uint32_t size,
                             void (*changed)(void *block))
{
    self = handle;
    bytes = size;
    on_change = changed;
    if (rv_hook_bind(handle, &hook) != RV_OK)
        allocate();
}
