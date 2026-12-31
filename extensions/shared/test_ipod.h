/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once

/* A small iPod for the tests of Better Reboot: its library, player, mixer and
 * timers, as far as the extension can tell them from Apple's. */

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "osos-2.0.5.h"
#include "rv_api.h"
#include "rv_sites.h"

enum { SONGS = 64 };

/* The library. The computer replaces it: the records move and may change. */
struct song {
    uint8_t record[MediaRecord_dbid + 8];
    uint32_t length;
};
static struct song songs[SONGS];
static uint32_t song_count;
static uint8_t track_data[TrackData_records + 8], browser[8];
static uint8_t browser_owner[MediaBrowser_track_data + 8];
static uint8_t app[App_disk_mode_state + 1];
void *App = app;
uint8_t MeCCAPlayer_state[4];
static int string_caches, library_is_loading;

/* The playing list. */
struct entry {
    uint8_t bytes[MediaEntry_groups + 4];
    struct song *song;
};
static struct entry root, entries[SONGS];
static uint32_t append_fails_at, next_rank = 89907;
static uint8_t list[MediaList_flags + 1];

/* The player. A track's address stands for the track. */
static uint8_t player[MediaPlayer_mutex + 8], tracks[256];
static int locked, video;
static uint32_t repeat;

#define CURRENT RV_FIELD(player, MediaPlayer_current_track, void *)
#define PLACE RV_FIELD(player, MediaPlayer_current_index, int)
#define STATE RV_FIELD(player, MediaPlayer_play_state, uint8_t)
#define DISK_MODE RV_FIELD(app, App_disk_mode_state, uint8_t)
#define VIEW (player + MediaPlayer_playback_view)
#define LIST RV_FIELD(VIEW, MediaListView_list, void *)

enum { STOPPED, PLAYING, PAUSED };

static void set_library(const uint64_t *ids, uint32_t count)
{
    assert(count <= SONGS);
    memset(songs, 0xdd, sizeof songs);
    song_count = count;
    void *next = NULL;
    for (uint32_t i = count; i--;) {
        memcpy(songs[i].record + MediaRecord_dbid, &ids[i], sizeof *ids);
        RV_FIELD(songs[i].record, MediaRecord_next, void *) = next;
        songs[i].length = 200000;
        next = songs[i].record;
    }
    RV_FIELD(track_data, TrackData_records, void *) = next;
    RV_FIELD(track_data, TrackData_record_count, uint32_t) = count;
    RV_FIELD(browser_owner, MediaBrowser_track_data, void *) = track_data;
    RV_FIELD(app, App_browser, void *) = browser;
}

static struct song *song_with(uint64_t id)
{
    for (uint32_t i = 0; i < song_count; i++)
        if (!memcmp(songs[i].record + MediaRecord_dbid, &id, sizeof id))
            return &songs[i];
    return NULL;
}

static uint32_t entry_count(void)
{
    return RV_FIELD(&root, MediaEntry_groups, uint32_t);
}

void *MediaBrowser_GetOwner(void *of)
{
    assert(of == browser);
    return browser_owner;
}

int TrackData_IsValid(const void *data)
{
    return data == track_data && !library_is_loading;
}

void TrackData_AcquireStringCaches(void *data)
{
    assert(data == track_data);
    string_caches++;
}

void TrackData_ReleaseStringCaches(void *data)
{
    assert(data == track_data);
    string_caches--;
}

int Mutex_Lock(void *mutex)
{
    assert(mutex == player + MediaPlayer_mutex);
    locked++;
    return 0;
}

int Mutex_Unlock(void *mutex)
{
    assert(mutex == player + MediaPlayer_mutex);
    locked--;
    return 0;
}

void *MediaPlayer_GetInstance(void)
{
    return player;
}

int MediaListView_IsValid(void *view)
{
    assert(view == VIEW);
    return LIST != NULL;
}

void MediaPlayer_ResetPlaybackList(void *of)
{
    assert(of == player && locked && !CURRENT);
    LIST = NULL;
    PLACE = -1;
    memset(entries, 0xdd, sizeof entries);
    RV_FIELD(player, MediaPlayer_playback_source, void *) = player; /* a new one */
}

