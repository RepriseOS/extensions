/* SPDX-License-Identifier: GPL-3.0-only */

/* Format the same bounded pages for disk and USB. Keep binary samples until
 * the measurement ends so JSON formatting and disk writes cannot affect it. */
enum { MAX_SAMPLES = 640, PAGE_ROWS = 6 };

struct interval {
    uint32_t ms, layout, buttons, wheel, transitions;
    uint32_t fps, frames, slow, peak_us, peak_ms, peak_layout;
    uint32_t cpu, mhz, boosted, buffer, drops, rate, music;
};
static struct interval *timeline, window;
static uint32_t previous_layout, previous_touch, previous_count;
static uint32_t recording_core, recording_overlays, recording_layout;

static uint32_t active_layout(void)
{
    void *manager = UI_GetLayoutManager();
    return manager ? RV_FIELD(manager, LayoutManager_layout, uint32_t) : 0;
}

static unsigned slow_frames, worst_us;

static const char *layout_name(uint32_t layout)
{
    if (layout && layout == recording_layout)
        return "Record";
    switch (layout) {
    case RES_MediaLists_Albums_WithArtistName_Layout:
    case RES_MediaLists_Albums_WithTrackCount_Layout:
        return "Albums";
    case RES_MediaLists_Podcasts_WithEpisodeCount_Layout:
        return "Podcasts";
    case RES_VideosMenu_Layout:
        return "Videos";
    case RES_ExtrasMenu_Layout:
        return "Extras";
    case RES_MainMenus_Main_Radio_Layout:
    case RES_MainMenus_Main_Layout:
        return "Main Menu";
    case RES_MusicMenu_Layout:
        return "Music";
    case RES_SettingsMenu_Main_Layout:
        return "Settings";
    case RES_MusicMenu_Songs_Layout:
    case RES_MediaLists_Songs_Plain_Layout:
    case RES_MediaLists_Songs_WithArtistAndArtwork_Layout:
    case RES_MediaLists_Songs_WithArtist_Layout:
        return "Songs";
    case RES_NowPlaying_Idle_Layout:
        return "Now Playing";
    default:
        return "Other";
    }
}

/* Only observe input. A button can be held across several samples. */
static void observe_pass(uint32_t now, uint32_t us, int picture)
{
    uint32_t layout = active_layout();
    if (previous_layout && layout != previous_layout)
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
    window.frames++;
    if (us > 33333)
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

static unsigned format_interval(char *out, unsigned capacity, const struct interval *s)
{
    unsigned n = rv_format(
        out, capacity,
        "{\"time_ms\":%u,\"screen\":\"%s\",\"layout_id\":%u,\"layout_changes\":%u,"
        "\"wheel_motion\":%s,\"buttons\":[",
        (unsigned)s->ms, layout_name(s->layout), (unsigned)s->layout,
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
            n += rv_format(
                out + n, capacity - n,
                ",\"peak_at_ms\":%u,\"peak_screen\":\"%s\",\"peak_layout_id\":%u",
                (unsigned)s->peak_ms, layout_name(s->peak_layout),
                (unsigned)s->peak_layout);
    }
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
        n += format_interval(out + n, capacity - n, &timeline[i]);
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
