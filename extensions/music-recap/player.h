/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include "rv_libc.h"
#include "rv_player.h"

static int matches(const void *record, uint64_t id)
{
    return record &&
           !memcmp((const uint8_t *)record + MediaRecord_dbid, &id, sizeof id);
}

static int current_song(uint64_t id, char *out, unsigned size)
{
    struct rv_media_item item;
    int ok = rv_player_item(-1, &item) == RV_OK &&
             matches(RV_FIELD(&item, MediaItem_record, void *), id);
    if (ok && out) {
        char artist[256], title[256];
        rv_media_item_text(&item, RV_MEDIA_TEXT_ARTIST, artist, sizeof artist);
        rv_media_item_text(&item, RV_MEDIA_TEXT_TITLE, title, sizeof title);
        rv_format(out, size, "Now playing: %s%s%s", artist, *artist ? " - " : "",
                  *title ? title : "Untitled song");
    }
    return ok;
}

/* One song per page. Repeat stays as in Settings. */
static int queue_song(rv_extension_handle self, uint64_t id)
{
    struct rv_media_records library = {.size = sizeof library};
    struct rv_media_selection song;
    if (rv_media_records_get(&library) != RV_OK)
        return 0;
    const void *record = library.first;
    while (record && !matches(record, id))
        record = rv_media_record_next(record);
    return record &&
           rv_media_selection_records(self, &record, 1, library.library_generation,
                                      &song) == RV_OK &&
           rv_player_play(self, &song, NULL) == RV_OK;
}
