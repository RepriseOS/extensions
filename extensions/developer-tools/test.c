/* SPDX-License-Identifier: GPL-3.0-only */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "overlay.c"

static uint32_t now, ticks_ms, free_bytes = 17935 * 1024;
static int values[KEY_COUNTDOWN + 1] = {[KEY_PERFORMANCE] = 1, [KEY_MEMORY] = 1};
uint8_t AudioOutputQueue[AudioOutputQueue_underruns + 4];
uint8_t AudioMixer[AudioMixer_output_rate + 4];
static int active;

#ifdef RV_HAS_GAME_PROBE
static rv_game_probe volatile probe;

rv_game_probe volatile *(rv_debug_game_slot)(void)
{
    return &probe;
}
#endif
static uint8_t game_service[GamesService_selected_index + 4];
static uint8_t runtime[GameRuntime_frame_time + 4];

void *GamesService_Get(void)
{
    return game_service;
}

void *GameRuntime_Get(void)
{
    return runtime;
}

uint8_t GamesService_IsGameActive(void *p)
{
    return p == game_service;
}

int GameSystem_GetGameName(char *out, int capacity, int localized)
{
    assert(localized);
    return snprintf(out, capacity, "Test \"Game\"");
}

#ifdef RV_HAS_DEBUG_SCREEN
const char *(rv_debug_screen)(uint32_t id, const char **owner)
{
    if (id != 42)
        return NULL;
    *owner = "sample";
    return "settings";
}
#endif

static char saved[RECORD_PAGE_BYTES * 4];
static int write_failed, removed;

uint8_t WheelState[WheelState_touch + 4];
static uint8_t layout[LayoutManager_layout + 4];

void *UI_GetLayoutManager(void)
{
    return layout;
}

void *(rv_alloc)(rv_extension_handle of, uint32_t size)
{
    return calloc(1, size);
}

void(rv_free)(rv_extension_handle of, void *block)
{
    free(block);
}

static unsigned bars, labels;
static int report_height;

void rv_canvas_begin(struct rv_canvas *canvas, int width, int height)
{
    canvas->width = width;
    canvas->height = height;
    bars = labels = 0;
    report_height = height - strip_height_for(wanted_groups());
}

void rv_canvas_rect(const struct rv_canvas *canvas, int x, int y, int width, int height,
                    uint8_t color)
{
    assert(x >= 0 && y >= 0 && x + width <= canvas->width &&
           y + height <= report_height && height > 0 && width > 0);
    if (color == RV_CANVAS_FILL)
        bars++;
}

void rv_canvas_text(const struct rv_canvas *canvas, int x, int y, int width, int height,
                    const char *text, int large, int8_t align, uint8_t color)
{
    assert(x >= 0 && y >= 0 && x + width <= canvas->width &&
           y + height <= report_height && height > 0 && *text);
    labels++;
}

uint32_t rv_format(char *out, uint32_t capacity, const char *format, ...)
{
    va_list args;
    va_start(args, format);
    int size = vsnprintf(out, capacity, format, args);
    va_end(args);
    assert(size >= 0 && (unsigned)size < capacity);
    return size;
}

int(rv_stock_date_time_get)(struct rv_date_time *date)
{
    *date = (struct rv_date_time){.year = 2026, .month = 12, .day = 30};
    return RV_OK;
}

int(rv_file_open)(rv_extension_handle of, const char *name, enum rv_file_mode mode,
                  struct rv_file **file)
{
    assert(!strncmp(name, "Recordings/", 11));
    if (mode == RV_FILE_READ)
        return RV_NOT_FOUND;
    saved[0] = 0;
    *file = (struct rv_file *)saved;
    return RV_OK;
}

int(rv_file_write)(rv_extension_handle of, struct rv_file *file, const void *data,
                   uint32_t size)
{
    if (write_failed)
        return RV_NOT_FOUND;
    size_t off = strlen(saved);
    assert(size + off < sizeof saved);
    memcpy(saved + off, data, size);
    saved[off + size] = 0;
    return RV_OK;
}