void MediaPlayer_InitializePlaybackList(void *of, uint32_t shuffle, uint32_t repeats)
{
    MediaPlayer_ResetPlaybackList(of);
    assert(shuffle <= 2);
    memset(&root, 0, sizeof root);
    memset(list, 0, sizeof list);
    LIST = list;
    RV_FIELD(list, MediaList_track_data, void *) = track_data;
    RV_FIELD(list, MediaList_root, void *) = &root;
    RV_FIELD(list, MediaList_flags, uint8_t) =
        MediaListFlags_Unlisted | (shuffle ? MediaListFlags_Shuffled : 0) |
        (shuffle == 2 ? MediaListFlags_ShuffleAlbums : 0);
    repeat = repeats;
}

struct MediaEntry *MediaList_AddRecordEntry(struct MediaList *to, void *record,
                                            void *cursor)
{
    void **at = cursor;
    uint32_t count = entry_count();
    assert(locked && string_caches && (void *)to == list && at[0] == &root);
    assert(at[1] == (count ? &entries[count - 1] : NULL));
    if (count + 1 == append_fails_at)
        return NULL;
    struct entry *entry = &entries[count];
    memset(entry, 0, sizeof *entry);
    RV_FIELD(entry, MediaEntry_song_shuffle_rank, uint32_t) = next_rank++;
    entry->song = record;
    assert(entry->song >= songs && entry->song < songs + song_count);
    RV_FIELD(&root, MediaEntry_groups, uint32_t) = count + 1;
    return (struct MediaEntry *)entry;
}

void *MediaEntry_GetRecord(struct MediaEntry *entry)
{
    return ((struct entry *)entry)->song->record;
}

/* As the OS does when a list starts to play in Shuffle, and at each new pass
 * over a queue without the flag. */
static void shuffle_songs(void)
{
    for (uint32_t i = 0, count = entry_count(); i < count; i++)
        RV_FIELD(&entries[i], MediaEntry_song_shuffle_rank, uint32_t) =
            (i * 7 + 3) % count + 1;
    list[MediaList_flags] |= MediaListFlags_ShuffleOrderBuilt;
}

/* A shuffled list plays by rank. */
struct MediaEntry *PlaybackList_GetEntryByIndex(void *view, uint32_t index)
{
    uint32_t count = entry_count();
    assert(view == VIEW && locked);
    if (index >= count)
        return NULL;
    if (!(list[MediaList_flags] & MediaListFlags_Shuffled))
        return (struct MediaEntry *)&entries[index];
    for (uint32_t i = 0; i < count; i++) {
        uint32_t before = 0;
        for (uint32_t other = 0; other < count; other++)
            before +=
                RV_FIELD(&entries[other], MediaEntry_song_shuffle_rank, uint32_t) <
                RV_FIELD(&entries[i], MediaEntry_song_shuffle_rank, uint32_t);
        if (before == index)
            return (struct MediaEntry *)&entries[i];
    }
    return NULL;
}

static uint64_t id_at(uint32_t place)
{
    uint64_t id;
    locked++;
    struct MediaEntry *entry = PlaybackList_GetEntryByIndex(VIEW, place);
    locked--;
    memcpy(&id, (uint8_t *)MediaEntry_GetRecord(entry) + MediaRecord_dbid, sizeof id);
    return id;
}

struct MediaItem *MediaItem_InitFromRecord(struct MediaItem *item, void *record,
                                           uint8_t flags)
{
    (void)flags;
    memset(item, 0, MediaItem_bytes);
    RV_FIELD(item, MediaItem_record, void *) = record;
    return item;
}

void MediaItem_Destroy(struct MediaItem *item)
{
    memset(item, 0xdd, MediaItem_bytes);
}

int MediaPlayer_GetCurrentItem(void *of, struct MediaItem *item)
{
    assert(of == player && locked);
    RV_FIELD(item, MediaItem_record, void *) = CURRENT;
    return 1;
}

/* Time, sound and the player's own work. A song that starts is heard a little later.
 * Its position is known shortly before that; until then the player answers with an
 * older one. The output runs all the time, without a sound if need be. */
