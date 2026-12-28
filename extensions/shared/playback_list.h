/* SPDX-License-Identifier: GPL-3.0-only */

/* Apple's playback list, accessed on the UI task with the player locked.
 * Insertion adapted from the core's payload/play_next.c and
 * payload/queue_selection.c (34fad44, 11e5ba7, c997a51) by lgreitis and
 * brilliant-alien. */

#ifndef EXTENSIONS_PLAYBACK_LIST_H
#define EXTENSIONS_PLAYBACK_LIST_H

#include "rv_media.h"
#include <stddef.h>

static inline void *view_of(void *player)
{
    return (uint8_t *)player + MediaPlayer_playback_view;
}

static inline struct MediaList *list_of(void *player)
{
    return RV_FIELD(view_of(player), MediaListView_list, struct MediaList *);
}

static inline struct MediaEntry *root_of(struct MediaList *list)
{
    return RV_FIELD(list, MediaList_root, struct MediaEntry *);
}

/* The core keeps a list's track count as a word at MediaEntry_groups, so a
 * library may pass 65,535 tracks. */
static inline uint32_t tracks_of(struct MediaList *list)
{
    return RV_FIELD(root_of(list), MediaEntry_groups, uint32_t);
}

static inline uint32_t count_of(void *player)
{
    return tracks_of(list_of(player));
}

static inline int32_t *current_index(void *player)
{
    return &RV_FIELD(player, MediaPlayer_current_index, int32_t);
}

static inline int shuffled(struct MediaList *list)
{
    return RV_FIELD(list, MediaList_flags, uint8_t) & MediaListFlags_Shuffled;
}

static inline int reversed(struct MediaList *list)
{
    return (RV_FIELD(list, MediaList_order_flags, uint8_t) &
            MediaListOrderFlags_Reversed) != 0;
}

/* The current song when the list is a flat song list the queue can change. */
static inline struct MediaEntry *current_entry(void *player)
{
    void *view = view_of(player);
    if (!RV_FIELD(player, MediaPlayer_current_track, void *) ||
        !MediaListView_IsValid(view))
        return NULL;
    struct MediaList *list = list_of(player);
    uint32_t count = count_of(player);
    if (!(RV_FIELD(list, MediaList_flags, uint8_t) & MediaListFlags_Unlisted))
        return NULL;
    if (*current_index(player) < 0 || (uint32_t)*current_index(player) >= count)
        return NULL;
    struct MediaEntry *current =
        PlaybackList_GetEntryByIndex(view, *current_index(player));
    if (!current ||
        RV_FIELD(current, MediaEntry_parent, struct MediaEntry *) != root_of(list) ||
        (RV_FIELD(current, MediaEntry_flags, uint32_t) & MediaEntryFlags_Group))
        return NULL;
    if (shuffled(list)) {
        void *order = RV_FIELD(list, MediaList_shuffle_index, void *);
        if (!order || RV_FIELD(order, MediaOrder_count, uint32_t) != count)
            return NULL;
    }
    return current;
}

static inline uint32_t first_pending(void *player)
{
    return RV_FIELD(player, MediaPlayer_current_track, void *)
               ? (uint32_t)*current_index(player) + 1
               : 0;
}

/* Artwork is indexed by list position: stopped before a change, rebuilt after. */
static inline void stop_artwork(void *player)
{
    ArtworkSession_Stop((uint8_t *)player + MediaPlayer_artwork_session);
}

/* The player and the audio task load the next track ahead of time, the audio
 * task by its list index. Setting the source makes it look the track up again. */
static inline void drop_loaded_next(void *player)
{
    MediaPlayer_ClearPreparedTrack(player);
    Audio_SetPlaybackSource(RV_FIELD(player, MediaPlayer_playback_source, void *));
}

static inline void changed(void *player)
{
    if (RV_FIELD(player, MediaPlayer_current_track, void *))
        MediaPlayer_RebuildArtwork(player);
    drop_loaded_next(player);
}

/* A new entry from a library record at a playback index. */
static inline struct MediaEntry *insert_record_at(void *player, void *record,
                                                  uint32_t position)
{
    struct MediaList *list = list_of(player);
    uint32_t count = count_of(player);
    if (position > count)
        return NULL;

    int reverse = reversed(list);
    uint32_t rank = reverse ? count - position : position;
    struct MediaEntry *after =
        reverse && !position
            ? RV_FIELD(root_of(list), MediaEntry_group_last, struct MediaEntry *)
            : NULL;
    if (position) {
        after = PlaybackList_GetEntryByIndex(view_of(player), position - 1);
        if (!after)
            return NULL;
        if (reverse)
            after = RV_FIELD(after, MediaEntry_previous, struct MediaEntry *);
    }
    struct MediaEntry *cursor[] = {root_of(list), after};

    void *track_data = RV_FIELD(list, MediaList_track_data, void *);
    TrackData_AcquireStringCaches(track_data);
    int shuffle = shuffled(list);
    if (shuffle && count) {
        /* The shuffle order sorts by rank; leave a gap at `rank`. */
        void *order = RV_FIELD(list, MediaList_shuffle_index, void *);
        if (!order || RV_FIELD(order, MediaOrder_count, uint32_t) != count) {
            TrackData_ReleaseStringCaches(track_data);
            return NULL;
        }
        struct MediaEntry **entries =
            (struct MediaEntry **)((uint8_t *)order + MediaOrder_entries);
        for (uint32_t i = 0; i < count; i++)
            RV_FIELD(entries[i], MediaEntry_song_shuffle_rank, uint32_t) =
                i + (i >= rank);
    }
    struct MediaEntry *inserted = MediaList_AddRecordEntry(list, record, cursor);
    if (inserted && shuffle) {
        RV_FIELD(inserted, MediaEntry_song_shuffle_rank, uint32_t) = rank;
        /* Insert notifications may rebuild the order before the rank is set. */
        MediaList_InvalidateOrderCache(list, MediaOrderMode_Shuffle);
    }
    TrackData_ReleaseStringCaches(track_data);
    return inserted;
}

#endif
