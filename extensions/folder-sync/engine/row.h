// SPDX-License-Identifier: GPL-3.0-only
#ifndef FOLDER_ROW_H
#define FOLDER_ROW_H
#include "tags.h"

/* The records of a song. */
enum { ROW_HEAD = 624, ROW_BYTES = ROW_HEAD + 10 * (40 + 1024) };

/* The word behind OUR_SONG: a version, then what is known of the song. */
enum {
    MARK_VERSION = 7, /* 6 did not write the compilation tag */
    MARK_SOUND_CHECK = 6,
    MARK_NO_TITLE = 1 << 16, /* the name of the file stands in */
    MARK_NO_ALBUM = 2 << 16,
    MARK_NO_ARTIST = 4 << 16,
    MARK_READ = 0x30 << 16,
    MARK_NO_COVER = 8 << 16,
    MARK_COVER = 0x40 << 16,
};

struct row_file {
    const char *path;         /* "Music/Artist/Song.mp3" */
    uint32_t type;            /* song_file_type */
    uint32_t modified, added; /* seconds since 1904 */
    uint32_t size;
    uint8_t extension;        /* a format extension plays it */
    const unsigned char *old; /* the head of the row it replaces, or NULL */
    uint32_t old_bytes;
};

/* The show, season, episode and title of a file below TV Shows. */
void row_episode(const char *path, struct tags *);
/* Builds the row in out, ROW_BYTES. Returns its size, 0 for a path that does
 * not fit. */
uint32_t row_build(unsigned char *out, const struct row_file *, const struct tags *);

/* The cover of a row, id 0 for none. */
void row_cover(unsigned char *head, uint32_t id, uint32_t bytes);

/* One text or location record. Returns its size, 0 when it does not fit. */
uint32_t text_record(unsigned char *out, uint32_t room, uint32_t kind, const char *text);
uint32_t path_record(unsigned char *out, uint32_t room, const char *path);
#endif
