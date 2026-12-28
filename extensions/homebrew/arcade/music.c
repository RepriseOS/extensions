/* SPDX-License-Identifier: GPL-3.0-only */

/* playback.* and tracks.* of a cart: the iPod's player and library. A track's
 * number is its place in the list of all songs, which stays the same while the
 * cart runs. A kept game that uses the numbers is dropped when that list has
 * changed. A cart that plays a track itself gets a list of its own; the host
 * drops it when the app ends and the user's own list comes back.
 *
 * Based on apps-ipod/games/arcade/shell_tracks.c of PodBox by Anthony
 * Fletcher, GNU General Public License, version 2 or later. */

#include "shell.h"

#include <string.h>

#include "eapp_media.h"
#include "osos-2.0.5.h"

#define TEXT_BYTES 128
#define YIELD_TRACKS 8 /* looked at between two fills of the sound */
#define VOLUME_STEP 8
#define STAMP_TRACKS 16
#define TIERS 3
#define FULL 256        /* the level of duck() that changes nothing */
#define DUCK_SECONDS 60 /* the longest fade */

static int owned;                /* the cart's own list plays */
static int held;                 /* it is paused because the cart is */
static int32_t wanted = -1;      /* the track of that list */
static int32_t wanted_ms;
static int seek_waits;           /* a seek for the next tick, to seek_ms */
static int32_t seek_ms;
static int32_t walked;           /* tracks the last walk looked at */

/* ---- tracks ---------------------------------------------------------------- */

static int library_used; /* the cart may hold numbers of tracks */

static uint32_t library_count(void)
{
    if (!library_used) {
        library_used = 1;
        eapp_media_reset();
        eapp_media_set_order(EAPP_MEDIA_ORDER_LIST);
    }
    return eapp_media_count(EAPP_MEDIA_TRACKS);
}

static struct eapp_media_track *open_track(int32_t id)
{
    return id >= 0 && (uint32_t)id < library_count() ? eapp_media_track_open((uint32_t)id) : NULL;
}

uint32_t music_library(int used)
{
    if (!used && !library_used)
        return 0;
    const uint32_t count = library_count();
    uint32_t stamp = count;
    for (uint32_t i = 0; count && i < STAMP_TRACKS; i++) {
        struct eapp_media_track *track =
            eapp_media_track_open((uint32_t)((uint64_t)(count - 1) * i / (STAMP_TRACKS - 1)));
        const uint64_t id = track ? eapp_media_track_id(track) : 0;
        eapp_media_track_close(track);
        stamp = (stamp ^ (uint32_t)id ^ (uint32_t)(id >> 32)) * 16777619u;
    }
    return stamp | 1;
}

static void walk_step(void)
{
    if (++walked % YIELD_TRACKS == 0)
        fill_sound();
}

/* The number of the library's track with this persistent id, -1 for none. */
static int32_t find_track(uint64_t persistent)
{
    static uint64_t last_persistent;
    static int32_t last_id = -1;
    if (!persistent)
        return -1;
    if (persistent == last_persistent)
        return last_id;
    last_persistent = persistent;
    last_id = -1;
    const uint32_t count = library_count();
    for (uint32_t i = 0; i < count && last_id < 0; i++) {
        struct eapp_media_track *track = eapp_media_track_open(i);
        if (track && eapp_media_track_id(track) == persistent)
            last_id = (int32_t)i;
        eapp_media_track_close(track);
        walk_step();
    }
    return last_id;
}

static int32_t id_in_list(uint32_t index)
{
    struct eapp_media_track *track = eapp_music_track_open(index);
    const uint64_t persistent = track ? eapp_media_track_id(track) : 0;
    eapp_media_track_close(track);
    return find_track(persistent);
}

static int same_text(const char *a, const char *b)
{
    for (;; a++, b++) {
        const unsigned x = (unsigned char)*a, y = (unsigned char)*b;
        if ((x - 'A' < 26 ? x + 32 : x) != (y - 'A' < 26 ? y + 32 : y))
            return 0;
        if (!x)
            return 1;
    }
}

/* ---- the playing track ------------------------------------------------------ */

static int32_t on_current(void *ctx)
{
    (void)ctx;
    if (eapp_music_state() == EAPP_MUSIC_STOPPED)
        return -1;
    return owned ? wanted : id_in_list(eapp_music_track_index());
}

static void on_position(void *ctx, int32_t out[2])
{
    (void)ctx;
    out[0] = (int32_t)eapp_music_position();
    out[1] = (int32_t)eapp_music_duration();
}

