/* SPDX-License-Identifier: GPL-3.0-only */

/* main.c's loads on the host: the first right-to-left text reads the outlines
 * off the UI task before the bidi module loads on it. */

#include <assert.h>
#include <stdlib.h>
#include <string.h>

#include "osos-2.0.5.h"
/* No fonts and no root view: the glyph passes stay out of this test. */
static void *no_object[4];
#undef FontCache_Instance
#define FontCache_Instance no_object
#define UI_GetRootView() (root_asked = 1, NULL)
#define UI_GetSelectionModel() NULL
#define Disk_GetPowerState(out) (*(out) = disk_power)
static uint32_t disk_power;
static int root_asked;

/* The build generates the text ids. */
enum {
    RV_TEXT_colour = 1,
    RV_TEXT_flat,
    RV_TEXT_monochrome,
    RV_TEXT_full_colour,
    RV_TEXT_flat_colour,
    RV_TEXT_text_colour,
    RV_TEXT_original,
    RV_TEXT_emoji
};

#include "rv_api.h"
#undef RV_ARM
#define RV_ARM

#include "main.c"
/* Included for its `wanted`, which reset() clears. */
#define wanted order_wanted
#include "bidi_link.c"
#undef wanted

static int allocs, kept, timers, opens, closes, module_loads, outline_loads;
static int fail_open, fail_async, fail_module, fail_alloc, damaged, rtl_setting,
    outlines_here;
static uint32_t free_bytes = 1 << 20, block_bytes;
static void (*timer_done)(void *);
static void (*read_done)(void *, int, uint32_t);
static uint8_t *read_out;

struct rv_timer *(rv_timer_start)(rv_extension_handle owner, uint32_t ms, int repeat,
                                  void (*done)(void *), void *arg)
{
    timers++;
    timer_done = done;
    return (void *)&timers;
}

int(rv_asset_open)(rv_extension_handle owner, const char *name, struct rv_file **file)
{
    if (fail_open)
        return RV_NOT_FOUND;
    opens++;
    *file = (void *)&opens;
    return RV_OK;
}

int(rv_file_read_async)(rv_extension_handle owner, struct rv_file *file, void *out,
                        uint32_t bytes, void (*done)(void *, int, uint32_t), void *arg)
{
    assert(!read_done);
    if (fail_async)
        return RV_CONFLICT;
    assert(bytes >= 4871); /* hebr.outlines */
    read_done = done;
    read_out = out;
    return RV_OK;
}

void(rv_file_close)(rv_extension_handle owner, struct rv_file *file)
{
    closes++;
}

int(rv_module_load)(rv_extension_handle owner, uint32_t module)
{
    module_loads++;
    return fail_module ? RV_NOT_FOUND : RV_OK;
}

static int module_outlines_load(rv_extension_handle owner, int script)
{
    outline_loads++;
    return outlines_here = 1;
}

static int module_outlines_keep(rv_extension_handle owner, int script, uint8_t *data, uint32_t bytes)
{
    assert(!script && bytes == 100 && data[99] == 7);
    rv_free(owner, data);
    if (damaged)
        return 0;
    kept++;
    return outlines_here = 1;
}

static int module_outlines_loaded(int script)
{
    return outlines_here;
}

static const struct bidi_service bidi = {
    .outlines_load = module_outlines_load,
    .outlines_keep = module_outlines_keep,
    .outlines_loaded = module_outlines_loaded,
};

const void *(rv_module_service)(rv_extension_handle owner, uint32_t module)
{
    return &bidi;
}

int32_t(rv_setting_get_int)(rv_extension_handle owner, uint16_t key)
{
    return key == KEY_RTL ? rtl_setting : EMOJI_OFF;
}

int(rv_setting_set_int)(rv_extension_handle owner, uint16_t key, int32_t value)
{
    rtl_setting = value;
    return RV_OK;
}

uint32_t(rv_heap_free_bytes)(void)
{
    return free_bytes - block_bytes;
}

void emoji_mode(rv_extension_handle owner, int mode)
{
}

void *(rv_alloc)(rv_extension_handle owner, uint32_t size)
{
    void *block = size == fail_alloc ? NULL : malloc(size);
    allocs += block != NULL;
    if (block && size == OUTLINES_ROOM)
        block_bytes = size;
    return block;
}

void(rv_free)(rv_extension_handle owner, void *block)
{
    allocs--;
    if (block == ahead.data)
        block_bytes = 0;
    free(block);
}

const void *(rv_extension_service)(const char *id)
{
    return NULL;
}

void(rv_ui_redraw)(rv_extension_handle owner)
{
}

static void fire(void)
{
    void (*done)(void *) = timer_done;
    assert(done);
    timer_done = NULL;
    done(NULL);
}

static void finish_read(int result)
{
    void (*done)(void *, int, uint32_t) = read_done;
    assert(done);
    read_done = NULL;
    if (result == RV_OK)
        read_out[99] = 7;
    done(NULL, result, result == RV_OK ? 100 : 0);
    assert(!ahead.file && !ahead.data && !ahead.bytes);
}

