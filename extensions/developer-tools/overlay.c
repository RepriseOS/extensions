/* SPDX-License-Identifier: GPL-3.0-only */

/* Figures for developers in a strip at the bottom of the screen.
 *
 * The strip is a surface of its own on display layer 4, in front of the
 * other layers. The screens below it are not redrawn. Apple's firmware uses
 * the layer for its own debug strip alone, with the files _show_fps and
 * _show_memory. */

#include "osos-2.0.5.h"
#include "rv_api.h"
#include "rv_debug.h"
#include "rv_firmware.h"
#include "rv_sites.h"
#include "rv_ui.h"
#include "tools.h"

enum { PERFORMANCE = 1, MEMORY = 2 };

enum {
    LCD_WIDTH = 320,
    LCD_HEIGHT = 240,
    LAYER = 4,
    LCD_OUTPUT = 0,
    UPDATE_MS = 500,
    /* The layers of one picture are committed closer together than this. */
    PICTURE_US = 5000,
    /* Apple's governor counts the load over this time. */
    LOAD_US = 100000,
    HISTORY = 4,
    /* Glyphs are 3 x 5 cells of SCALE pixels. */
    SCALE = 2,
    ADVANCE = 4 * SCALE,
    LINE = 5 * SCALE + 2,
    /* Between a name and its value. */
    GAP = 4,
    LINE_1 = 1,
    LINE_2 = LINE_1 + LINE,
    HEIGHT = LINE_2 + LINE,
    MARGIN = 4,
    /* From the left edge of a group to its second column. */
    PERFORMANCE_COLUMN = 66,
    MEMORY_COLUMN = 98,
    PERFORMANCE_WIDTH = 146,
};

rv_extension_handle self;
static struct rv_timer *timer;
static void *layer;
/* On the iPod this layer ignores the alpha byte. Black shows the screen below, and
 * every other color covers it. */
#define CLEAR 0x00000000u
#define DARK 0xff202020u
#define VALUE 0xff60ff70u
#define LABEL 0xffffc040u /* names and units */
static uint32_t *pixels;
static int shown;

/* Layers are committed on the UI task and, for videos, on others. */
static volatile uint32_t pictures, picture_at;

/* `own_us` is the strip's share of the current pass. */
static uint32_t pass_at, own_us, longest_us;
static uint8_t in_pass;

static uint32_t load_at, load_sum, load_count;

static uint32_t updated_at, updated_pictures;

static struct {
    uint32_t pictures, us, longest_us;
} history[HISTORY];

static unsigned newest;

/* Five rows from the top, bit 2 is the left column. */
static const struct {
    char character;
    uint8_t rows[5];
} font[] = {
    {'0', {7, 5, 5, 5, 7}}, {'1', {2, 6, 2, 2, 7}}, {'2', {7, 1, 7, 4, 7}},
    {'3', {7, 1, 3, 1, 7}}, {'4', {5, 5, 7, 1, 1}}, {'5', {7, 4, 7, 1, 7}},
    {'6', {7, 4, 7, 5, 7}}, {'7', {7, 1, 1, 2, 2}}, {'8', {7, 5, 7, 5, 7}},
    {'9', {7, 5, 7, 1, 7}}, {'%', {5, 1, 2, 4, 5}}, {'A', {2, 5, 7, 5, 5}},
    {'B', {6, 5, 6, 5, 6}}, {'C', {7, 4, 4, 4, 7}}, {'E', {7, 4, 6, 4, 7}},
    {'F', {7, 4, 6, 4, 4}}, {'H', {5, 5, 7, 5, 5}}, {'K', {5, 5, 6, 5, 5}},
    {'L', {4, 4, 4, 4, 7}}, {'M', {5, 7, 7, 5, 5}}, {'O', {7, 5, 5, 5, 7}},
    {'P', {7, 5, 7, 4, 4}}, {'R', {6, 5, 6, 5, 5}}, {'S', {3, 4, 2, 1, 6}},
    {'T', {7, 2, 2, 2, 2}}, {'U', {5, 5, 5, 5, 7}}, {'X', {5, 5, 2, 5, 5}},
    {'Z', {7, 1, 2, 4, 7}},
};

