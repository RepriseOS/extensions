/* SPDX-License-Identifier: GPL-3.0-only */

/* Figures for developers in a strip at the bottom of the screen.
 *
 * The strip is a surface of its own on display layer 4, in front of the
 * other layers. The screens below it are not redrawn. Apple's firmware uses
 * the layer for its own debug strip alone, with the files _show_fps and
 * _show_memory. */

#include "osos-2.0.5.h"
#include "rv_api.h"
#include "rv_canvas.h"
#include "rv_libc.h"
#include "rv_debug.h"
#include "rv_firmware.h"
#include "rv_sites.h"
#include "rv_ui.h"
#include "tools.h"

enum { PERFORMANCE = 1, MEMORY = 2, AUDIO = 4, FRAME_TIME = 8, COUNTDOWN = 16 };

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
    TIMER_HEIGHT = 18,
    BAR_WIDTH = 4,
    BAR_HEIGHT = 80,
    BAR_LEFT = LCD_WIDTH - BAR_WIDTH,
    GRAPH_HEIGHT = 18,
    COMBINED_HEIGHT = 24,
    /* A common scale keeps the same history when the layout changes. */
    PEAK_STEPS = 72,
    GRAPH_GAP = 2,
    COLUMN_WIDTH = 4,
    COLUMNS = LCD_WIDTH / COLUMN_WIDTH,
    COLUMN_US = 100000,
};

rv_extension_handle self;
static struct rv_timer *timer;
static void *layer;
/* On the iPod this layer ignores the alpha byte. Black shows the screen below, and
 * every other color covers it. */
#define CLEAR 0x00000000u
#define DARK 0xff202020u
#define VALUE 0xff60ff70u
#define INACTIVE 0xffaaaaaau
#define WARNING 0xffff6050u
#define LABEL 0xffffc040u /* names and units */
static uint32_t *pixels;
static int shown;
static uint32_t *surface_pixels;
static volatile struct metrics latest;
static volatile struct capture capture;
static uint32_t watch_at, capture_at, sampled_at, baseline;
static int watching, save_status;
static struct record_options options;
#include "recording.h"

static int capturing(void)
{
    return capture.state == CAP_WAIT || capture.state == CAP_RUNNING;
}

static uint32_t column_at;
static unsigned column;
static uint8_t peaks[COLUMNS];
static int graphing;
static uint32_t previous_drops;
static int have_drops;

/* Layers are committed on the UI task and, for videos, on others. */
static volatile uint32_t pictures, picture_at;

/* `own_us` is the strip's share of the current pass. */
static uint32_t pass_at, pass_pictures, own_us, longest_us;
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
    {'I', {7, 2, 2, 2, 7}}, {'N', {5, 7, 7, 7, 5}}, {':', {0, 2, 0, 2, 0}},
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

static void performance(struct metrics *m)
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
    m->boost = CpuSpeed_state[CpuSpeedState_boost / 4];
    m->fps = ms ? (recent * 1000 + ms / 2) / ms : 0;
    m->max_us = longest;
    m->cpu = load_count ? load_sum / load_count : 0;
    m->mhz = divider ? SocClock_source_mhz[2] / divider : 0;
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

static void audio(struct metrics *m)
{
    /* queued_bytes has two unsynchronised writers. Read only committed PCM. */
    uint32_t start =
        RV_FIELD(AudioOutputQueue, AudioOutputQueue_ring_start, volatile uint32_t);
    uint32_t end =
        RV_FIELD(AudioOutputQueue, AudioOutputQueue_ring_end, volatile uint32_t);
    uint32_t read =
        RV_FIELD(AudioOutputQueue, AudioOutputQueue_read, volatile uint32_t);
    uint32_t write =
        RV_FIELD(AudioOutputQueue, AudioOutputQueue_committed_write, volatile uint32_t);
    if (read >= start && read < end && write >= start && write < end &&
        end - start == RV_FIELD(AudioOutputQueue, AudioOutputQueue_ring_bytes,
                                volatile uint32_t)) {
        m->capacity = end - start;
        m->fill = write - read + (write < read ? m->capacity : 0);
    }
    m->underruns =
        RV_FIELD(AudioOutputQueue, AudioOutputQueue_underruns, volatile uint32_t);
    m->requests = CpuSpeed_state[CpuSpeedState_requests / 4];
    m->governor = CpuSpeed_state[CpuSpeedState_governor_level / 4];
    m->rate = RV_FIELD(AudioMixer, AudioMixer_output_rate, volatile uint32_t);
}

