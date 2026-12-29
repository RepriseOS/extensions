/* SPDX-License-Identifier: GPL-3.0-only */

/* What Song Covers offers other extensions through rv_extension_service. */

#ifndef SONG_COVERS_SERVICE_H
#define SONG_COVERS_SERVICE_H

#include <stdint.h>

#define SONG_COVERS_ID "song-covers"

struct song_covers_list {
    uint32_t (*count)(void);
    /* Song `row` into `item`, an empty struct rv_media_item. */
    void (*song)(uint32_t row, void *item);
};

struct song_covers_service {
    /* Gives the rows of a list with RV_DETAIL_BELOW_COVER the covers of `list`, which
     * stays valid. `controller` is the list's own, ctx->controller. Call it from the
     * list's count callback: repeated calls are free, and calls while the list is out
     * of view do nothing. UI task. */
    void (*show)(const struct song_covers_list *list, void *controller);
};

#endif