enum { STEP = 10, BUFFER = 20, OUTPUT_RUNS_ON = 300, POSITION_AHEAD = 150 };

static uint32_t now, began, started_at, sound_after, old_position, position_step;
static uint32_t paused_at, silent_from, loudest, quietest, first_sound, full_since;
static uint32_t largest_jump, last_level;
static int starts, announced, source_set, prepared_dropped, paused_unheard;

int MediaPlayer_IsPlaying(void *of)
{
    assert(of == player);
    return STATE == PLAYING;
}

int MediaPlayer_IsPaused(void *of)
{
    assert(of == player);
    return STATE == PAUSED;
}

uint32_t MediaItem_HasKind8062(struct MediaItem *item)
{
    return RV_FIELD(item, MediaItem_record, void *) && video;
}

/* The mixer, with its ramp as AudioMixer_MixOutputBuffer runs it for each buffer
 * of 1024 frames and as a game's start and end set it. */
static struct {
    uint32_t voices[9], master, level, unused[14], step, left, ms, target, games,
        before;
    volatile uint8_t ramping, starting;
} mixer;

enum { FULL = 0x7fff, GAME_LEVEL = 0x1000, RATE = 44100, FRAMES = 1024 };

static uint32_t game_level = GAME_LEVEL;

void *AudioMixer_Get(void)
{
    return &mixer;
}

static void mix(void)
{
    if (mixer.starting) {
        uint32_t left = RATE * mixer.ms / FRAMES / 1000;
        mixer.left = left ? left : 1;
        mixer.step =
            (uint32_t)(((int)mixer.target - (int)mixer.level) / (int)mixer.left);
        mixer.starting = 0;
        mixer.ramping = 1;
    }
    if (mixer.ramping) {
        mixer.level += mixer.step;
        if (!--mixer.left) {
            mixer.ramping = 0;
            mixer.level = mixer.target;
        }
    }
}

static void game_starts(void)
{
    if (!mixer.games++) {
        if (mixer.level != game_level && !mixer.ramping)
            mixer.before = mixer.level;
        mixer.ms = 500;
        mixer.target = game_level;
        mixer.starting = 1;
    }
}

static void game_ends(void)
{
    if (!--mixer.games) {
        mixer.ms = 500;
        mixer.target = mixer.before;
        mixer.starting = 1;
    }
}

int MediaPlayer_ClearPreparedTrack(void *of)
{
    assert(of == player && locked);
    prepared_dropped = 1;
    return 0;
}

void Audio_SetPlaybackSource(void *source)
{
    assert(source == RV_FIELD(player, MediaPlayer_playback_source, void *) && source);
    source_set = 1;
}

static uint32_t length_at(int place)
{
    if (place < 0)
        return 0;
    return ((struct entry *)PlaybackList_GetEntryByIndex(VIEW, (uint32_t)place))
        ->song->length;
}

/* Tells the menus of the song, which PlayIndex does for a new place only. */
void MediaPlayer_SetCurrentIndex(void *of, int place, int restart)
{
    static int next;
    assert(of == player && locked && !restart);
    assert(place >= 0 && (uint32_t)place < entry_count());
    if (PLACE != place || !CURRENT) {
        CURRENT = &tracks[next++ % 256];
        announced = place;
    }
    PLACE = place;
}

int MediaPlayer_PlayIndex(void *of, int place, uint8_t flag, uint32_t start_ms,
                          uint32_t stop_ms)
{
    assert(of == player && locked && !flag && !stop_ms);
    assert(source_set && prepared_dropped);
    /* The OS measures against the song that is current until now. */
    if (start_ms > length_at(PLACE))
        start_ms = 0;
    MediaPlayer_SetCurrentIndex(of, place, 0);
    STATE = PLAYING;
    started_at = start_ms;
    began = now;
    starts++;
    return 1;
}

static int heard(void)
{
    return STATE == PLAYING && now - began >= sound_after;
}

uint32_t MediaPlayer_GetPosition(void *of)
{
    assert(of == player && locked);
    if (STATE == PAUSED)
        return paused_at;
    if (heard())
        return started_at + (now - began - sound_after) / position_step * position_step;
    return now - began + POSITION_AHEAD >= sound_after ? started_at : old_position;
}

