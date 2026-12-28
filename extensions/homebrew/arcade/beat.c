/* SPDX-License-Identifier: GPL-3.0-only */

/* beat.* and playback.bands of a cart: the music clock, the beat tracker and
 * its analyser, the downbeat and the mood, all of engine/. The analyser runs
 * only while a cart listens.
 *
 * Based on the beat part of apps-ipod/games/arcade/shell.c of PodBox by
 * Anthony Fletcher, GNU General Public License, version 2 or later. */

#include "shell.h"

#include "player.h" /* before the analyser's headers, which use it */

#include "audio/beat_analyse.h"
#include "audio/beat_track.h"
#include "audio/spectrum_meter.h"
#include "games/arcade/music_bar.h"
#include "games/arcade/music_clock.h"
#include "games/arcade/music_mood.h"

#define BUTTONS 5
#define BEATS_IN_BAR 4
#define BARS_BACK 12

static int listening;
static long bar_ms;             /* the time of a downbeat, -1 before one is known */
static long mood_due;           /* the beat the mood is taken at next, -1 for none */
static int32_t press[BUTTONS];  /* the track's time as each button went down */
static uint32_t ticks, bands_at; /* the tick the spectrum was worked out at */

static void forget_bar(void)
{
    music_bar_reset();
    music_mood_reset();
    bar_ms = mood_due = -1;
}

void beat_start(void)
{
    player_look();
    music_clock_reset();
    beat_track_reset();
    forget_bar();
    if (listening)
        beat_analyse_stop();
    listening = 0;
    player_track_changed(); /* before the cart began */
    beat_forget_presses();
}

void beat_forget_presses(void)
{
    for (int i = 0; i < BUTTONS; i++)
        press[i] = -1;
}

void beat_go_on(void)
{
    player_look();
    music_clock_resume();
}

void beat_press(int button)
{
    if (press[button] < 0)
        press[button] = (int32_t)music_clock_now();
}

/* Before each tick of the engine. */
void beat_tick(void)
{
    struct arcade_music heard;
    unsigned long at;
    ticks++;
    player_look();
    heard.jumped = !music_clock_tick();
    heard.changed = player_track_changed();
    if (heard.jumped) { /* a seek or another song: the tempo starts over */
        if (listening)
            beat_analyse_start();
        else
            beat_track_reset();
        forget_bar();
    }
    if (listening) {
        beat_analyse_poll();
        music_bar_listen();
    }
    const unsigned long now = music_clock_ms(), left = music_clock_left_ms();
    if (mood_due >= 0 && (long)now >= mood_due) {
        music_mood_beat();
        mood_due = -1;
    }
    if (mood_due < 0 && beat_track_next(now + 1, 0, &at, NULL))
        mood_due = (long)at;
    heard.clock = (int32_t)now;
    heard.left = left > INT32_MAX ? INT32_MAX : (int32_t)left;
    for (int i = 0; i < BUTTONS; i++) {
        heard.press[i] = press[i];
        press[i] = -1;
    }
    arcade_music(vm, &heard);
}

/* ---- what a cart asks ----------------------------------------------------- */

static void on_listen(void *ctx, int on)
{
    (void)ctx;
    if (on && !listening) {
        beat_analyse_start();
        music_bar_reset();
        bar_ms = -1;
    } else if (!on && listening) {
        beat_analyse_stop();
    }
    listening = on;
}

static void on_state(void *ctx, int32_t out[6])
{
    struct beat_track track;
    (void)ctx;
    beat_track_get(&track);
    out[0] = track.locked;
    out[1] = (int32_t)track.bpm;
    out[2] = (int32_t)track.period_ms;
    out[3] = (int32_t)track.confidence;
    out[4] = (int32_t)beat_track_fill();
    out[5] = (int32_t)track.count;
}