static void draw_bar(const struct metrics *m)
{
    unsigned stride = shown == AUDIO ? BAR_WIDTH : LCD_WIDTH;
    uint32_t *bar = surface_pixels + (shown == AUDIO ? 0 : BAR_LEFT);
    unsigned fill = m->capacity ? m->fill * BAR_HEIGHT / m->capacity : 0;
    uint32_t color = RV_FIELD(AudioMixer, AudioMixer_effects, uint32_t) &&
                             AudioMixer_IsMusicActive(AudioMixer)
                         ? VALUE
                         : INACTIVE;
    int dropped = have_drops && previous_drops != m->underruns;
    previous_drops = m->underruns;
    have_drops = 1;
    for (unsigned y = 0; y < BAR_HEIGHT; y++)
        for (unsigned x = 0; x < BAR_WIDTH; x++)
            bar[y * stride + x] = dropped && y >= BAR_HEIGHT - 6 ? WARNING
                                  : y >= BAR_HEIGHT - fill       ? color
                                                                 : DARK;
}

/* Each column keeps the slowest completed pass in 100 ms. A long wait
 * leaves a gap. Subtract unsigned times so the clock can wrap. */
static void advance_graph(uint32_t now)
{
    uint32_t elapsed = now - column_at;
    if (elapsed < COLUMN_US)
        return;
    uint32_t count = elapsed / COLUMN_US;
    column_at += count * COLUMN_US;
    if (count > COLUMNS)
        count = COLUMNS;
    while (count--) {
        column = (column + 1) % COLUMNS;
        peaks[column] = 0;
    }
}

static int beside(int groups)
{
    int figures = groups & (PERFORMANCE | MEMORY);
    return figures == PERFORMANCE || figures == MEMORY;
}

static void draw_graph(uint32_t now, int groups, uint32_t *bottom)
{
    advance_graph(now);
    /* Two adjacent samples share a column beside a single group. */
    int compact = beside(groups);
    unsigned step = compact ? 2 : 1;
    unsigned height = groups & (PERFORMANCE | MEMORY) ? COMBINED_HEIGHT : GRAPH_HEIGHT;
    unsigned guide = height / 3;
    unsigned left = compact ? (groups & MEMORY ? 184 : MARGIN + PERFORMANCE_WIDTH) : 0;
    unsigned begin = left;
    for (unsigned i = 0; i < COLUMNS; i += step) {
        unsigned index = (column + 1 + i) % COLUMNS;
        unsigned peak = peaks[index];
        if (compact && peaks[(index + 1) % COLUMNS] > peak)
            peak = peaks[(index + 1) % COLUMNS];
        unsigned end = left + (i + step) * (LCD_WIDTH - left) / COLUMNS;
        unsigned width = end - begin;
        peak = (peak * height + PEAK_STEPS - 1) / PEAK_STEPS;
        uint32_t color = peak > 2 * guide ? WARNING : peak > guide ? LABEL : VALUE;
        for (unsigned y = 0; y < height; y++) {
            unsigned level = height - y;
            uint32_t *row = bottom + y * LCD_WIDTH + begin;
            for (unsigned x = 0; x < width; x++) {
                uint32_t background = row[x];
                if (level == guide || level == 2 * guide)
                    background = 0xff808080u;
                row[x] = level <= peak && x < width - 1 ? color : background;
            }
        }
        begin = end;
    }
}

static unsigned strip_height_for(int groups)
{
    if (!(groups & (PERFORMANCE | MEMORY)))
        return groups & FRAME_TIME ? GRAPH_HEIGHT : 0;
    return HEIGHT +
           ((groups & FRAME_TIME) && !beside(groups) ? COMBINED_HEIGHT + GRAPH_GAP : 0);
}