static int read_text(const struct eapp_media_track *track, int what, char *buffer, int capacity)
{
    int (*const read[])(const struct eapp_media_track *, char *, size_t) = {
        [ARCADE_TRACK_TITLE] = eapp_media_track_title,
        [ARCADE_TRACK_ARTIST] = eapp_media_track_artist,
        [ARCADE_TRACK_ALBUM] = eapp_media_track_album,
        [ARCADE_TRACK_GENRE] = eapp_media_track_genre,
    };
    if (capacity < 1)
        return 0;
    buffer[0] = 0;
    if (!track || read[what](track, buffer, (size_t)capacity) < 0)
        return 0;
    return (int)strlen(buffer);
}

static int on_text(void *ctx, int what, char *buffer, int capacity)
{
    (void)ctx;
    if (eapp_music_state() == EAPP_MUSIC_STOPPED || what < 0 || what > ARCADE_TRACK_ALBUM)
        return 0;
    struct eapp_media_track *track =
        owned ? open_track(wanted) : eapp_music_track_open(eapp_music_track_index());
    const int length = read_text(track, what, buffer, capacity);
    eapp_media_track_close(track);
    return length;
}

/* Made at the next tick: a cart may seek many times in one. */
static void on_seek(void *ctx, int32_t ms)
{
    (void)ctx;
    seek_waits = 1;
    seek_ms = ms < 0 ? 0 : ms;
}

/* duck() sets the level at which the host adds the music to the game's sounds.
 * The volume stays as it is. */
static int32_t level = FULL, level_from, level_to = FULL;
static uint32_t level_since, level_ms;

static void set_level(int32_t next)
{
    static uint32_t full; /* the host's level without a duck */
    if (next == level)
        return;
    if (level == FULL)
        full = GameAudio_GetMixerLevel();
    level = next;
    GameAudio_SetMixerLevel(full * (uint32_t)level / FULL);
}

static void fade_level(void)
{
    const uint32_t passed = eapp_ticks_ms() - level_since;
    set_level(passed >= level_ms
                  ? level_to
                  : level_from + (level_to - level_from) * (int32_t)passed / (int32_t)level_ms);
}

static void on_duck(void *ctx, int32_t to, int32_t ticks_long)
{
    const int32_t rate = arcade_rate(vm);
    (void)ctx;
    if (ticks_long > DUCK_SECONDS * rate)
        ticks_long = DUCK_SECONDS * rate;
    level_from = level;
    level_to = to;
    level_since = eapp_ticks_ms();
    level_ms = (uint32_t)(ticks_long * 1000 / rate);
    fade_level();
}

static int32_t on_volume(void *ctx, int32_t steps)
{
    const int32_t limit = (int32_t)eapp_music_volume_limit();
    int32_t volume = (int32_t)eapp_music_volume();
    (void)ctx;
    if (steps) {
        volume += steps * VOLUME_STEP;
        volume = volume < 0 ? 0 : volume > limit ? limit : volume;
        eapp_music_set_volume((uint32_t)volume);
    }
    return limit ? volume * 100 / limit : 0;
}

/* ---- a track of the cart's choice ------------------------------------------- */

static int on_play(void *ctx, int32_t id, int32_t ms)
{
    (void)ctx;
    struct eapp_media_track *track = open_track(id);
    if (!track)
        return 0;
    eapp_music_clear_list();
    const int added = eapp_music_append(track) == 0;
    eapp_media_track_close(track);
    owned = 1;
    held = 0;
    wanted = added ? id : -1;
    wanted_ms = ms;
    seek_waits = ms > 0;
    seek_ms = ms;
    if (added)
        eapp_music_play_track(0);
    return added;
}

static void on_stop(void *ctx)
{
    (void)ctx;
    seek_waits = 0;
    if (eapp_music_state() == EAPP_MUSIC_PLAYING)
        eapp_music_play_pause();
}

static int on_started(void *ctx)
{
    (void)ctx;
    return !seek_waits && eapp_music_state() == EAPP_MUSIC_PLAYING &&
           (int32_t)eapp_music_position() > wanted_ms;
}

/* ---- the library ------------------------------------------------------------ */

static int passes(const struct eapp_media_track *track, const struct arcade_filter *filter)
{
    char text[TEXT_BYTES];
    if (!track)
        return 0;
    const int32_t length = (int32_t)eapp_media_track_duration_ms(track);
    if ((filter->minlen && length < filter->minlen) ||
        (filter->maxlen && length > filter->maxlen))
        return 0;
    if (filter->decade && (int32_t)eapp_media_track_year(track) / 10 * 10 != filter->decade)
        return 0;
    if (filter->genre && (!read_text(track, ARCADE_TRACK_GENRE, text, sizeof text) ||
                          !same_text(text, filter->genre)))
        return 0;
    return !filter->artist || (read_text(track, ARCADE_TRACK_ARTIST, text, sizeof text) &&
                               same_text(text, filter->artist));
}

/* 1 for a filter that lets every song through. The library has songs only, so
 * leaving spoken word out changes nothing. */