void(rv_file_close)(rv_extension_handle of, struct rv_file *file)
{
}

int(rv_file_delete)(rv_extension_handle of, const char *name)
{
    removed++;
    return RV_OK;
}

uint32_t AudioMixer_IsMusicActive(void *mixer)
{
    assert(mixer == AudioMixer);
    return active;
}

void(rv_ui_refresh)(rv_extension_handle of, const char *screen)
{
}

static int running, configured, enabled, presented, no_memory, no_pixels, locked;
/* References to the surface: the layer's, the extension's and the display's. */
static int references, on_display, freed;
static uint32_t strip_y, strip_height;
static uint32_t plane[LCD_WIDTH * LCD_HEIGHT];
static char surface, strip[128], menu[128], tv[128];
static uint8_t heap[MainHeap_free_list + 16], blocks[3][16];
static void (*tick)(void *);

void *MainHeap = heap;
uint32_t Lcd_powered_off, CpuSpeed_level;
uint32_t CpuSpeed_state[6];
uint32_t CpuSpeed_dividers[4][4] = {{1}, {2}, {6}, {12}};
const uint16_t SocClock_source_mhz[3] = {0, 0, 216};

uint32_t Clock_GetMicroseconds(void)
{
    return now;
}

void *GraniteLayerManager_Get(uint32_t output)
{
    return heap;
}

void *GraniteLayerManager_GetLayer(void *manager, uint32_t index)
{
    assert(index == LAYER);
    return strip;
}

void DisplayLayerConfig_Init(void *config)
{
}

int DisplayLayer_Configure(void *which, void *config)
{
    assert(!configured);
    configured = 1;
    strip_y = RV_FIELD(config, DisplayLayerConfig_y, uint32_t);
    strip_height = RV_FIELD(config, DisplayLayerConfig_height, uint32_t);
    return 0;
}

int DisplayLayer_AllocateSurfaces(void *which, int clear)
{
    RV_FIELD(strip, DisplayLayer_draw_surface, void *) = no_memory ? NULL : &surface;
    if (no_memory) {
        configured = 0;
        return 2;
    }
    assert(!references);
    references = 1;
    return 0;
}

void *DisplaySurface_GetPlane(void *of, uint32_t index)
{
    assert(of == &surface && index == DisplaySurfacePlane_ARGB8888);
    return no_pixels ? NULL : plane;
}

int DisplayLayer_SetSurface(void *which, void *what)
{
    assert(what == &surface);
    enabled = 1;
    presented++;
    return 0;
}

static void drop(void)
{
    assert(references > 0);
    if (!--references)
        freed++;
}

void *DisplayLayer_GetDrawSurface(void *which)
{
    references++;
    return &surface;
}

/* Apple's DisplayLayer_Commit: the display lets go of its surface and takes
 * the layer's. */
static void display(void)
{
    if (on_display)
        drop();
    on_display = RV_FIELD(strip, DisplayLayer_draw_surface, void *) != NULL;
    references += on_display;
}

void DisplayLayer_Disable(void *which)
{
    enabled = 0;
}

int DisplayLayer_ReleaseSurfaces(void *which)
{
    assert(!enabled);
    configured = 0;
    drop();
    drop();
    RV_FIELD(strip, DisplayLayer_draw_surface, void *) = NULL;
    return 0;
}

void Heap_Lock(void *which)
{
    locked++;
}

void Heap_Unlock(void *which)
{
    locked--;
}

uint32_t(rv_heap_free_bytes)(void)
{
    return free_bytes;
}

int(rv_setting_get_int)(rv_extension_handle of, uint16_t key)
{
    return values[key];
}

struct rv_timer *(rv_timer_start)(rv_extension_handle of, uint32_t ms, int repeat,
                                  void (*callback)(void *), void *arg)
{
    assert(!running && repeat);
    running = 1;
    ticks_ms = ms;
    tick = callback;
    return (struct rv_timer *)&running;
}