static int open_strip(int groups)
{
    unsigned width = groups == AUDIO ? BAR_WIDTH : LCD_WIDTH;
    unsigned rows = strip_height_for(groups);
    unsigned top = groups & (AUDIO | COUNTDOWN) ? 0 : LCD_HEIGHT - rows;
    unsigned height =
        rows ? LCD_HEIGHT - top : (groups & AUDIO ? BAR_HEIGHT : TIMER_HEIGHT);
    uint32_t config[(DisplayLayerConfig_aspect_height + 4) / 4] = {0};
    layer = GraniteLayerManager_GetLayer(GraniteLayerManager_Get(LCD_OUTPUT), LAYER);
    /* Leaves has_aspect and the words behind it alone. */
    DisplayLayerConfig_Init(config);
    RV_FIELD(config, DisplayLayerConfig_format, uint8_t) = DisplayLayerFormat_ARGB8888;
    RV_FIELD(config, DisplayLayerConfig_buffers, uint8_t) = DisplayLayerBuffers_One;
    RV_FIELD(config, DisplayLayerConfig_x, uint32_t) = groups == AUDIO ? BAR_LEFT : 0;
    RV_FIELD(config, DisplayLayerConfig_y, uint32_t) = top;
    RV_FIELD(config, DisplayLayerConfig_width, uint32_t) = width;
    RV_FIELD(config, DisplayLayerConfig_height, uint32_t) = height;
    RV_FIELD(config, DisplayLayerConfig_stride, uint32_t) = width;
    RV_FIELD(config, DisplayLayerConfig_rows, uint32_t) = height;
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
    surface_pixels = pixels;
    if (groups != AUDIO) {
        for (unsigned i = 0; i < (height - strip_height_for(groups)) * width; i++)
            pixels[i] = CLEAR;
        if (groups & (PERFORMANCE | MEMORY))
            pixels += (height - HEIGHT) * width;
    }
    return 1;
}

static int wanted_groups(void)
{
    int counter = capturing() && options.countdown ? COUNTDOWN : 0;
    if (!rv_setting_get_int(self, KEY_OVERLAY))
        return counter;
    return counter | (rv_setting_get_int(self, KEY_PERFORMANCE) ? PERFORMANCE : 0) |
           (rv_setting_get_int(self, KEY_MEMORY) ? MEMORY : 0) |
           (rv_setting_get_int(self, KEY_AUDIO) ? AUDIO : 0) |
           (rv_setting_get_int(self, KEY_FRAME_TIME) ? FRAME_TIME : 0);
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
    in_pass = 0;
    if (old)
        rv_timer_stop(self, old);
}

static void collect_metrics(struct metrics *m, int sound)
{
    record(m->time);
    sample_load(m->time);
    performance(m);
    load_sum = load_count = 0;
    if (sound)
        audio(m);
}

static void capture_interval(const struct metrics *m)
{
    if (capture.samples >= MAX_SAMPLES || (capture.samples && m->time == sampled_at))
        return;

    sample_interval(m, m->time - capture_at);
    sampled_at = m->time;
    capture.samples++;
    if (options.data != AUDIO_ONLY) {
        capture.levels[CpuSpeed_level & 3]++;
        capture.boosted += m->boost != 0;
    }
    if (options.data != CPU_ONLY) {
        capture.drops = m->underruns - baseline;
        if (m->capacity) {
            uint32_t percent = m->fill * 100 / m->capacity;
            if (percent < capture.minimum)
                capture.minimum = percent;
        }
    }
}

static void changed(int booting);

static void finish_capture(void)
{
    profile_enable(0);
    capture.state = capture.samples ? CAP_DONE : CAP_IDLE;
    changed(0);
    if (options.disk && capture.samples)
        save_status = save_recording();
    rv_ui_refresh(self, NULL);
}

static void draw_countdown(uint32_t now)
{
    uint32_t end =
        options.delay + (capture.state == CAP_RUNNING ? options.duration : 0);
    unsigned seconds = end - (now - capture_at) / 1000000;
    char text[16];
    rv_format(text, sizeof text, "%s %u:%02u", capture.state == CAP_WAIT ? "IN" : "REC",
              seconds / 60, seconds % 60);
    uint32_t *bottom = pixels;
    pixels = surface_pixels;
    unsigned width = (capture.state == CAP_WAIT ? 7 : 8) * ADVANCE + 2;
    for (unsigned y = 0; y < TIMER_HEIGHT; y++)
        for (unsigned x = 0; x < 8 * ADVANCE + 2; x++)
            pixels[y * LCD_WIDTH + x] = x < width ? DARK : CLEAR;
    draw_text(2, 4, text, capture.state == CAP_WAIT ? LABEL : VALUE);
    pixels = bottom;
}