static int is_open(const struct arcade_filter *filter)
{
    return !filter || (!filter->minlen && !filter->maxlen && !filter->decade && !filter->genre &&
                       !filter->artist);
}

/* Counts what passes; `most` of it, each as likely as any other, go to
 * `out`. */
static int32_t walk(const struct arcade_filter *filter, int32_t most, int32_t *out)
{
    const uint32_t count = library_count();
    int32_t found = 0;
    walked = 0;
    for (uint32_t i = 0; i < count; i++) {
        struct eapp_media_track *track = eapp_media_track_open(i);
        if (passes(track, filter)) {
            const int32_t slot =
                found < most ? found : (int32_t)eapp_random_below((uint32_t)found + 1);
            if (slot < most)
                out[slot] = (int32_t)i;
            found++;
        }
        eapp_media_track_close(track);
        walk_step();
    }
    return found;
}

static int32_t on_count(void *ctx, const struct arcade_filter *filter)
{
    (void)ctx;
    walked = 0;
    return is_open(filter) ? (int32_t)library_count() : walk(filter, 0, NULL);
}

static int32_t on_pick(void *ctx, int32_t most, const struct arcade_filter *filter, int32_t *out)
{
    (void)ctx;
    walked = 0;
    if (most <= 0)
        return 0;
    const int32_t count = (int32_t)library_count();
    if (!is_open(filter)) {
        const int32_t found = walk(filter, most, out);
        return found < most ? found : most;
    }
    /* Any song will do, so none has to be read: with fewer wanted than there
     * are, a drawn one that is there already gives way to the newest. */
    if (most > count)
        most = count;
    for (int32_t i = 0; i < most; i++) {
        const int32_t newest = count - most + i;
        out[i] = (int32_t)eapp_random_below((uint32_t)newest + 1);
        for (int32_t k = 0; k < i; k++)
            if (out[k] == out[i]) {
                out[i] = newest;
                break;
            }
    }
    for (int32_t i = most - 1; i > 0; i--) {
        const uint32_t k = eapp_random_below((uint32_t)i + 1);
        const int32_t other = out[i];
        out[i] = out[k];
        out[k] = other;
    }
    return most;
}

static int on_field(void *ctx, int32_t id, int field, int32_t *number, char *buffer, int capacity)
{
    struct eapp_media_track *track = open_track(id);
    int kind = 0;
    (void)ctx;
    if (!track)
        return 0;
    if (field == ARCADE_TRACK_YEAR || field == ARCADE_TRACK_LENGTH) {
        *number = (int32_t)(field == ARCADE_TRACK_YEAR ? eapp_media_track_year(track)
                                                       : eapp_media_track_duration_ms(track));
        kind = 1;
    } else if (field >= ARCADE_TRACK_TITLE && field <= ARCADE_TRACK_GENRE) {
        kind = read_text(track, field, buffer, capacity) ? 2 : 0;
    }
    eapp_media_track_close(track);
    return kind;
}

/* What a song is compared by, and the songs like it found so far. */
struct near {
    int32_t id;
    uint32_t decade;
    int has_genre;
    int32_t found[TIERS];
    int32_t tier[TIERS][ARCADE_NEAR_MAX];
    char genre[TEXT_BYTES];
};

static struct near near_to[ARCADE_NEAR_IDS];

static void near_start(struct near *near, int32_t id)
{
    struct eapp_media_track *track = open_track(id);
    near->id = id;
    near->decade = eapp_media_track_year(track) / 10;
    near->has_genre = read_text(track, ARCADE_TRACK_GENRE, near->genre, sizeof near->genre) > 0;
    memset(near->found, 0, sizeof near->found);
    eapp_media_track_close(track);
}

/* Each song of a group is as likely as any other to be among its `most`. */
static void near_add(struct near *near, int32_t id, const char *genre, uint32_t decade,
                     int32_t most)
{
    const int genre_fits = near->has_genre && same_text(genre, near->genre);
    const int decade_fits = decade && decade == near->decade;
    if (id == near->id || (!genre_fits && !decade_fits))
        return;
    const int t = genre_fits ? !decade_fits : 2;
    const int32_t found = near->found[t]++;
    const int32_t slot = found < most ? found : (int32_t)eapp_random_below((uint32_t)found + 1);
    if (slot < most)
        near->tier[t][slot] = id;
}

static int32_t near_give(const struct near *near, int32_t most, int32_t *out)
{
    int32_t given = 0;
    for (int t = 0; t < TIERS; t++)
        for (int32_t i = 0; i < near->found[t] && i < most && given < most; i++)
            out[given++] = near->tier[t][i];
    return given;
}

/* Up to `most` songs like each of `ids`: of its genre and decade first, then
 * of its genre, then of its decade, each group drawn at random. One walk
 * serves all of them. By sound no song is like another: none is measured. */
