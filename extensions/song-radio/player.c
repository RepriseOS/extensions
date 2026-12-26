/* SPDX-License-Identifier: GPL-3.0-only */
#include "player.h"
#include "radio.h"
#include "../shared/playback_list.h"
#include "rv_libc.h"

static int is_music(const void *record)
{
    return record &&
           RV_FIELD(record, MediaRecord_media_kind, uint32_t) == MediaKind_Music;
}

static void *radio_seed(void *player, const void *item, struct MediaEntry *current)
{
    if (!current || !rv_item_valid(item) || MediaPlayer_IsStopped(player))
        return NULL;
    void *record = RV_FIELD(current, MediaEntry_song_record, void *);
    if (!is_music(record) || record != RV_FIELD(item, MediaItem_record, void *))
        return NULL;
    return record;
}

int song_radio_can_start(const void *item)
{
    void *player = rv_player_lock();
    int available = radio_seed(player, item, current_entry(player)) != NULL;
    rv_player_unlock(player);
    return available;
}

static struct radio_track radio_track(const void *record)
{
    return (struct radio_track){
        RV_FIELD(record, MediaRecord_artist, uint32_t),
        RV_FIELD(record, MediaRecord_album, uint32_t),
        RV_FIELD(record, MediaRecord_genre, uint32_t),
        RV_FIELD(record, MediaRecord_year, uint16_t),
    };
}

static void build_mix(struct radio_mix *mix, void *track_data, const void *seed)
{
    uint32_t count = RV_FIELD(track_data, TrackData_record_count, uint32_t);
    void *record = RV_FIELD(track_data, TrackData_records, void *);
    for (; count && record; --count, record = RV_FIELD(record, MediaRecord_next, void *))
        if (record != seed && is_music(record))
            radio_offer(mix, radio_track(record),
                        RV_FIELD(record, MediaRecord_track_id, uint32_t), record);
    radio_order(mix);
}

/* Remember the first pending copy of each pick, in playback order. */
static int find_pending_matches(void *player, uint32_t position,
                                const struct radio_mix *mix, struct MediaEntry **matches)
{
    uint32_t count = count_of(player);
    unsigned remaining = mix->count;
    for (; position < count && remaining; ++position) {
        struct MediaEntry *entry = PlaybackList_GetEntryByIndex(view_of(player), position);
        if (!entry)
            return 0;
        const void *record = RV_FIELD(entry, MediaEntry_song_record, void *);
        for (unsigned i = 0; i < mix->count; ++i) {
            if (!matches[i] && mix->picks[i].record == record) {
                matches[i] = entry;
                --remaining;
                break;
            }
        }
    }
    return 1;
}

static void remove_entries(struct MediaList *list, struct MediaEntry **entries,
                           unsigned count)
{
    int removed = 0;
    for (unsigned i = 0; i < count; ++i) {
        if (entries[i]) {
            MediaEntry_Remove(entries[i]);
            removed = 1;
        }
    }
    if (removed)
        MediaList_NotifyChanged(list);
}

static int insert_mix(void *player, const struct radio_mix *mix)
{
    struct MediaList *list = list_of(player);
    uint32_t position = first_pending(player);
    struct MediaEntry *matches[RADIO_TRACKS] = {0};
    if (!find_pending_matches(player, position, mix, matches))
        return 0;

    struct MediaEntry *added[RADIO_TRACKS];
    stop_artwork(player);
    for (unsigned i = 0; i < mix->count; ++i) {
        added[i] = insert_source_at(player, NULL, mix->picks[i].record, position + i);
        if (!added[i]) {
            remove_entries(list, added, i);
            changed(player);
            return 0;
        }
    }
    /* Move the matches by removing their old entries only after every insert succeeds. */
    remove_entries(list, matches, mix->count);
    changed(player);
    return 1;
}

enum song_radio_result song_radio_start(const void *item)
{
    enum song_radio_result result = SONG_RADIO_UNAVAILABLE;
    void *player = rv_player_lock();
    struct MediaEntry *current = current_entry(player);
    void *seed = radio_seed(player, item, current);
    if (seed) {
        void *track_data = RV_FIELD(list_of(player), MediaList_track_data, void *);
        if (track_data && TrackData_IsValid(track_data)) {
            struct radio_mix mix = {.seed = radio_track(seed),
                                    .salt = Clock_GetMicroseconds()};
            build_mix(&mix, track_data, seed);
            if (!mix.count)
                result = SONG_RADIO_EMPTY;
            else if (insert_mix(player, &mix))
                result = SONG_RADIO_STARTED;
        }
    }
    rv_player_unlock(player);
    return result;
}