/* One cell of a glyph, larger by `border` pixels on each side. */
static void draw_cell(int x, int y, int border, uint32_t color)
{
    for (int row = y - border; row < y + SCALE + border; row++)
        for (int column = x - border; column < x + SCALE + border; column++)
            pixels[row * LCD_WIDTH + column] = color;
}

/* With a dark outline, which fits between two characters and between two lines. */
static int draw_text(int x, int y, const char *text, uint32_t color)
{
    for (; *text; text++, x += ADVANCE) {
        const uint8_t *rows = NULL;
        for (unsigned i = 0; i < RV_COUNT(font); i++)
            if (font[i].character == *text)
                rows = font[i].rows;
        if (!rows || x < 1 || x + ADVANCE > LCD_WIDTH)
            continue;
        for (int border = 1; border >= 0; border--)
            for (int row = 0; row < 5; row++)
                for (int column = 0; column < 3; column++)
                    if (rows[row] >> (2 - column) & 1)
                        draw_cell(x + column * SCALE, y + row * SCALE, border,
                                  border ? DARK : color);
    }
    return x;
}

static void draw_figure(int x, int y, const char *name, uint32_t value,
                        const char *unit)
{
    char digits[11];
    int i = sizeof digits - 1;
    digits[i] = 0;
    do {
        digits[--i] = (char)('0' + value % 10);
        value /= 10;
    } while (value);
    x = draw_text(x, y, name, LABEL) + GAP;
    x = draw_text(x, y, digits + i, VALUE);
    draw_text(x, y, unit, LABEL);
}

/* Takes the governor's last count. Its idle tasks run at the lowest priority. */
static void sample_load(uint32_t now)
{
    if (load_count && now - load_at < LOAD_US)
        return;
    uint32_t busy = CpuSpeed_state[CpuSpeedState_busy_ticks / 4];
    uint32_t total = busy + CpuSpeed_state[CpuSpeedState_idle_ticks / 4];
    /* The governor clears both before it counts again. */
    if (!total)
        return;
    load_at = now;
    load_sum += busy * 100 / total;
    load_count++;
}

static void draw_performance(int x)
{
    uint32_t recent = 0, us = 0, longest = 0;
    for (unsigned i = 0; i < HISTORY; i++) {
        unsigned age = (newest + HISTORY - i) % HISTORY;
        if (age < 2) {
            recent += history[i].pictures;
            us += history[i].us;
        }
        if (history[i].longest_us > longest)
            longest = history[i].longest_us;
    }
    uint32_t ms = us / 1000;
    uint32_t level = CpuSpeed_level & 3;
    uint32_t divider = CpuSpeed_dividers[level][0];
    draw_figure(x, LINE_1, "FPS", ms ? (recent * 1000 + ms / 2) / ms : 0, "");
    draw_figure(x + PERFORMANCE_COLUMN, LINE_1, "MAX", longest / 1000, "MS");
    draw_figure(x, LINE_2, "CPU", load_count ? load_sum / load_count : 0, "%");
    draw_figure(x + PERFORMANCE_COLUMN, LINE_2, "MHZ",
                divider ? SocClock_source_mhz[2] / divider : 0, "");
}

static uint32_t largest_free_block(void)
{
    uint32_t largest = 0;
    Heap_Lock(MainHeap);
    const uint8_t *block =
        RV_FIELD(MainHeap, MainHeap_free_list + HeapBlock_next, const uint8_t *);
    for (; block; block = RV_FIELD(block, HeapBlock_next, const uint8_t *)) {
        uint32_t bytes =
            RV_FIELD(block, HeapBlock_header, uint32_t) & HeapBlock_SizeMask;
        if (bytes > largest)
            largest = bytes;
    }
    Heap_Unlock(MainHeap);
    return largest;
}