void(rv_timer_stop)(rv_extension_handle of, struct rv_timer *which)
{
    assert(running && which == (struct rv_timer *)&running);
    running = 0;
}

void(rv_log)(const char *text)
{
}

static struct {
    void *next;
    uint32_t live;
} records[2] = {{&records[1], 300 * 1024}, {NULL, 112 * 1024}};

static const void *first_record = records;
static struct rv_debug_info info;

const struct rv_debug_info *(rv_debug_info)(void)
{
    return &info;
}

uint32_t rv_hook_next(const void *next, uint32_t a, uint32_t b, uint32_t c, uint32_t d,
                      uint32_t e, uint32_t f)
{
    return 1;
}

static void set(int key, int value)
{
    values[key] = value;
    changed(0);
}

/* The character whose left edge is `x`, read back from the pixels. */
static char read(int x, int line)
{
    uint8_t rows[5] = {0};
    for (int i = 0; i < 15; i++) {
        uint32_t pixel =
            plane[(1 + line * LINE + i / 3 * SCALE) * LCD_WIDTH + x + i % 3 * SCALE];
        if (pixel == VALUE || pixel == LABEL)
            rows[i / 3] |= (uint8_t)(4 >> i % 3);
    }
    for (unsigned i = 0; i < RV_COUNT(font); i++)
        if (!memcmp(font[i].rows, rows, 5))
            return font[i].character;
    return ' ';
}

/* The figure that starts at `x`. A blank cell ends its value. */
static const char *figure(int x, int index)
{
    static char text[16];
    int length = 0, cells = 3;
    if (read(x + ADVANCE, index) == 'R')
        cells = 4; /* FREE */
    if (read(x + ADVANCE, index) == 'L')
        cells = 5; /* BLOCK */
    for (; cells; cells--, x += ADVANCE)
        text[length++] = read(x, index);
    text[length++] = ' ';
    for (x += GAP; x + ADVANCE <= LCD_WIDTH && read(x, index) != ' '; x += ADVANCE)
        text[length++] = read(x, index);
    text[length] = 0;
    return text;
}

static void check(int x, int index, const char *want)
{
    char got[16];
    strcpy(got, figure(x, index));
    /* O and 0 share a shape. */
    for (char *c = got; *c; c++)
        if (*c == '0')
            *c = 'O';
    char expected[16];
    strcpy(expected, want);
    for (char *c = expected; *c; c++)
        if (*c == '0')
            *c = 'O';
    if (strcmp(got, expected)) {
        printf("got  '%s'\nwant '%s'\n", got, expected);
        assert(0);
    }
}

/* A pass of `us` that commits `layers` layers, then a wait up to `every`. */
static void pass(void *committed, int layers, uint32_t us, uint32_t every)
{
    uint32_t from = now;
    on_pass(NULL, NULL);
    now += us;
    while (layers--)
        on_commit(committed, NULL);
    on_wait(NULL, NULL, NULL, NULL);
    now = from + every;
}