/* The audio task ends the output a little later. */
void MediaPlayer_Pause(void *of)
{
    assert(of == player && locked);
    if (STATE != PLAYING)
        return;
    paused_unheard = !heard();
    silent_from = heard() ? now + OUTPUT_RUNS_ON : now;
    paused_at = MediaPlayer_GetPosition(of);
    STATE = PAUSED;
}

/* The core's timers, on the UI task. */
static struct rv_timer {
    uint32_t period, due;
    int repeat, live;
    void (*callback)(void *);
    void *arg;
} timers[4];

static int timers_fail_from = -1, timers_started;

struct rv_timer *(rv_timer_start)(rv_extension_handle handle, uint32_t ms, int repeat,
                                  void (*callback)(void *), void *arg)
{
    (void)handle;
    if (timers_started++ == timers_fail_from)
        return NULL;
    for (struct rv_timer *timer = timers; timer < timers + 4; timer++)
        if (!timer->live) {
            *timer = (struct rv_timer){ms, now + ms, repeat, 1, callback, arg};
            return timer;
        }
    abort();
}

void(rv_timer_stop)(rv_extension_handle handle, struct rv_timer *timer)
{
    (void)handle;
    assert(timer->live);
    timer->live = 0;
}

static int timers_running(void)
{
    int count = 0;
    for (int i = 0; i < 4; i++)
        count += timers[i].live;
    return count;
}

static void hear_buffer(void)
{
    uint32_t level = mixer.level;
    if (!first_sound) {
        first_sound = now;
        last_level = level;
    }
    uint32_t jump = level > last_level ? level - last_level : last_level - level;
    largest_jump = jump > largest_jump ? jump : largest_jump;
    loudest = level > loudest ? level : loudest;
    quietest = level < quietest ? level : quietest;
    if (level < FULL)
        full_since = 0;
    else if (!full_since)
        full_since = now;
    last_level = level;
}

/* Hears from here on only. */
static void listen(void)
{
    first_sound = full_since = largest_jump = loudest = 0;
    quietest = -1u;
}

/* The sound goes on while the UI task is busy, but its timers wait. */
static void step(void)
{
    now += STEP;
    if (!(now % BUFFER) && (STATE == PLAYING || now < silent_from)) {
        mix();
        if (heard() || STATE == PAUSED)
            hear_buffer();
    }
}

static void run(uint32_t ms)
{
    for (uint32_t end = now + ms; (int32_t)(end - now) > 0;) {
        step();
        for (struct rv_timer *timer = timers; timer < timers + 4; timer++) {
            if (!timer->live || (int32_t)(now - timer->due) < 0)
                continue;
            timer->due = now + timer->period;
            timer->live = timer->repeat;
            timer->callback(timer->arg);
            assert(!locked);
        }
    }
}

/* The hooks. */
static const struct rv_descriptor *extension;
static const char apple[] = "what the OS does itself";
__attribute__((unused)) static const char property[] = "and for a property";
static uint32_t passed_on, passed[2];

uint32_t(rv_hook_next)(const void *next, uint32_t a, uint32_t b, uint32_t c, uint32_t d,
                       uint32_t e, uint32_t f)
{
    if (next == property) /* Settings answers for the menus, with four words */
        return 0x4321;
    assert(next == apple && !c && !d && !e && !f);
    passed[0] = a;
    passed[1] = b;
    passed_on++;
    return 0x1234;
}

static void *find_handler(uint32_t site)
{
    for (uint32_t i = 0; extension && i < extension->hook_count; i++)
        if (extension->hooks[i].site == site) {
            assert(extension->hooks[i].mode == RV_HOOK_MODE_FILTER);
            return extension->hooks[i].handler;
        }
    return NULL;
}

static void *handler_at(uint32_t site)
{
    void *handler = find_handler(site);
    assert(handler);
    return handler;
}