static int32_t on_next(void *ctx, int32_t from, int32_t n, int32_t *in_bar)
{
    struct beat_track track;
    unsigned long at;
    int place;
    (void)ctx;
    if (from < 0 || !beat_track_next((unsigned long)from, n, &at, &place))
        return -1;
    *in_bar = place;
    if (bar_ms < 0)
        return (int32_t)at;
    /* Counted from the downbeat, to the nearest beat: the tracker's own count
     * can move when it decides again. */
    beat_track_get(&track);
    const long period = (long)track.period_ms, away = (long)at - bar_ms + period / 2;
    const long beats = away >= 0 ? away / period : -((period - 1 - away) / period);
    *in_bar = (int32_t)((beats % BEATS_IN_BAR + BEATS_IN_BAR) % BEATS_IN_BAR);
    if (*in_bar == 0 && (long)at > bar_ms)
        bar_ms = (long)at;
    return (int32_t)at;
}

static int32_t on_downbeat(void *ctx, int32_t *margin10)
{
    struct beat_track track;
    unsigned long at;
    int place, hits, margin;
    (void)ctx;
    *margin10 = 0;
    beat_track_get(&track);
    if (!track.locked || !beat_track_next(music_clock_ms(), 0, &at, &place))
        return -1;
    /* From a first beat of the tracker's own count, twelve bars back: the
     * downbeat is found from the hits since then. */
    const long zero =
        (long)at - ((long)place + BARS_BACK * BEATS_IN_BAR) * (long)track.period_ms;
    const int first = music_bar_downbeat(zero, (int)track.period_ms);
    bar_ms = first < 0 ? -1 : zero + (long)first * (long)track.period_ms;
    music_bar_working(&hits, &margin);
    *margin10 = margin;
    return first;
}

static int32_t on_now(void *ctx)
{
    (void)ctx;
    return (int32_t)music_clock_now();
}

static void on_mood(void *ctx, int32_t out[3])
{
    struct music_mood mood;
    (void)ctx;
    music_mood_get(&mood);
    out[0] = mood.energy;
    out[1] = mood.flux;
    out[2] = mood.trend;
}

static void on_bands(void *ctx, int32_t *out, int32_t n)
{
    (void)ctx;
    if (bands_at != ticks) { /* once a tick, however often a cart asks */
        bands_at = ticks;
        spectrum_meter_peek();
    }
    for (int32_t i = 0; i < n; i++)
        out[i] = spectrum_meter_get_bar(i, n);
}

/* No track is measured, so none has a record. */
static int on_sound(void *ctx, int32_t out[ARCADE_SOUND_FIELDS])
{
    (void)ctx;
    (void)out;
    return 0;
}

/* The analyser's history runs from the newest back. */
static int32_t on_ahead(void *ctx, int32_t from, int32_t to, int32_t *out, int32_t most)
{
    static int16_t found[BEAT_HISTORY];
    const struct beat_window *window;
    int count = 0;
    int32_t given = 0;
    (void)ctx;
    for (int back = 0; listening && back < BEAT_HISTORY; back++) {
        window = beat_analyse_window(back);
        if (!window || (long)window->time_ms < from)
            break;
        if (window->onset && (long)window->time_ms < to)
            found[count++] = (int16_t)back;
    }
    while (count && given < most) {
        window = beat_analyse_window(found[--count]);
        out[given * 3] = (int32_t)window->time_ms;
        out[given * 3 + 1] = window->onset;
        out[given * 3 + 2] = window->strength;
        given++;
    }
    return given;
}

static int32_t on_horizon(void *ctx)
{
    const struct beat_window *window = listening ? beat_analyse_window(0) : NULL;
    (void)ctx;
    return window ? (int32_t)window->time_ms : -1;
}

const struct arcade_beat cart_beat = {
    .listen = on_listen,
    .state = on_state,
    .next = on_next,
    .downbeat = on_downbeat,
    .now = on_now,
    .mood = on_mood,
    .bands = on_bands,
    .sound = on_sound,
    .ahead = on_ahead,
    .horizon = on_horizon,
};
