/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include "rv_libc.h"
#include "rv_media.h"

static int matches(void *record, uint64_t id)
{
    return record && !memcmp((uint8_t *)record + MediaRecord_dbid, &id, sizeof id);
}

static int current_song(void *player, uint64_t id, char *out, unsigned size)
{
    uint32_t storage[MediaItem_bytes / 4];
    struct MediaItem *item = rv_media_item(storage);
    rv_player_current(player, item);
    int ok =
        rv_item_valid(item) && matches(RV_FIELD(item, MediaItem_record, void *), id);
    if (ok && out) {
        uint32_t artist[NativeString_bytes / 4], title[NativeString_bytes / 4];
        const char *who =
            rv_item_text(item, MediaItem_artist_method, (struct NativeString *)artist);
        const char *what =
            rv_item_text(item, MediaItem_title_method, (struct NativeString *)title);
        rv_format(out, size, "Now playing: %s%s%s", who && *who ? who : "",
                  who && *who ? " - " : "", what && *what ? what : "Untitled song");
        NativeString_Destroy((struct NativeString *)title);
        NativeString_Destroy((struct NativeString *)artist);
    }
    MediaItem_Destroy(item);
    return ok;
}

static int queue_song(void *player, uint64_t id)
{
    /* One track per page. Repeat mode 3 keeps the user’s native preference. */
    MediaPlayer_InitializePlaybackList(player, 0, 3);
    void *view = (uint8_t *)player + MediaPlayer_playback_view;
    if (!MediaListView_IsValid(view))
        return 0;
    struct MediaList *list = RV_FIELD(view, MediaListView_list, struct MediaList *);
    void *td = RV_FIELD(list, MediaList_track_data, void *);
    if (!td || !TrackData_IsValid(td))
        return 0;
    unsigned n = RV_FIELD(td, TrackData_record_count, uint32_t);
    void *record = RV_FIELD(td, TrackData_records, void *);
    for (; n && record; --n, record = RV_FIELD(record, MediaRecord_next, void *)) {
        if (!matches(record, id))
            continue;
        struct MediaEntry *cursor[] = {
            RV_FIELD(list, MediaList_root, struct MediaEntry *), NULL};
        TrackData_AcquireStringCaches(td);
        struct MediaEntry *entry = MediaList_AddRecordEntry(list, record, cursor);
        TrackData_ReleaseStringCaches(td);
        if (!entry)
            return 0;
        MediaPlayer_ClearPreparedTrack(player);
        Audio_SetPlaybackSource(RV_FIELD(player, MediaPlayer_playback_source, void *));
        MediaPlayer_PlayIndex(player, 0, 0, 0, 0);
        return 1;
    }
    return 0;
}