static uint32_t extension_bytes(void)
{
    const struct rv_debug_info *info = rv_debug_info();
    uint32_t bytes = 0;
    if (!info)
        return 0;
    for (const uint8_t *record = *(const uint8_t *const *)info->extensions; record;
         record = RV_FIELD(record, info->next, const uint8_t *))
        bytes += RV_FIELD(record, info->live, uint32_t);
    return bytes;
}

static void draw_memory(int x)
{
    draw_figure(x, LINE_1, "FREE", rv_heap_free_bytes() / 1024, "K");
    draw_figure(x, LINE_2, "BLOCK", largest_free_block() / 1024, "K");
    draw_figure(x + MEMORY_COLUMN, LINE_1, "EXT", extension_bytes() / 1024, "K");
}

static int open_strip(void)
{
    uint32_t config[(DisplayLayerConfig_aspect_height + 4) / 4] = {0};
    layer = GraniteLayerManager_GetLayer(GraniteLayerManager_Get(LCD_OUTPUT), LAYER);
    /* Leaves has_aspect and the words behind it alone. */
    DisplayLayerConfig_Init(config);
    RV_FIELD(config, DisplayLayerConfig_format, uint8_t) = DisplayLayerFormat_ARGB8888;
    RV_FIELD(config, DisplayLayerConfig_buffers, uint8_t) = DisplayLayerBuffers_One;
    RV_FIELD(config, DisplayLayerConfig_y, uint32_t) = (uint32_t)(LCD_HEIGHT - HEIGHT);
    RV_FIELD(config, DisplayLayerConfig_width, uint32_t) = LCD_WIDTH;
    RV_FIELD(config, DisplayLayerConfig_height, uint32_t) = HEIGHT;
    RV_FIELD(config, DisplayLayerConfig_stride, uint32_t) = LCD_WIDTH;
    RV_FIELD(config, DisplayLayerConfig_rows, uint32_t) = HEIGHT;
    if (DisplayLayer_Configure(layer, config) ||
        DisplayLayer_AllocateSurfaces(layer, 0))
        return 0;
    void *surface = RV_FIELD(layer, DisplayLayer_draw_surface, void *);
    pixels = DisplaySurface_GetPlane(surface, DisplaySurfacePlane_ARGB8888);
    if (!pixels) {
        /* A surface without memory for its pixels has no working lock. The
         * display would block on it. */
        RV_FIELD(layer, DisplayLayer_draw_surface, void *) = NULL;
        RV_FIELD(layer, DisplayLayer_pending_surface, void *) = NULL;
        return 0;
    }
    /* DisplayLayer_ReleaseSurfaces gives back two references to a single
     * surface, which has one. This takes the second. */
    DisplayLayer_GetDrawSurface(layer);
    return 1;
}

static int wanted_groups(void)
{
    if (!rv_setting_get_int(self, KEY_OVERLAY))
        return 0;
    return (rv_setting_get_int(self, KEY_PERFORMANCE) ? PERFORMANCE : 0) |
           (rv_setting_get_int(self, KEY_MEMORY) ? MEMORY : 0);
}

/* The display holds the surface until the next pass hands over the change. */
static void close_strip(void)
{
    DisplayLayer_Disable(layer);
    DisplayLayer_ReleaseSurfaces(layer);
    pixels = NULL;
    shown = 0;
}

static void record(uint32_t now)
{
    uint32_t count = pictures;
    newest = (newest + 1) % HISTORY;
    history[newest].pictures = count - updated_pictures;
    history[newest].us = now - updated_at;
    history[newest].longest_us = longest_us;
    updated_pictures = count;
    updated_at = now;
    longest_us = 0;
}

static void stop(void)
{
    struct rv_timer *old = timer;
    timer = NULL;
    rv_timer_stop(self, old);
}

