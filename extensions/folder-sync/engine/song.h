// SPDX-License-Identifier: GPL-3.0-only
#ifndef FOLDER_SONG_H
#define FOLDER_SONG_H
#include "rv_api.h"
#include "tags.h"

enum song_format { SONG_NONE, SONG_MP3, SONG_MP4, SONG_WAV, SONG_AIFF, SONG_CODEC };

/* By the name alone. Every file that a format extension claims is a song, so a
 * new extension needs no change here. */
enum song_format song_format(const char *path);
/* The file type of the database: four characters, the first one in the high byte. */
uint32_t song_file_type(const char *path);
/* Opens the file once for its tags, its length and whether it plays. visit gets
 * a song with a cover while it is open. It can be NULL. */
enum tags_result song_read(rv_extension_handle, const char *path, struct tags_work *, struct tags *,
                           song_visit, void *context);
/* Opens a picture. Nonzero when that failed. */
int song_picture(rv_extension_handle, const char *path, struct tags_work *, song_visit, void *context);
#endif
