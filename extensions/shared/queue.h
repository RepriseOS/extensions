/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include <stdint.h>
#include "osos-2.0.5.h"
#include "rv_api.h"

extern rv_extension_handle self;

/* A playing queue that outlives the library: the permanent IDs of its songs,
 * in the order they play. */
struct queue {
    uint32_t count;
    uint32_t place;    /* of the current song */
    uint32_t position; /* in the current song, in ms */
    uint8_t playing;   /* 0 for paused */
    uint8_t shuffle;   /* as MediaPlayer_InitializePlaybackList takes it */
    uint64_t ids[];
};

/* The library the menus show; NULL while there is none. */
static inline void *queue_library(void)
{
    void *browser = RV_FIELD(App, App_browser, void *);
    void *owner = browser ? MediaBrowser_GetOwner(browser) : NULL;
    void *track_data = owner ? RV_FIELD(owner, MediaBrowser_track_data, void *) : NULL;
    return track_data && TrackData_IsValid(track_data) ? track_data : NULL;
}

/* Both want the player locked. */

/* The queue as it is now; rv_free it. NULL when there is none, when a video plays
 * and when memory is short. */
struct queue *queue_save(void *player, uint32_t position);

/* Makes `saved` the playing queue again, less the songs that are gone, and
 * returns the place of its current song. -1 leaves the player without a queue:
 * the current song is gone, or memory is short. */
int queue_load(void *player, const struct queue *saved);
