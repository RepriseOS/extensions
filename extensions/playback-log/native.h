/* SPDX-License-Identifier: GPL-3.0-only */
/* OSOS 2.0.5 player and file bindings used by the RepriseOS playback logger. */
#pragma once
#include <stdint.h>
#include <stddef.h>
#include "osos-2.0.5.h"

struct osos_media_list;

struct osos_media_entry {
    struct osos_media_list *list;
    struct osos_media_entry *parent, *next, *previous;
    uint32_t id, reserved[2];
    uint8_t flags[4];

    union {
        struct {
            struct osos_media_record *record;
            uint32_t shuffle_rank;
            struct osos_media_entry *next_record_entry;
        } song;

        struct {
            struct osos_media_entry *first, *last;
            uint32_t name;
        } group;
    };

    /* The core widens the track count to this word and keeps the container
     * count in the upper half of `flags`. */
    uint32_t tracks;
};

struct osos_media_record {
    uint8_t reserved[MediaRecord_entries];
    struct osos_media_entry *entries;
};

struct osos_media_item {
    uintptr_t *vtable;
    struct osos_media_entry *entry;
    struct osos_media_record *record;
    uint32_t reserved[3];
};

struct osos_playback_list {
    uintptr_t *vtable;
    struct osos_media_list *list;
    uint32_t reserved[3];
};

struct osos_player {
    uintptr_t *vtable;
    uint8_t reserved[MediaPlayer_current_track - sizeof(uintptr_t *)];
    void *current, *prepared;
    int current_index;
    struct osos_playback_list playback;
    uint8_t padding[MediaPlayer_playback_source - MediaPlayer_playback_view -
                    sizeof(struct osos_playback_list)];
    void *playback_source;
};

#if UINTPTR_MAX == UINT32_MAX
_Static_assert(offsetof(struct osos_player, current) == MediaPlayer_current_track, "current");
_Static_assert(offsetof(struct osos_player, prepared) == MediaPlayer_prepared_track, "prepared");
_Static_assert(offsetof(struct osos_player, current_index) == MediaPlayer_current_index, "index");
_Static_assert(offsetof(struct osos_player, playback) == MediaPlayer_playback_view, "view");
_Static_assert(sizeof(struct osos_playback_list) ==
                   MediaPlayer_source_view - MediaPlayer_playback_view, "view size");
_Static_assert(offsetof(struct osos_media_entry, list) == MediaEntry_list,
               "entry list");
_Static_assert(offsetof(struct osos_media_entry, parent) == MediaEntry_parent,
               "entry parent");
_Static_assert(offsetof(struct osos_media_entry, next) == MediaEntry_next,
               "entry next");
_Static_assert(offsetof(struct osos_media_entry, previous) == MediaEntry_previous,
               "entry previous");
_Static_assert(offsetof(struct osos_media_entry, id) == MediaEntry_id, "entry id");
_Static_assert(offsetof(struct osos_media_entry, flags) == MediaEntry_flags,
               "entry flags");
_Static_assert(offsetof(struct osos_media_entry, song.record) == MediaEntry_song_record,
               "song record");
_Static_assert(offsetof(struct osos_media_entry, song.shuffle_rank) ==
                   MediaEntry_song_shuffle_rank,
               "song shuffle rank");
_Static_assert(offsetof(struct osos_media_entry, song.next_record_entry) ==
                   MediaEntry_song_next_record_entry,
               "song next record entry");
_Static_assert(offsetof(struct osos_media_entry, group.first) == MediaEntry_group_first,
               "group first");
_Static_assert(offsetof(struct osos_media_entry, group.last) == MediaEntry_group_last,
               "group last");
_Static_assert(sizeof(struct osos_media_entry) == MediaEntry_size, "media entry");
_Static_assert(offsetof(struct osos_media_record, entries) == MediaRecord_entries,
               "record entries");
_Static_assert(offsetof(struct osos_media_item, entry) == MediaItem_entry,
               "item entry");
_Static_assert(offsetof(struct osos_media_item, record) == MediaItem_record,
               "item record");
_Static_assert(sizeof(struct osos_media_item) == MediaItem_bytes, "media item");
#endif

struct osos_native_string {
    uintptr_t *vtable;
    char *data;
};

struct osos_path {
    uint16_t volume;
    char text[258];
};

enum osos_media_text {
    OSOS_MEDIA_TITLE = MediaItem_title_method,
    OSOS_MEDIA_ALBUM = MediaItem_album_method,
    OSOS_MEDIA_ARTIST = MediaItem_artist_method,
    OSOS_MEDIA_GENRE = MediaItem_genre_method,
    OSOS_MEDIA_COMPOSER = MediaItem_composer_method,
};

static inline uintptr_t osos_method(void *object, unsigned int offset)
{
    return (*(uintptr_t **)object)[offset / 4];
}

static inline struct osos_player *osos_player_get(void)
{
    return MediaPlayer_GetInstance();
}

