/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include "rv_libc.h"
#include "rv_player.h"

static int matches(const void *record, uint64_t id)
{
    return record && !memcmp((const uint8_t *)record + MediaRecord_dbid, &id, sizeof id);
}

static int current_song(uint64_t id, char *out, unsigned size)
{
    uint32_t storage[MediaItem_bytes / 4];
    struct MediaItem *item = rv_media_item(storage);
    int ok = rv_player_item(-1, item) == RV_OK &&
             matches(RV_FIELD(item, MediaItem_record, void *), id);
    if (ok && out) {
        uint32_t artist[NativeString_bytes / 4], title[NativeString_bytes / 4];
        const char *who =
            rv_media_item_text(item, MediaItem_artist_method, (struct NativeString *)artist);
        const char *what =
            rv_media_item_text(item, MediaItem_title_method, (struct NativeString *)title);
        rv_format(out, size, "Now playing: %s%s%s", who && *who ? who : "",
                  who && *who ? " - " : "", what && *what ? what : "Untitled song");
        NativeString_Destroy((struct NativeString *)title);
        NativeString_Destroy((struct NativeString *)artist);
    }
    MediaItem_Destroy(item);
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