static void reset(void)
{
    assert(!allocs || (allocs == 1 && labels));
    if (labels)
        rv_free(self, labels);
    labels = NULL;
    timers = opens = closes = kept = module_loads = outline_loads = 0;
    fail_open = fail_async = fail_module = rtl_setting = outlines_here = 0;
    fail_alloc = damaged = 0;
    timer_done = NULL;
    read_done = NULL;
    memset(wanted, 0, sizeof wanted);
    memset(seen, 0, sizeof seen);
    memset(stale, 0, sizeof stale);
    held = timer_armed = unordered = 0;
    polls = 0;
    bidi_link(NULL);
    order_wanted = 0;
}

static const char shalom[] = "\xd7\xa9\xd7\x9c\xd7\x95\xd7\x9d";
static const char arabic[] = "\xd8\xb3\xd9\x84\xd8\xa7\xd9\x85";

int main(void)
{
    /* Nothing to load: no read. */
    reset();
    arm(1);
    fire();
    assert(!opens && !module_loads);

    /* The loads wait for the read, also when more text shows meanwhile. The
     * outlines come from it. */
    reset();
    observe(shalom);
    fire();
    assert(opens == 1 && read_done && !module_loads && !outline_loads);
    observe(shalom);
    arm(1);
    fire();
    assert(opens == 1 && !module_loads && !outline_loads && wanted[0]);
    finish_read(RV_OK);
    assert(closes == 1 && module_loads == 1 && kept == 1 && !outline_loads);
    assert(rtl_setting == 1 && stale[0] && labels);

    /* Once loaded, text that shows again reads nothing. */
    stale[0] = 0;
    timer_armed = 0;
    observe(shalom);
    arm(1);
    fire();
    assert(opens == 1 && module_loads == 1 && kept == 1 && !stale[0]);

    /* The setting of an earlier boot asks for the module alone. The outlines
     * are read off the UI task when their text shows: the disk can sleep
     * again by then. */
    reset();
    rtl_setting = 1;
    arm(1);
    fire();
    assert(opens == 1 && !module_loads);
    finish_read(RV_OK);
    assert(module_loads == 1 && !kept && !outline_loads);
    observe(shalom);
    fire();
    assert(opens == 2 && !kept && !outline_loads);
    finish_read(RV_OK);
    assert(module_loads == 1 && kept == 1 && !outline_loads);

    /* A read that fails or cannot start leaves the loads to the UI task. */
    reset();
    observe(shalom);
    fire();
    finish_read(RV_NOT_FOUND);
    assert(closes == 1 && module_loads == 1 && outline_loads == 1);
    reset();
    fail_open = 1;
    observe(shalom);
    fire();
    assert(!closes && module_loads == 1 && outline_loads == 1);
    reset();
    fail_async = 1;
    observe(shalom);
    fire();
    assert(closes == 1 && module_loads == 1 && outline_loads == 1);
    reset();
    fail_alloc = OUTLINES_ROOM;
    observe(shalom);
    fire();
    assert(!opens && module_loads == 1 && outline_loads == 1);

    /* So does a block that finds no room, and a damaged asset. */
    reset();
    fail_alloc = 100;
    observe(shalom);
    fire();
    finish_read(RV_OK);
    assert(module_loads == 1 && !kept && outline_loads == 1);
    reset();
    damaged = 1;
    observe(shalom);
    fire();
    finish_read(RV_OK);
    assert(module_loads == 1 && !kept && outline_loads == 1);

    /* A failed load is held, and the next text tries again with a new read
     * once there is room and the disk is powered. */
    reset();
    fail_open = fail_module = 1;
    observe(shalom);
    fire();
    assert(held && !wanted[0] && module_loads == 1 && !kept && !outline_loads);
    fail_open = fail_module = 0;
    observe(shalom);
    assert(!wanted[0]);
    free_bytes += RETRY_ROOM;
    disk_power = 1;
    observe(shalom);
    fire();
    assert(opens == 1 && module_loads == 1);
    finish_read(RV_OK);
    assert(!held && module_loads == 2 && kept == 1);

    /* A right-to-left mark in Latin text needs the module that orders it. */
    reset();
    char visual[16];
    static const char marked[] = "\xe2\x80\x8fHello!";
    assert(!bidi_wanted());
    assert(bidi_visual(marked, visual, sizeof visual) == marked && bidi_wanted());
    load_order();
    assert(timers == 1);

    /* Right-to-left text without a script of the table needs the module. The
     * views then set their text again in visual order. */
    reset();
    assert(!bidi_starts_rtl(arabic, sizeof arabic) && bidi_wanted());
    arm(1);
    fire();
    assert(opens == 1 && !module_loads);
    root_asked = 0;
    finish_read(RV_OK);
    assert(module_loads == 1 && !kept && !outline_loads && root_asked);
    reset();
    return 0;
}