static int32_t on_near(void *ctx, const int32_t *ids, int32_t count, int32_t most, int sound,
                       int32_t *out)
{
    int32_t found = 0;
    (void)ctx;
    walked = 0;
    if (most <= 0 || count <= 0 || most > ARCADE_NEAR_MAX || count > ARCADE_NEAR_IDS)
        return 0;
    for (int32_t i = 0; i < count * most; i++)
        out[i] = -1;
    if (sound)
        return 0;
    for (int32_t i = 0; i < count; i++)
        near_start(&near_to[i], ids[i]);
    const uint32_t songs = library_count();
    for (uint32_t id = 0; id < songs; id++) {
        struct eapp_media_track *track = eapp_media_track_open(id);
        if (track) {
            char genre[TEXT_BYTES];
            const uint32_t decade = eapp_media_track_year(track) / 10;
            read_text(track, ARCADE_TRACK_GENRE, genre, sizeof genre);
            eapp_media_track_close(track);
            for (int32_t i = 0; i < count; i++)
                near_add(&near_to[i], (int32_t)id, genre, decade, most);
        }
        walk_step();
    }
    for (int32_t i = 0; i < count; i++)
        found += near_give(&near_to[i], most, out + i * most);
    return found;
}

static int on_sound(void *ctx, int32_t id, int32_t out[ARCADE_SOUND_FIELDS])
{
    (void)ctx;
    (void)id;
    (void)out;
    return 0;
}

static int32_t on_walked(void *ctx)
{
    (void)ctx;
    return walked;
}

/* ---- the queue -------------------------------------------------------------- */

static int32_t on_queued(void *ctx, int32_t *at)
{
    (void)ctx;
    const int32_t count = (int32_t)eapp_music_track_count();
    *at = count > 0 ? (int32_t)eapp_music_track_index() : -1;
    return count;
}

static int32_t on_queue_at(void *ctx, int32_t index)
{
    (void)ctx;
    if (index < 0 || (uint32_t)index >= eapp_music_track_count())
        return -1;
    return owned ? wanted : id_in_list((uint32_t)index);
}

/* The host can only add to a list the app built, so the user's stays as it
 * is. */
static int on_enqueue(void *ctx, int32_t id, int next)
{
    (void)ctx;
    (void)id;
    (void)next;
    return 0;
}

const struct arcade_tracks cart_tracks = {
    .current = on_current,
    .position = on_position,
    .text = on_text,
    .seek = on_seek,
    .duck = on_duck,
    .play = on_play,
    .stop = on_stop,
    .started = on_started,
    .count = on_count,
    .pick = on_pick,
    .field = on_field,
    .near = on_near,
    .sound = on_sound,
    .queued = on_queued,
    .queue_at = on_queue_at,
    .enqueue = on_enqueue,
    .colours = music_colours,
    .walked = on_walked,
    .volume = on_volume,
};

/* ---- with the cart ---------------------------------------------------------- */

void music_tick(void)
{
    if (level != level_to)
        fade_level();
    if (!seek_waits || eapp_music_state() != EAPP_MUSIC_PLAYING)
        return;
    /* A track just started is there once its position moves. */
    if (owned && !eapp_music_position())
        return;
    seek_waits = 0;
    eapp_music_seek((uint32_t)seek_ms);
}

void music_hold(int hold)
{
    const enum eapp_music_state state = eapp_music_state();
    if (hold) /* the next tick takes it back down */
        set_level(FULL);
    if (hold && owned && state == EAPP_MUSIC_PLAYING) {
        held = 1;
        eapp_music_play_pause();
    } else if (!hold && held) {
        held = 0;
        if (state == EAPP_MUSIC_PAUSED)
            eapp_music_play_pause();
    }
}

void music_end(void)
{
    set_level(level_to = FULL);
    if (owned) {
        on_stop(NULL);
        eapp_music_clear_list();
    }
    owned = held = seek_waits = 0;
    wanted = -1;
}

uint64_t music_track_id(void)
{
    struct eapp_media_track *track =
        owned ? open_track(wanted) : eapp_music_track_open(eapp_music_track_index());
    const uint64_t id = track ? eapp_media_track_id(track) : 0;
    eapp_media_track_close(track);
    return id;
}

uint32_t music_track_key(void)
{
    return owned ? ~(uint32_t)wanted : eapp_music_track_index();
}

int music_playing(void *ctx)
{
    (void)ctx;
    return eapp_music_state() == EAPP_MUSIC_PLAYING;
}

void music_control(void *ctx, int what)
{
    (void)ctx;
    if (what == 0)
        eapp_music_play_pause();
    else if (what == 1)
        eapp_music_next();
    else
        eapp_music_previous();
}
