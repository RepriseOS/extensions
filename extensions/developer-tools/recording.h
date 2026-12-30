/* SPDX-License-Identifier: GPL-3.0-only */

/* Format the same bounded pages for disk and USB. Keep binary samples until
 * the measurement ends so JSON formatting and disk writes cannot affect it. */
enum { MAX_SAMPLES = 640, PAGE_ROWS = 4 };

#include "game_profile.h"

struct interval {
    uint32_t ms, layout, peak_us, peak_ms, peak_layout, drops, rate;
    uint16_t transitions, frames, slow, fps, mhz;
    uint16_t callback_tenths;
    uint8_t buttons, cpu, buffer;
    uint8_t wheel : 1, boosted : 1, music : 1, game : 5;
};

_Static_assert(sizeof(struct interval) == 44, "recording sample size");
static struct interval *timeline, window;
static uint32_t previous_layout, previous_touch, previous_count;
static uint32_t recording_core, recording_overlays;

/* Keep titles in the recorder, independent of the game's heap and lifetime.
 * Slot zero means the title was unavailable. */
enum { GAME_TITLES = 8, TITLE_BYTES = 48 };

static char (*titles)[TITLE_BYTES];
static unsigned title_count;

static unsigned game_title(void)
{
    char name[TITLE_BYTES];
    if (GameSystem_GetGameName(name, sizeof name, 1) <= 0)
        return 0;
    for (unsigned i = 0; i < title_count; i++)
        if (!strcmp(titles[i], name))
            return i + 1;
    if (title_count == GAME_TITLES)
        return 0;
    if (!titles)
        titles = rv_alloc(self, GAME_TITLES * sizeof *titles);
    if (!titles)
        return 0;
    rv_format(titles[title_count], TITLE_BYTES, "%s", name);
    return ++title_count;
}

static void sample_game(void)
{
    if (window.layout != RES_Game_Running_Layout &&
        window.layout != RES_Game_Screen_Layout)
        return;
    void *service = GamesService_Get();
    if (!service || RV_FIELD(service, GamesService_selected_index, int32_t) < 0)
        return;
    window.game = game_title();
    if (window.layout != RES_Game_Running_Layout || options.data == AUDIO_ONLY ||
        !GamesService_IsGameActive(service))
        return;
    profile_sample(capture.samples);
    void *runtime = GameRuntime_Get();
    if (runtime) {
        /* A snapshot of the last callback, distinct from UI pass timing. */
        unsigned us = RV_FIELD(runtime, GameRuntime_frame_time, volatile uint32_t);
        if (us && us < UINT16_MAX * 100u)
            window.callback_tenths = (us + 99) / 100;
    }
}

static uint32_t active_layout(void)
{
    void *manager = UI_GetLayoutManager();
    return manager ? RV_FIELD(manager, LayoutManager_layout, uint32_t) : 0;
}

static unsigned slow_frames, worst_us;

/* Only observe input. A button can be held across several samples. */
static void observe_pass(uint32_t now, uint32_t us, int picture)
{
    uint32_t layout = active_layout();
    if (previous_layout && layout != previous_layout && window.transitions < UINT16_MAX)
        window.transitions++;
    window.layout = previous_layout = layout;
    window.buttons |= RV_FIELD(WheelState, WheelState_buttons, volatile uint32_t);
    uint32_t touch = RV_FIELD(WheelState, WheelState_touch, volatile uint32_t);
    if ((previous_touch & touch & WheelTouch_Down) &&
        ((previous_touch ^ touch) & WheelTouch_PositionMask))
        window.wheel = 1;
    previous_touch = touch;
    if (!picture)
        return;
    if (window.frames < UINT16_MAX)
        window.frames++;
    if (us > 33333 && window.slow < UINT16_MAX)
        window.slow++;
    if (us > window.peak_us) {
        window.peak_us = us;
        window.peak_ms = (now - capture_at) / 1000 - options.delay * 1000;
        window.peak_layout = layout;
    }
}

static void sample_interval(const struct metrics *m, uint32_t elapsed)
{
    window.ms = elapsed / 1000 - options.delay * 1000;
    window.cpu = m->cpu;
    window.mhz = m->mhz;
    window.boosted = m->boost != 0;
    window.fps = m->fps;
    if (!window.layout)
        window.layout = previous_layout;
    if (options.data != CPU_ONLY) {
        window.buffer = m->capacity ? m->fill * 100 / m->capacity : 101;
        window.drops = m->underruns - previous_count;
        previous_count = m->underruns;
        window.rate = m->rate;
        window.music = RV_FIELD(AudioMixer, AudioMixer_effects, uint32_t) &&
                       AudioMixer_IsMusicActive(AudioMixer);
    }
    sample_game();
    slow_frames += window.slow;
    if (window.peak_us > worst_us)
        worst_us = window.peak_us;
    timeline[capture.samples] = window;
    window = (struct interval){0};
}