static void update(void *arg)
{
    (void)arg;
    uint32_t start = Clock_GetMicroseconds();
    int groups = wanted_groups();
    if (watching && start - watch_at >= 3000000)
        watching = 0;
    int recording = capturing();
    if (!groups && !watching && !recording) {
        latest.time = 0;
        stop();
        return;
    }
    struct metrics m = {.time = start};
    collect_metrics(&m, (groups & AUDIO) || watching ||
                            (recording && options.data != CPU_ONLY));
    uint32_t elapsed = start - capture_at;
    int expired = recording && elapsed >= (options.delay + options.duration) * 1000000;
    if (recording && !expired && capture.state == CAP_WAIT &&
        elapsed >= options.delay * 1000000) {
        baseline = previous_count = m.underruns;
        observe_pass(start, 0, 0);
        capture.state = CAP_RUNNING;
        if (options.data != AUDIO_ONLY)
            profile_enable(1);
        rv_ui_refresh(self, NULL);
    }
    if (capture.state == CAP_RUNNING)
        capture_interval(&m);
    if (recording && (expired || capture.samples >= MAX_SAMPLES)) {
        finish_capture();
        own_us += Clock_GetMicroseconds() - start;
        return;
    }
    if ((groups & MEMORY) || watching) {
        m.free = rv_heap_free_bytes();
        m.block = largest_free_block();
        m.extensions = extension_bytes();
    }
    if (watching)
        latest = m;
    else
        latest.time = 0;
    if (!groups || *(const volatile uint32_t *)&Lcd_powered_off) {
        own_us += Clock_GetMicroseconds() - start;
        return;
    }
    if (!shown) {
        if (!open_strip(groups)) {
            rv_log("developer-tools: no memory for the strip");
            if (!watching && !recording)
                stop();
            return;
        }
        shown = groups;
    }
    if (groups & COUNTDOWN)
        draw_countdown(start);
    if (groups & AUDIO)
        draw_bar(&m);
    /* Every second pixel, so the screen below looks darker. */
    unsigned rows = strip_height_for(groups);
    uint32_t *bottom =
        surface_pixels +
        ((groups & (AUDIO | COUNTDOWN)) && rows ? (LCD_HEIGHT - rows) * LCD_WIDTH : 0);
    for (unsigned row = 0; row < rows; row++)
        for (int column = 0; column < LCD_WIDTH; column++)
            bottom[row * LCD_WIDTH + column] = (row ^ column) & 1 ? DARK : CLEAR;
    if (groups & FRAME_TIME)
        draw_graph(start, groups, bottom);
    int x = MARGIN;
    if (groups & PERFORMANCE) {
        draw_figure(x, LINE_1, "FPS", m.fps, "");
        draw_figure(x + PERFORMANCE_COLUMN, LINE_1, "MAX", m.max_us / 1000, "MS");
        draw_figure(x, LINE_2, "CPU", m.cpu, "%");
        draw_figure(x + PERFORMANCE_COLUMN, LINE_2, "MHZ", m.mhz, "");
        x += PERFORMANCE_WIDTH;
    }
    if (groups & MEMORY) {
        draw_figure(x, LINE_1, "FREE", m.free / 1024, "K");
        draw_figure(x, LINE_2, "BLOCK", m.block / 1024, "K");
        draw_figure(x + MEMORY_COLUMN, LINE_1, "EXT", m.extensions / 1024, "K");
    }
    DisplayLayer_SetSurface(layer, RV_FIELD(layer, DisplayLayer_draw_surface, void *));
    own_us += Clock_GetMicroseconds() - start;
}