static inline int osos_media_item_valid(struct osos_media_item *item)
{
    return MediaItem_IsValid((struct MediaItem *)item);
}

static inline struct osos_media_entry *osos_list_root(struct osos_media_list *list)
{
    return *(struct osos_media_entry **)((uint8_t *)list + MediaList_root);
}

static inline int osos_playback_list_valid(struct osos_playback_list *list)
{
    return MediaListView_IsValid(list);
}

static inline void osos_native_string_init(struct osos_native_string *string)
{
    NativeString_InitEmpty((struct NativeString *)string);
}

static inline void osos_native_string_destroy(struct osos_native_string *string)
{
    NativeString_Destroy((struct NativeString *)string);
}

static inline const char *osos_native_string_data(struct osos_native_string *string)
{
    return NativeString_GetUtf8((struct NativeString *)string);
}

static inline void osos_native_string_assign_utf16(struct osos_native_string *string,
                                                   const uint16_t *text, int32_t units)
{
    NativeString_AssignUtf16((struct NativeString *)string, text, units);
}

static inline void osos_media_item_text(struct osos_media_item *item,
                                        enum osos_media_text field,
                                        struct osos_native_string *text)
{
    typedef void (*fn)(struct osos_media_item *, struct osos_native_string *);
    ((fn)osos_method(item, field))(item, text);
}

static inline int osos_file_open(const struct osos_path *path, uint32_t mode,
                                 void **handle)
{
    return File_OpenLegacyPath((void *)path, FileFork_Data, mode, handle);
}

static inline int osos_file_read(void *handle, void *data, uint32_t bytes,
                                 uint32_t *read)
{
    return File_ReadLegacyHandle(handle, data, bytes, 0, read);
}

static inline int osos_file_write(void *handle, const void *data, uint32_t bytes,
                                  uint32_t *written)
{
    return File_WriteLegacyHandle(handle, data, bytes, 1, written);
}

static inline int osos_file_seek(void *handle, uint64_t offset, int origin)
{
    return File_SeekLegacyHandle64(handle, offset, origin);
}

static inline void osos_file_close(void *handle)
{
    File_CloseLegacyHandle(handle);
}

static inline int osos_file_delete(const struct osos_path *path)
{
    return File_DeleteLegacyPath((void *)path);
}

static inline uint32_t osos_media_item_sample_rate(const struct osos_media_item *item)
{
    if (!item->record)
        return 0;
    uint32_t bits = *(const uint32_t *)((const uint8_t *)item->record + MediaRecord_sample_rate);
    int exponent = (int)((bits >> 23) & 0xff) - 127;
    if (bits >> 31 || exponent < 0 || exponent > 23)
        return 0;
    return ((bits & 0x7fffff) | 0x800000) >> (23 - exponent);
}

static inline void osos_path_init(struct osos_path *path, const char *name)
{
    unsigned i = 0;
    path->volume = 0;
    for (; i < sizeof(path->text) - 1 && name[i]; i++)
        path->text[i] = name[i];
    path->text[i] = 0;
}

static inline void osos_clock_read(void *clock)
{
    RTC_ReadDateTime(clock);
}

static inline uint32_t osos_clock_seconds(void *clock)
{
    return DateTime_ToUnixSeconds(clock, 1);
}

static inline uint32_t osos_clock_mac_seconds(void *clock)
{
    return DateTime_ToHfsSeconds(clock, 1);
}

static inline uint32_t osos_playback_clock(void)
{
    return SocTimer_ReadCounter_thunk();
}

static inline int osos_player_is_shuffled(struct osos_player *player)
{
    return MediaPlayer_IsShuffleEnabled(player);
}

static inline int osos_player_is_repeat_one(struct osos_player *player)
{
    return MediaPlayer_IsRepeatOne(player);
}

static inline int osos_player_is_repeat_all(struct osos_player *player)
{
    return MediaPlayer_IsRepeatAll(player);
}

#define OSOS_MEDIA_GETTER(name, type, slot)                                            \
    static inline type osos_media_item_##name(struct osos_media_item *item)            \
    {                                                                                  \
        typedef type (*fn)(struct osos_media_item *);                                  \
        return ((fn)osos_method(item, slot))(item);                                    \
    }
OSOS_MEDIA_GETTER(duration, uint32_t, MediaItem_duration_method)
OSOS_MEDIA_GETTER(bitrate, uint16_t, MediaItem_bitrate_method)
OSOS_MEDIA_GETTER(year, uint16_t, MediaItem_year_method)
OSOS_MEDIA_GETTER(rating, int32_t, MediaItem_rating_method)
OSOS_MEDIA_GETTER(track, uint16_t, MediaItem_track_number_method)
OSOS_MEDIA_GETTER(disc, uint16_t, MediaItem_disc_number_method)
OSOS_MEDIA_GETTER(play_count, uint32_t, MediaItem_play_count_method)
OSOS_MEDIA_GETTER(skip_count, uint32_t, MediaItem_skip_count_method)

#undef OSOS_MEDIA_GETTER