int main(void)
{
    info.extensions = &first_record;
    info.next = (uint16_t)((char *)&records[0].next - (char *)&records[0]);
    info.live = (uint16_t)((char *)&records[0].live - (char *)&records[0]);
    now = 5000000;

    /* Off by default: no timer, no layer, no counting. */
    changed(1);
    assert(!running);
    pass(menu, 1, 1000, 16000);
    assert(!pictures && !configured && !longest_us && !in_pass);

    /* 60 pictures a second of two layers each, one pass of 138 ms. */
    set(KEY_OVERLAY, 1);
    assert(running && ticks_ms == UPDATE_MS && !configured);
    CpuSpeed_state[CpuSpeedState_busy_ticks / 4] = 30;
    CpuSpeed_state[CpuSpeedState_idle_ticks / 4] = 70;
    CpuSpeed_level = 1;
    for (int half = 0; half < 2; half++) {
        for (int i = 0; i < 30; i++)
            pass(menu, 2, 2000, 16667);
        if (!half)
            tick(NULL);
    }
    assert(configured && strip_height == 25 && strip_y == 215);
    on_pass(NULL, NULL);
    now += 138000;
    on_wait(NULL, NULL, NULL, NULL);
    now -= 138000;
    /* The strip and the TV's layers are no pictures. */
    tv[DisplayLayer_tv_out] = 1;
    now += 10000;
    on_commit(strip, NULL);
    on_commit(tv, NULL);
    now -= 10000;
    tick(NULL);
    check(MARGIN, 0, "FPS 60");
    check(MARGIN + PERFORMANCE_COLUMN, 0, "MAX 138MS");
    check(MARGIN, 1, "CPU 30%");
    check(MARGIN + PERFORMANCE_COLUMN, 1, "MHZ 108");
    display();
    display();
    assert(!locked && enabled && references == 3);

    /* The memory group. The free list is in ascending order. */
    for (int i = 0; i < 3; i++)
        RV_FIELD(blocks[i], HeapBlock_header, uint32_t) =
            (uint32_t)(i + 1) * 1000 * 1024;
    RV_FIELD(heap, MainHeap_free_list + HeapBlock_next, void *) = blocks[0];
    RV_FIELD(blocks[0], HeapBlock_next, void *) = blocks[1];
    RV_FIELD(blocks[1], HeapBlock_next, void *) = blocks[2];
    now += 500000;
    tick(NULL);
    check(MARGIN + PERFORMANCE_WIDTH, 0, "FREE 17935K");
    check(MARGIN + PERFORMANCE_WIDTH, 1, "BLOCK 3000K");
    check(MARGIN + PERFORMANCE_WIDTH + MEMORY_COLUMN, 0, "EXT 412K");

    /* At rest the rate falls to 0. The longest pass stays for two seconds. */
    for (int i = 0; i < 2; i++) {
        now += 500000;
        tick(NULL);
    }
    check(MARGIN, 0, "FPS 0");
    check(MARGIN + PERFORMANCE_COLUMN, 0, "MAX 138MS");
    check(MARGIN, 1, "CPU 30%");
    check(MARGIN + PERFORMANCE_COLUMN, 1, "MHZ 108");
    for (int i = 0; i < 3; i++) {
        now += 500000;
        tick(NULL);
    }
    check(MARGIN, 0, "FPS 0");
    check(MARGIN + PERFORMANCE_COLUMN, 0, "MAX 0MS");
    check(MARGIN, 1, "CPU 30%");
    check(MARGIN + PERFORMANCE_COLUMN, 1, "MHZ 108");

    /* The panel is off: nothing is drawn. */
    int before = presented;
    Lcd_powered_off = 1;
    tick(NULL);
    assert(presented == before);
    Lcd_powered_off = 0;

    /* One group alone starts at the left. */
    set(KEY_PERFORMANCE, 0);
    assert(enabled && running);
    tick(NULL);
    display();
    assert(!freed && enabled);
    check(MARGIN, 0, "FREE 17935K");
    check(MARGIN, 1, "BLOCK 3000K");
    check(MARGIN + MEMORY_COLUMN, 0, "EXT 412K");

    /* Off: the memory goes back and the timer ends. */
    set(KEY_OVERLAY, 0);
    assert(!enabled && !running);
    display();
    assert(freed == 1 && !running && !configured);

    /* Off and on again between two updates. */
    set(KEY_OVERLAY, 1);
    tick(NULL);
    display();
    set(KEY_OVERLAY, 0);
    display();
    set(KEY_OVERLAY, 1);
    tick(NULL);
    display();
    assert(freed == 2 && enabled);

    /* No group left ends it as well. */
    set(KEY_MEMORY, 0);
    display();
    assert(freed == 3 && !references && !running && !enabled);

    /* A USB reader sees all groups without opening a display surface. */
    RV_FIELD(AudioOutputQueue, AudioOutputQueue_ring_start, uint32_t) = 100;
    RV_FIELD(AudioOutputQueue, AudioOutputQueue_ring_end, uint32_t) = 500;
    RV_FIELD(AudioOutputQueue, AudioOutputQueue_ring_bytes, uint32_t) = 400;
    RV_FIELD(AudioOutputQueue, AudioOutputQueue_read, uint32_t) = 400;
    RV_FIELD(AudioOutputQueue, AudioOutputQueue_committed_write, uint32_t) = 200;
    watch();
    now += 500000;
    tick(NULL);
    assert(!configured && latest.fill == 200 && latest.capacity == 400);
    assert(latest.mhz == 108 && latest.block == 3000 * 1024);
    now += 3000000;
    tick(NULL);
    assert(!running && !latest.time);
    start_capture(&(struct record_options){.delay = 5, .duration = 60});
    now += 5000000;
    tick(NULL);
    assert(capture.minimum == 50 && !configured);
    now += 59900000;
    RV_FIELD(AudioOutputQueue, AudioOutputQueue_underruns, uint32_t)++;
    pass(menu, 1, 40000, 100000);
    tick(NULL);
    assert(capture.state == CAP_DONE && capture.levels[1] == 2);
    assert(capture.drops == 1 && slow_frames == 1 && worst_us == 40000);
    assert(timeline[1].ms == 60000 && timeline[1].drops == 1 &&
           timeline[1].peak_us == 40000);
    assert(!running && !in_pass);
    pass(menu, 1, 200000, 200000);
    assert(!longest_us);
    assert(!saved[0]);
    report(320, 218);
    assert(bars == 5 && labels == 23);
    CpuSpeed_state[CpuSpeedState_boost / 4] = 1;
    struct record_options plan = {
        .delay = 10, .duration = 15, .data = CPU_ONLY, .disk = 1, .countdown = 1};
    start_capture(&plan);
    now += 500000;
    tick(NULL);
    display();
    assert(strip_y == 0 && strip_height == TIMER_HEIGHT && capture.state == CAP_WAIT);
#ifdef RV_HAS_GAME_PROBE
    assert(probe && probe(NULL, 0, UINT32_MAX, 0, -1));
#endif
    assert(!saved[0] && !capture.samples);
    now += 9500000;
    tick(NULL);
    assert(capture.state == CAP_RUNNING && capture.drops == UINT32_MAX &&
           capture.boosted == 1);
    RV_FIELD(layout, LayoutManager_layout, uint32_t) = RES_SettingsMenu_Main_Layout;
    RV_FIELD(WheelState, WheelState_buttons, uint32_t) = WheelButton_Menu;
    pass(menu, 0, 50000, 50000);
    pass(menu, 1, 40000, 40000);
    assert(window.slow == 1 && window.peak_us == 40000 && window.frames == 1);
    tick(NULL);
    now += 15000000;
    tick(NULL);
    display();
    assert(!configured && save_status == SAVED);
    assert(strstr(saved, "\"underruns\":null") && strstr(saved, "[0,3,0,0]"));
    assert(strstr(saved, "\"max_frame_us\":40000") && strstr(saved, "\"menu\"") &&
           strstr(saved, "\"peak_layout_id\":") && !strstr(saved, "screen"));
    report(320, 218);
    assert(bars == 5 && labels == 19);
    plan.data = AUDIO_ONLY;
    plan.delay = 0;
    plan.countdown = 0;
    start_capture(&plan);
    tick(NULL);
    assert(capture.boosted == UINT32_MAX && capture.minimum == 50);
    start_capture(&plan);
    assert(capture.samples == 1 && save_status == SAVED && strstr(saved, "\"levels\":null"));
    assert(!strstr(saved, "\"mhz\""));
    report(320, 218);
    assert(!bars && labels == 6);
    start_capture(&plan);
    tick(NULL);
    start_capture(&plan);
    plan.data = BOTH;
    start_capture(&plan);
    for (unsigned i = 0; i < 14; i++) {
        now += 500000;
        RV_FIELD(AudioOutputQueue, AudioOutputQueue_underruns, uint32_t)++;
        pass(menu, 1, 38000, 38000);
        tick(NULL);
    }
    RV_FIELD(AudioOutputQueue, AudioOutputQueue_underruns, uint32_t)++;
    pass(menu, 1, 42000, 42000);
    start_capture(&plan);
    assert(save_status == SAVED && capture.samples == 15 && capture.drops == 14);
    assert(timeline[14].peak_us == 42000 && timeline[14].drops == 1);
    assert(worst_us == 42000 && !running);
    char page[RECORD_PAGE_BYTES];
    unsigned offset = 0;
    for (unsigned i = 0; i < 4; i++) {
        uint32_t generation;
        int last;
        unsigned n = recording_page(i, page, sizeof page, &generation, &last);
        assert(n > 0 && generation == capture_at && last == (i == 3));
        assert(!memcmp(saved + offset, page, n));
        offset += n;
    }
#ifdef RV_HAS_GAME_PROBE
    assert(!probe);
    profile_reset();
    profile_enable(1);
    assert(probe && probe(NULL, 0, UINT32_MAX, 0, -1));
    probe("physics", 400, UINT32_MAX, 0, -1);
    probe(NULL, 0, 7, 42, -1);
    profile_sample(0);
    profile_sample(1);
    char fields[256];
    assert(profile_json(fields, sizeof fields, 0));
    assert(strstr(fields, "\"game_section\":\"physics\",\"game_units\":400"));
    assert(strstr(fields, "\"vm_function\":7,\"vm_offset\":42,\"vm_native\":-1"));
    assert(!profile_json(fields, sizeof fields, 1));
    probe("discard", 3, UINT32_MAX, 0, -1);
    probe("", 0, UINT32_MAX, 0, -1);
    profile_sample(2);
    assert(!profile_json(fields, sizeof fields, 2));
    probe("end", 12, UINT32_MAX, 0, -1);
    profile_sample(MAX_SAMPLES - 1);
    assert(profile_json(fields, sizeof fields, MAX_SAMPLES - 1));
    profile_enable(0);
    assert(!probe);
    profile_reset();
    assert(!profile_json(fields, sizeof fields, MAX_SAMPLES - 1));
#endif
    assert(offset == strlen(saved));
    window.layout = RES_Game_Running_Layout;
    RV_FIELD(runtime, GameRuntime_frame_time, uint32_t) = 12345;
    sample_game();
    sample_game();
    assert(title_count == 1 && window.game == 1);
    format_interval(page, sizeof page, &window, 0);
    assert(strstr(page, "\"game\":\"Test \\\"Game\\\"\""));
    assert(strstr(page, "\"game_callback_us\":12400"));
    RV_FIELD(game_service, GamesService_selected_index, int32_t) = -1;
    window = (struct interval){.layout = RES_Game_Running_Layout};
    sample_game();
    assert(!window.game && !window.callback_tenths);
#ifdef RV_HAS_DEBUG_SCREEN
    window = (struct interval){.layout = 42, .peak_layout = 42, .peak_us = 1};
    format_interval(page, sizeof page, &window, 0);
    assert(strstr(page, "\"screen\":\"sample/settings\""));
    assert(strstr(page, "\"peak_screen\":\"sample/settings\""));
#endif
    start_capture(&plan);
    tick(NULL);
    write_failed = 1;
    now += 15000000;
    tick(NULL);
    assert(save_status == SAVE_FAILED && removed == 1 && capture.samples == 2);
    start_capture(&plan);
    start_capture(&plan);
    assert(capture.state == CAP_IDLE && removed == 1);
    set(KEY_AUDIO, 1);
    tick(NULL);
    display();
    assert(strip_height == BAR_HEIGHT && strip_y == 0);
    assert(plane[BAR_WIDTH * 40] == INACTIVE);
    RV_FIELD(AudioMixer, AudioMixer_effects, uint32_t) = 1;
    active = 1;
    RV_FIELD(AudioOutputQueue, AudioOutputQueue_underruns, uint32_t)++;
    tick(NULL);
    assert(plane[BAR_WIDTH * 79] == WARNING);
    tick(NULL);
    assert(plane[BAR_WIDTH * 79] == VALUE);
    assert(plane[BAR_WIDTH * 39] == DARK && plane[BAR_WIDTH * 40] == VALUE);
    set(KEY_MEMORY, 1);
    display();
    tick(NULL);
    display();
    assert(plane[39 * LCD_WIDTH + BAR_LEFT] == DARK);
    assert(plane[40 * LCD_WIDTH + LCD_WIDTH - 1] == VALUE);
    assert(plane[100 * LCD_WIDTH] == CLEAR);
    set(KEY_AUDIO, 0);
    set(KEY_MEMORY, 0);
    display();
    tick(NULL);
    /* Fast, over 16.7 ms and over 33.3 ms. No bar for the idle wait. */
    set(KEY_FRAME_TIME, 1);
    /* Slow idle work, the overlay and TV output must leave the graph empty. */
    pass(menu, 0, 48000, COLUMN_US);
    pass(strip, 1, 48000, COLUMN_US);
    pass(tv, 1, 48000, COLUMN_US);
    tick(NULL);
    for (unsigned i = 0; i < COLUMNS; i++)
        assert(!peaks[i]);
    pass(menu, 1, 12000, COLUMN_US);
    pass(menu, 1, 18000, COLUMN_US);
    pass(menu, 1, 40000, COLUMN_US);
    tick(NULL);
    display();
    assert(strip_height == GRAPH_HEIGHT);
    unsigned end = GRAPH_HEIGHT * LCD_WIDTH;
    assert(plane[end - 16] == VALUE && plane[end - 12] == LABEL);
    assert(plane[end - 8] == 0xffff6050u && plane[end - 4] != VALUE);
    now += COLUMN_US * COLUMNS;
    tick(NULL);
    assert(plane[end - 8] != 0xffff6050u);
    set(KEY_PERFORMANCE, 1);
    display();
    pass(menu, 1, 40000, COLUMN_US);
    tick(NULL);
    display();
    assert(strip_height == HEIGHT);
    assert(plane[23 * LCD_WIDTH + 316] == WARNING);
    assert(plane[8 * LCD_WIDTH + 150] == 0xff808080u);
    set(KEY_MEMORY, 1);
    display();
    tick(NULL);
    display();
    assert(strip_height == HEIGHT + COMBINED_HEIGHT + 2);
    assert(plane[(COMBINED_HEIGHT - 1) * LCD_WIDTH + 312] == WARNING);
    assert(plane[COMBINED_HEIGHT * LCD_WIDTH + 312] == CLEAR);
    assert(plane[(COMBINED_HEIGHT + 1) * LCD_WIDTH + 312] == DARK);
    set(KEY_PERFORMANCE, 0);
    display();
    tick(NULL);
    display();
    assert(strip_height == HEIGHT);
    assert(plane[23 * LCD_WIDTH + 317] == WARNING);
    assert(plane[8 * LCD_WIDTH + 184] == 0xff808080u);
    set(KEY_MEMORY, 0);
    set(KEY_FRAME_TIME, 0);
    display();
    tick(NULL);
    /* Without memory for the strip it stays off. */
    no_memory = 1;
    set(KEY_MEMORY, 1);
    before = presented;
    tick(NULL);
    display();
    assert(!running && presented == before);

    /* A surface without pixels stays out of the display's reach. */
    no_memory = 0;
    no_pixels = 1;
    set(KEY_MEMORY, 1);
    tick(NULL);
    assert(!running && presented == before);
    assert(!RV_FIELD(strip, DisplayLayer_draw_surface, void *));
    assert(!RV_FIELD(strip, DisplayLayer_pending_surface, void *));
    puts("developer tools: ok");
}