static const char *boolean(unsigned value)
{
    return value ? "true" : "false";
}

/* Resolve only at export. Keep the numeric id even with a name. */
static unsigned screen_field(char *out, unsigned capacity, const char *key, uint32_t id)
{
#ifdef RV_HAS_DEBUG_SCREEN
    const char *owner = NULL;
    const char *screen = RV_OPTIONAL(rv_debug_screen, NULL, id, &owner);
    if (screen && owner && strlen(owner) + strlen(screen) <= 64) {
        const char *parts[] = {owner, screen};
        for (unsigned i = 0; i < 2; i++)
            for (const unsigned char *p = (const unsigned char *)parts[i]; *p; p++)
                if (*p < 32 || *p > 126 || *p == '"' || *p == '\\')
                    return 0;
        return rv_format(out, capacity, ",\"%s\":\"%s/%s\"", key, owner, screen);
    }
#else
    (void)out;
    (void)capacity;
    (void)key;
    (void)id;
#endif
    return 0;
}

static unsigned format_interval(char *out, unsigned capacity, const struct interval *s,
                                unsigned index)
{
    unsigned n = rv_format(out, capacity,
                           "{\"time_ms\":%u,\"layout_id\":%u,\"layout_changes\":%u,"
                           "\"wheel_motion\":%s,\"buttons\":[",
                           (unsigned)s->ms, (unsigned)s->layout,
                           (unsigned)s->transitions, boolean(s->wheel));

    static const struct {
        unsigned mask;
        const char *name;
    } keys[] = {{WheelButton_Menu, "menu"},
                {WheelButton_Center, "select"},
                {WheelButton_Play, "play"},
                {WheelButton_Previous, "previous"},
                {WheelButton_Next, "next"}};

    int any = 0;
    for (unsigned i = 0; i < RV_COUNT(keys); i++) {
        if (s->buttons & keys[i].mask) {
            n += rv_format(out + n, capacity - n, "%s\"%s\"", any ? "," : "",
                           keys[i].name);
            any = 1;
        }
    }
    n += rv_format(out + n, capacity - n, "]");
    if (options.data != AUDIO_ONLY) {
        n += rv_format(
            out + n, capacity - n,
            ",\"fps\":%u,\"frames\":%u,\"slow_frames\":%u,\"max_frame_us\":%u,"
            "\"cpu_percent\":%u,\"mhz\":%u,\"boost\":%s",
            (unsigned)s->fps, (unsigned)s->frames, (unsigned)s->slow,
            (unsigned)s->peak_us, (unsigned)s->cpu, (unsigned)s->mhz,
            boolean(s->boosted));
        if (s->peak_us)
            n += rv_format(out + n, capacity - n,
                           ",\"peak_at_ms\":%u,\"peak_layout_id\":%u",
                           (unsigned)s->peak_ms, (unsigned)s->peak_layout);
    }
    n += screen_field(out + n, capacity - n, "screen", s->layout);
    if (s->peak_us)
        n += screen_field(out + n, capacity - n, "peak_screen", s->peak_layout);
    if (s->game) {
        char escaped[TITLE_BYTES * 2];
        unsigned len = 0;
        for (const char *p = titles[s->game - 1]; *p; p++) {
            if (*p == '"' || *p == '\\')
                escaped[len++] = '\\';
            escaped[len++] = (unsigned char)*p < 32 ? ' ' : *p;
        }
        escaped[len] = 0;
        n += rv_format(out + n, capacity - n, ",\"game\":\"%s\"", escaped);
    }
    n += profile_json(out + n, capacity - n, index);
    if (s->callback_tenths)
        n += rv_format(out + n, capacity - n, ",\"game_callback_us\":%u",
                       s->callback_tenths * 100u);
    if (options.data != CPU_ONLY) {
        n += rv_format(out + n, capacity - n,
                       ",\"music_active\":%s,\"sample_rate\":%u,\"underruns\":%u,"
                       "\"buffer_percent\":",
                       boolean(s->music), (unsigned)s->rate, (unsigned)s->drops);
        if (s->buffer <= 100)
            n += rv_format(out + n, capacity - n, "%u", (unsigned)s->buffer);
        else
            n += rv_format(out + n, capacity - n, "null");
    }
    return n + rv_format(out + n, capacity - n, "}");
}

