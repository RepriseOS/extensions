/* SPDX-License-Identifier: GPL-3.0-only */
#include "queue.h"
#include "rv_libc.h"
#include "rv_media.h"

static uint64_t id_of(const void *record)
{
    return (uint64_t)RV_FIELD(record, MediaRecord_dbid + 4, uint32_t) << 32 |
           RV_FIELD(record, MediaRecord_dbid, uint32_t);
}

/* NULL without a playing queue. */
static struct MediaList *playing_list(void *player)
{
    void *view = (uint8_t *)player + MediaPlayer_playback_view;
    return MediaListView_IsValid(view)
               ? RV_FIELD(view, MediaListView_list, struct MediaList *)
               : NULL;
}

static int video_plays(void *player)
{
    uint32_t storage[MediaItem_bytes / 4] = {0};
    struct MediaItem *item = rv_media_item(storage);
    rv_player_current(player, item);
    int video = MediaItem_HasKind8062(item) != 0;
    MediaItem_Destroy(item);
    return video;
}

static uint8_t shuffle_of(const struct MediaList *list)
{
    uint8_t flags = RV_FIELD(list, MediaList_flags, uint8_t);
    if (!(flags & MediaListFlags_Shuffled))
        return 0;
    return flags & MediaListFlags_ShuffleAlbums ? 2 : 1;
}

struct queue *queue_save(void *player, uint32_t position)
{
    struct MediaList *list = playing_list(player);
    if (!list || video_plays(player))
        return NULL;
    const void *root = RV_FIELD(list, MediaList_root, const void *);
    uint32_t count = RV_FIELD(root, MediaEntry_groups, uint32_t);
    uint32_t place = RV_FIELD(player, MediaPlayer_current_index, uint32_t);
    if (place >= count)
        return NULL;
    struct queue *saved = rv_alloc(self, sizeof *saved + count * sizeof *saved->ids);
    if (!saved)
        return NULL;
    saved->count = count;
    saved->place = place;
    saved->position = position;
    saved->playing = MediaPlayer_IsPlaying(player) != 0;
    saved->shuffle = shuffle_of(list);
    for (uint32_t i = 0; i < count; i++) {
        struct MediaEntry *entry = PlaybackList_GetEntryByIndex(
            (uint8_t *)player + MediaPlayer_playback_view, i);
        saved->ids[i] = entry ? id_of(MediaEntry_GetRecord(entry)) : 0;
    }
    return saved;
}

static uint32_t hash(uint64_t id)
{
    uint32_t mixed = ((uint32_t)id ^ (uint32_t)(id >> 32)) * 0x9e3779b1u;
    return mixed ^ mixed >> 16;
}

/* Writes the record of every saved song to `records`, NULL for one that is gone,
 * in a single walk over the library. Returns 0 without the memory for that. */
static int find(const struct queue *saved, const void *track_data, void **records)
{
    /* Each used slot holds a place in the queue plus 1. */
    uint32_t slots = 2;
    while (slots < 2 * saved->count)
        slots *= 2;
    uint32_t *table = rv_alloc(self, slots * sizeof *table);
    if (!table)
        return 0;
    memset(table, 0, slots * sizeof *table);
    memset(records, 0, saved->count * sizeof *records);
    for (uint32_t i = 0; i < saved->count; i++) {
        uint32_t slot = hash(saved->ids[i]) % slots;
        while (table[slot])
            slot = (slot + 1) % slots;
        table[slot] = i + 1;
    }
    void *record = RV_FIELD(track_data, TrackData_records, void *);
    for (; record; record = RV_FIELD(record, MediaRecord_next, void *)) {
        uint64_t id = id_of(record);
        for (uint32_t slot = hash(id) % slots; id && table[slot];
             slot = (slot + 1) % slots)
            if (saved->ids[table[slot] - 1] == id)
                records[table[slot] - 1] = record;
    }
    rv_free(self, table);
    return 1;
}

/* Returns the number of songs before the current one, -1 when one does not fit.
 * Every entry gets a higher shuffle rank than the last, so a shuffled queue keeps
 * this order as well. */
static int append(struct MediaList *list, const struct queue *saved, void **records)
{
    struct MediaEntry *cursor[] = {RV_FIELD(list, MediaList_root, struct MediaEntry *),
                                   NULL};
    int count = 0, place = 0;
    for (uint32_t i = 0; i < saved->count; i++) {
        if (i == saved->place)
            place = count;
        if (!records[i])
            continue;
        cursor[1] = MediaList_AddRecordEntry(list, records[i], cursor);
        if (!cursor[1])
            return -1;
        count++;
    }
    return place;
}

static int build(void *player, const struct queue *saved, void *track_data,
                 void **records)
{
    /* Repeat mode 3 keeps the user's own. */
    MediaPlayer_InitializePlaybackList(player, saved->shuffle, 3);
    struct MediaList *list = playing_list(player);
    if (!list)
        return -1;
    TrackData_AcquireStringCaches(track_data);
    int place = append(list, saved, records);
    TrackData_ReleaseStringCaches(track_data);
    if (place < 0)
        MediaPlayer_ResetPlaybackList(player);
    else if (saved->shuffle) /* or the OS would shuffle it again */
        RV_FIELD(list, MediaList_flags, uint8_t) |= MediaListFlags_ShuffleOrderBuilt;
    return place;
}

int queue_load(void *player, const struct queue *saved)
{
    int place = -1;
    void *track_data = queue_library();
    void **records = track_data ? rv_alloc(self, saved->count * sizeof *records) : NULL;
    if (records && find(saved, track_data, records) && records[saved->place])
        place = build(player, saved, track_data, records);
    rv_free(self, records);
    return place;
}