static void update(void *arg)
{
    (void)arg;
    uint32_t start = Clock_GetMicroseconds();
    int groups = wanted_groups();
    if (!groups) {
        stop();
        return;
    }
    record(start);
    sample_load(start);
    if (*(const volatile uint32_t *)&Lcd_powered_off)
        return;
    if (!shown) {
        if (!open_strip()) {
            rv_log("developer-tools: no memory for the strip");
            stop();
            return;
        }
        shown = 1;
    }
    /* Every second pixel, so the screen below looks darker. */
    for (int row = 0; row < HEIGHT; row++)
        for (int column = 0; column < LCD_WIDTH; column++)
            pixels[row * LCD_WIDTH + column] = (row ^ column) & 1 ? DARK : CLEAR;
    int x = MARGIN;
    if (groups & PERFORMANCE) {
        draw_performance(x);
        x += PERFORMANCE_WIDTH;
    }
    if (groups & MEMORY)
        draw_memory(x);
    load_sum = load_count = 0;
    DisplayLayer_SetSurface(layer, RV_FIELD(layer, DisplayLayer_draw_surface, void *));
    own_us += Clock_GetMicroseconds() - start;
}

static void changed(int booting)
{
    (void)booting;
    int groups = wanted_groups();
    if (shown && !groups)
        close_strip();
    if (groups && !timer) {
        updated_at = Clock_GetMicroseconds();
        updated_pictures = pictures;
        longest_us = 0;
        for (unsigned i = 0; i < HISTORY; i++)
            history[i].pictures = history[i].us = history[i].longest_us = 0;
        timer = rv_timer_start(self, UPDATE_MS, 1, update, NULL);
    }
}

/* A layer hands over a new picture. */
static void *on_commit(void *committed, const void *next)
{
    if (timer && committed != layer &&
        !RV_FIELD(committed, DisplayLayer_tv_out, uint8_t)) {
        uint32_t now = Clock_GetMicroseconds();
        if (now - picture_at >= PICTURE_US)
            pictures++;
        picture_at = now;
    }
    return (void *)rv_hook_next(next, (uint32_t)committed, 0, 0, 0, 0, 0);
}

/* The start of a pass of the UI loop. */
static uint32_t on_pass(void *loop_timer, const void *next)
{
    pass_at = Clock_GetMicroseconds();
    own_us = 0;
    in_pass = 1;
    if (timer)
        sample_load(pass_at);
    return rv_hook_next(next, (uint32_t)loop_timer, 0, 0, 0, 0, 0);
}

/* The end of a pass: the loop waits for its timer. */
static uint32_t on_wait(void *queue, void *out, void **node, const void *next)
{
    if (in_pass) {
        uint32_t us = Clock_GetMicroseconds() - pass_at - own_us;
        if (us > longest_us)
            longest_us = us;
        in_pass = 0;
    }
    return rv_hook_next(next, (uint32_t)queue, (uint32_t)out, (uint32_t)node, 0, 0, 0);
}

/* Dynamic Frame Rate ends the chain at the timer's start and spends the wait
 * in its own filter. These run ahead of it. */
#define FIRST (-100)

static const struct rv_hook hooks[] = {
    RV_HOOK_FILTER_AT(RV_SITE_UI_RunMessageLoop_StartTimer_call, on_pass, FIRST),
    RV_HOOK_FILTER_AT(RV_SITE_UI_RunMessageLoop_WaitTick_call, on_wait, FIRST),
    RV_HOOK_FILTER(RV_SITE_GraniteLayerManager_Update_Commit_call, on_commit),
};

static const struct tool_service service = {changed};

static const struct rv_descriptor module = {
    .size = sizeof module,
    RV_HOOKS(hooks),
    .service = &service,
};

const struct rv_descriptor *rv_module_entry(rv_extension_handle handle)
{
    self = handle;
    return &module;
}