static unsigned format_header(char *json, unsigned capacity)
{
    char cpu[64] = "null", minimum[12] = "null", drops[12] = "null", boost[12] = "null";
    if (capture.boosted != UINT32_MAX) {
        rv_format(cpu, sizeof cpu, "[%u,%u,%u,%u]", (unsigned)capture.levels[0],
                  (unsigned)capture.levels[1], (unsigned)capture.levels[2],
                  (unsigned)capture.levels[3]);
        rv_format(boost, sizeof boost, "%u", (unsigned)capture.boosted);
    }
    if (capture.drops != UINT32_MAX)
        rv_format(drops, sizeof drops, "%u", (unsigned)capture.drops);
    if (capture.minimum <= 100)
        rv_format(minimum, sizeof minimum, "%u", (unsigned)capture.minimum);
    return rv_format(json, capacity,
                     "{\"state\":\"complete\",\"samples\":%u,\"levels\":%s,\"minimum_"
                     "percent\":%s,\"underruns\":%s,\"boosted\":%s,"
                     "\"context\":{\"firmware_id\":\"%08x\",\"core_build\":\"%08x\","
                     "\"interval_ms\":%u,"
                     "\"duration_s\":%u,\"delay_s\":%u,\"metrics\":\"%s\",\"timer\":%s,"
                     "\"overlay\":%s,"
                     "\"levels_mhz\":[216,108,36,18],\"slow_frame_threshold_us\":33333}"
                     ",\"timeline\":[\n",
                     (unsigned)capture.samples, cpu, minimum, drops, boost,
                     (unsigned)RV_FIRMWARE_ID, (unsigned)recording_core, UPDATE_MS,
                     (unsigned)options.duration, (unsigned)options.delay,
                     options.data == CPU_ONLY     ? "cpu"
                     : options.data == AUDIO_ONLY ? "audio"
                                                  : "both",
                     boolean(options.countdown), boolean(recording_overlays));
}

/* The USB caller also checks the generation across pages. */
static unsigned recording_page(unsigned page, char *out, unsigned capacity,
                               uint32_t *generation, int *last)
{
    unsigned first = page * PAGE_ROWS, count = capture.samples;
    if (capture.state != CAP_DONE || first >= count || !timeline)
        return 0;
    *generation = capture_at;
    unsigned n = first ? 0 : format_header(out, capacity);
    for (unsigned i = first; i < count && i < first + PAGE_ROWS; i++) {
        if (i)
            n += rv_format(out + n, capacity - n, ",\n");
        n += format_interval(out + n, capacity - n, &timeline[i], i);
    }
    *last = first + PAGE_ROWS >= count;
    if (*last)
        n += rv_format(out + n, capacity - n, "\n]}\n");
    if (n >= capacity - 1 || capture.state != CAP_DONE || *generation != capture_at)
        return 0;
    return n;
}

static int save_recording(void)
{
    char path[80];
    struct rv_date_time date;
    if (rv_stock_date_time_get(&date) != RV_OK)
        return SAVE_FAILED;
    rv_format(path, sizeof path, "Recordings/%04u%02u%02u-%02u%02u%02u-%u.json",
              date.year, date.month, date.day, date.hour, date.minute, date.second,
              (unsigned)capture_at);
    struct rv_file *file;
    if (rv_file_open(self, path, RV_FILE_READ, &file) == RV_OK) {
        rv_file_close(self, file);
        return SAVE_FAILED;
    }
    char *json = rv_alloc(self, RECORD_PAGE_BYTES);
    if (!json)
        return SAVE_FAILED;
    int status = SAVE_FAILED;
    if (rv_file_open(self, path, RV_FILE_WRITE, &file) == RV_OK) {
        for (unsigned page = 0;; page++) {
            uint32_t generation;
            int last;
            unsigned n =
                recording_page(page, json, RECORD_PAGE_BYTES, &generation, &last);
            if (!n || rv_file_write(self, file, json, n) != RV_OK)
                break;
            if (last) {
                status = SAVED;
                break;
            }
        }
        rv_file_close(self, file);
        if (status != SAVED)
            rv_file_delete(self, path);
    }
    rv_free(self, json);
    return status;
}