static void changed(int booting)
{
    (void)booting;
    int groups = wanted_groups();
    if ((groups & FRAME_TIME) && !graphing) {
        column_at = Clock_GetMicroseconds();
        for (unsigned i = 0; i < COLUMNS; i++)
            peaks[i] = 0;
    }
    graphing = groups & FRAME_TIME;
    if (!(groups & AUDIO))
        have_drops = 0;
    if (shown && (!groups || ((shown ^ groups) & (AUDIO | COUNTDOWN)) ||
                  strip_height_for(shown) != strip_height_for(groups)))
        close_strip();
    if (!groups && !watching && !capturing()) {
        latest.time = 0;
        stop();
    } else if (!timer) {
        load_count = load_sum = 0;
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
    if (timer) {
        pass_at = Clock_GetMicroseconds();
        pass_pictures = pictures;
        own_us = 0;
        in_pass = 1;
        sample_load(pass_at);
    }
    return rv_hook_next(next, (uint32_t)loop_timer, 0, 0, 0, 0, 0);
}

/* The end of a pass: the loop waits for its timer. */
static uint32_t on_wait(void *queue, void *out, void **node, const void *next)
{
    if (in_pass) {
        uint32_t now = Clock_GetMicroseconds();
        uint32_t us = now - pass_at - own_us;
        /* Idle work still counts toward MAX, but has no frame budget. */
        if (graphing && timer && pictures != pass_pictures) {
            advance_graph(now);
            /* Clip at 50 ms. */
            unsigned height =
                us >= 50000 ? PEAK_STEPS : (us * PEAK_STEPS + 49999) / 50000;
            if (height > peaks[column])
                peaks[column] = height;
        }
        if (capture.state == CAP_RUNNING)
            observe_pass(now, us, pictures != pass_pictures);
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

static void watch(void)
{
    watch_at = Clock_GetMicroseconds();
    watching = 1;
    changed(0);
}

static void start_capture(const struct record_options *requested)
{
    if (capturing()) {
        if (capture.state == CAP_RUNNING) {
            struct metrics m = {.time = Clock_GetMicroseconds()};
            if (!capture.samples || m.time != sampled_at) {
                collect_metrics(&m, options.data != CPU_ONLY);
                capture_interval(&m);
            }
        }
        finish_capture();
        return;
    }
    if (!timeline)
        timeline = rv_alloc(self, MAX_SAMPLES * sizeof *timeline);
    if (!timeline) {
        rv_log("developer-tools: no memory for recording");
        return;
    }
    capture.state = CAP_IDLE;
    profile_reset();
    title_count = 0;
    window = (struct interval){0};
    previous_layout = previous_touch = slow_frames = worst_us = 0;
    recording_overlays = wanted_groups();
    const struct rv_debug_info *info = rv_debug_info();
    recording_core = info ? info->core_build : 0;
    options = *requested;
    save_status = IN_MEMORY;
    capture_at = Clock_GetMicroseconds();
    capture = (struct capture){.state = CAP_WAIT,
                               .minimum = 101,
                               .drops = options.data == CPU_ONLY ? UINT32_MAX : 0,
                               .boosted = options.data == AUDIO_ONLY ? UINT32_MAX : 0};
    changed(0);
    if (!timer) {
        capture.state = CAP_IDLE;
    } else if (options.data != AUDIO_ONLY) {
        /* Let Arcade choose its host callbacks if it launches during the delay. */
        profile_enable(1);
    }
}

/* Each bar is a share of all samples. Boost can overlap any clock level. */
static void report_bar(const struct rv_canvas *canvas, int y, int height,
                       const char *label, uint32_t count)
{
    char text[20];
    int width = canvas->width;
    int track = width - 180;
    int fill = (count * track + capture.samples / 2) / capture.samples;
    int top = y + (height - 8) / 2;
    rv_canvas_text(canvas, 12, y, 72, height, label, 0, RV_ALIGN_LEFT, RV_CANVAS_TEXT);
    rv_canvas_rect(canvas, 86, top, track, 8, RV_CANVAS_FILL);
    if (count)
        rv_canvas_rect(canvas, 86, top, fill ? fill : 1, 8, RV_CANVAS_ACCENT);
    rv_format(text, sizeof text, "%u", (unsigned)count);
    rv_canvas_text(canvas, width - 90, y, 32, height, text, 0, RV_ALIGN_RIGHT,
                   RV_CANVAS_TEXT);
    rv_format(text, sizeof text, "%u%%",
              (unsigned)((count * 100 + capture.samples / 2) / capture.samples));
    rv_canvas_text(canvas, width - 56, y, 44, height, text, 0, RV_ALIGN_RIGHT,
                   RV_CANVAS_ACCENT);
}

static void report(int width, int height)
{
    if (capture.state != CAP_DONE || !capture.samples)
        return;
    struct rv_canvas canvas;
    rv_canvas_begin(&canvas, width, height);
    int cpu = capture.boosted != UINT32_MAX;
    int sound = capture.drops != UINT32_MAX;
    int bottom = height - strip_height_for(wanted_groups());
    char text[40];
    if (capture.samples == 1)
        rv_format(text, sizeof text, "%s", rv_text(self, RV_TEXT(caption, sample)));
    else
        rv_format(text, sizeof text, rv_text(self, RV_TEXT(caption, samples)),
                  (unsigned)capture.samples);
    rv_canvas_text(&canvas, 12, 0, width - 24, 28, text, 0, RV_ALIGN_LEFT,
                   RV_CANVAS_TEXT);
    rv_text_id status = save_status == SAVED         ? RV_TEXT(caption, saved)
                        : save_status == SAVE_FAILED ? RV_TEXT(caption, failed)
                                                     : RV_TEXT(memory);
    rv_canvas_text(&canvas, 12, 0, width - 24, 28, rv_text(self, status), 0,
                   RV_ALIGN_RIGHT, RV_CANVAS_PARAGRAPH);
    rv_canvas_rect(&canvas, 12, 28, width - 24, 1, RV_CANVAS_SEPARATOR);
    int y = 31;
    if (cpu) {
        static const unsigned clocks[] = {216, 108, 36, 18};
        int row = (bottom - y - (sound ? 48 : 25)) / 5;
        for (unsigned i = 0; i < RV_COUNT(clocks); i++) {
            rv_format(text, sizeof text, rv_text(self, RV_TEXT(caption, clock)),
                      clocks[i]);
            report_bar(&canvas, y, row, text, capture.levels[i]);
            y += row;
        }
        rv_canvas_rect(&canvas, 12, y, width - 24, 1, RV_CANVAS_SEPARATOR);
        report_bar(&canvas, y, row, rv_text(self, RV_TEXT(caption, boost)),
                   capture.boosted);
        y += row;
        rv_canvas_rect(&canvas, 12, y, width - 24, 1, RV_CANVAS_SEPARATOR);
        rv_format(text, sizeof text, rv_text(self, RV_TEXT(caption, slow)),
                  slow_frames);
        rv_canvas_text(&canvas, 12, y, width / 2 - 16, 24, text, 0, RV_ALIGN_LEFT,
                       RV_CANVAS_TEXT);
        rv_format(text, sizeof text, rv_text(self, RV_TEXT(caption, peak)),
                  (worst_us + 500) / 1000);
        rv_canvas_text(&canvas, width / 2, y, width / 2 - 12, 24, text, 0,
                       RV_ALIGN_RIGHT, RV_CANVAS_TEXT);
        y += 24;
    }
    if (sound) {
        if (cpu)
            rv_canvas_rect(&canvas, 12, y, width - 24, 1, RV_CANVAS_SEPARATOR);
        int half = width / 2;
        int line = bottom - y;
        if (capture.minimum <= 100)
            rv_format(text, sizeof text, "%u%%", (unsigned)capture.minimum);
        else
            rv_format(text, sizeof text, "%s",
                      rv_text(self, RV_TEXT(caption, unavailable)));
        rv_canvas_text(&canvas, 12, y, half - 24, line,
                       rv_text(self, RV_TEXT(caption, minimum)), 0, RV_ALIGN_LEFT,
                       RV_CANVAS_TEXT);
        rv_canvas_text(&canvas, 12, y, half - 24, line, text, 0, RV_ALIGN_RIGHT,
                       RV_CANVAS_ACCENT);
        rv_canvas_rect(&canvas, half, y + 6, 1, line - 12, RV_CANVAS_SEPARATOR);
        rv_format(text, sizeof text, "%u", (unsigned)capture.drops);
        rv_canvas_text(&canvas, half + 12, y, half - 24, line,
                       rv_text(self, RV_TEXT(caption, drops)), 0, RV_ALIGN_LEFT,
                       RV_CANVAS_TEXT);
        rv_canvas_text(&canvas, half + 12, y, half - 24, line, text, 0, RV_ALIGN_RIGHT,
                       RV_CANVAS_ACCENT);
    }
}

static const struct tool_service service = {
    .changed = changed,
    .watch = watch,
    .record = start_capture,
    .metrics = &latest,
    .capture = &capture,
    .save_status = &save_status,
    .report = report,
    .page = recording_page,
};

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