/* MediaPlayer_Stop. */
static void stop_music(void)
{
    if (STATE == STOPPED)
        return;
    uint32_t (*handler)(void *, uint32_t, const void *) =
        (uint32_t(*)(void *, uint32_t, const void *))find_handler(
            RV_SITE_MediaPlayer_ReleaseFinish_call);
    locked++;
    if (handler) {
        uint32_t position = MediaPlayer_GetPosition(player), before = passed_on;
        assert(handler(CURRENT, position, apple) == 0x1234 && passed_on == before + 1);
        assert(passed[0] == (uint32_t)(uintptr_t)CURRENT && passed[1] == position);
    }
    CURRENT = NULL;
    STATE = STOPPED;
    MediaPlayer_ResetPlaybackList(player);
    source_set = prepared_dropped = 0;
    locked--;
}

/* A computer gets the disk. The music stops as soon as it asks, seconds before
 * the mixer goes out of service. */
static void give_disk(void)
{
    DISK_MODE = DiskModeState_Requested;
    stop_music();
    DISK_MODE = DiskModeState_Waiting;
    run(3000);
    DISK_MODE = DiskModeState_Entering;
    MeCCAPlayer_state[2] = 1;
    stop_music();
    DISK_MODE = DiskModeState_Active;
}

static void take_disk_back(void)
{
    DISK_MODE = DiskModeState_Reloading;
    run(1000);
    MeCCAPlayer_state[2] = 0;
    run(1000);
    DISK_MODE = DiskModeState_Idle;
}

/* The iPod sleeps for ten minutes. Its timers stand still. */
static void sleep_at(uint32_t site, uint32_t mode)
{
    uint32_t (*handler)(uint32_t, const void *) =
        (uint32_t(*)(uint32_t, const void *))handler_at(site);
    uint32_t before = passed_on;
    locked++;
    MediaPlayer_Pause(player);
    locked--;
    assert(handler(mode, apple) == 0x1234 && passed_on == before + 1);
    assert(passed[0] == mode);
    now += 600000;
}

/* The core's heap. */
static uint32_t blocks, allocations, allocation_fails_at;
__attribute__((unused)) static void *big_block; /* the last one for a picture */
static int big_blocks_fail;

void *(rv_alloc)(rv_extension_handle handle, uint32_t bytes)
{
    (void)handle;

    enum { BIG = 64 * 1024 };

    if (++allocations == allocation_fails_at || (bytes > BIG && big_blocks_fail))
        return NULL;
    void *block = malloc(bytes);
    if (bytes > BIG)
        big_block = block;
    memset(block, 0xa5, bytes);
    blocks++;
    return block;
}

void(rv_free)(rv_extension_handle handle, void *block)
{
    (void)handle;
    blocks -= block != NULL;
    free(block);
}

/* Two IDs differ in one half only, as an iPod's can. */
#define ID(n) (0xa1b2c3d400000000 + (uint64_t)((n) / 2) * 0x100000001 + (n) % 2)
#define COUNT(array) (sizeof(array) / sizeof *(array))

static void library(const char *letters)
{
    uint64_t ids[SONGS];
    uint32_t count = (uint32_t)strlen(letters);
    for (uint32_t i = 0; i < count; i++)
        ids[i] = letters[i] == '0' ? 0 : ID(letters[i]);
    set_library(ids, count);
}

/* The songs of `letters` as the playing queue, with the one at `place` current. */
static void queue(const char *letters, uint32_t shuffle, int place)
{
    void *cursor[2] = {&root, NULL};
    CURRENT = NULL;
    locked++;
    string_caches++;
    MediaPlayer_InitializePlaybackList(player, shuffle, 3);
    for (; *letters; letters++)
        cursor[1] = MediaList_AddRecordEntry(
            (struct MediaList *)list,
            song_with(*letters == '0' ? 0 : ID(*letters))->record, cursor);
    string_caches--;
    locked--;
    if (shuffle)
        shuffle_songs();
    PLACE = place;
    STATE = PLAYING;
    CURRENT = tracks;
}

/* The songs of the queue as letters, in playing order. */
static const char *playing_order(void)
{
    static char letters[SONGS + 1];
    uint32_t i = 0;
    for (; i < entry_count(); i++)
        for (letters[i] = 'a'; ID(letters[i]) != id_at(i); letters[i]++)
            assert(letters[i] < 'z');
    letters[i] = 0;
    return letters;
}
