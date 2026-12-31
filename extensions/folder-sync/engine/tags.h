// SPDX-License-Identifier: GPL-3.0-only
#ifndef FOLDER_TAGS_H
#define FOLDER_TAGS_H
#include <stdint.h>
#include "catalog.h"

enum tag_text {
    TAG_TITLE,
    TAG_ARTIST,
    TAG_ALBUM,
    TAG_ALBUM_ARTIST,
    TAG_GENRE,
    TAG_COMPOSER,
    TAG_SORT_TITLE,
    TAG_SORT_ARTIST,
    TAG_SORT_ALBUM,
    TAG_SORT_ALBUM_ARTIST,
    TAG_SORT_COMPOSER,
    TAG_SHOW,
    TAG_EPISODE,
    TAG_TEXTS
};

/* How the bytes of a cover lie in the file. */
enum cover_form {
    COVER_NONE,
    COVER_PLAIN,    /* size bytes at `at` */
    COVER_UNSYNCED, /* ID3 unsynchronisation: a 0 after each 0xff goes */
    COVER_OGG,      /* base64 of a FLAC picture block, `skip` bytes into the packet at page `at` */
};

struct tags {
    char text[TAG_TEXTS][512]; /* UTF-8, empty for none */
    uint32_t track, tracks, disc, discs, year;
    uint32_t rate, channels, bits, bitrate; /* bitrate: kbit/s */
    uint32_t duration;                      /* ms */
    uint64_t samples;                       /* without padding, 0 for unknown */
    uint32_t start_padding, end_padding;    /* samples */
    uint32_t gapless_bytes;                 /* from the first MP3 frame to the 8th before the end */
    uint32_t sound_check;                   /* 1000 is no change, 0 for none */
    uint8_t compilation;
    uint8_t video;
    uint32_t season, episode, kind; /* kind: the iTunes media kind, 0 for none */
    uint8_t cover;                  /* enum cover_form */
    uint32_t cover_at, cover_size, cover_skip;
    const char *why; /* for the log, when the result is not TAGS_OK */
};

enum tag_format { TAGS_MP3, TAGS_FLAC, TAGS_OGG, TAGS_WAVPACK, TAGS_MP4, TAGS_WAV, TAGS_AIFF };

enum tags_result {
    TAGS_OK,
    TAGS_NO_AUDIO, /* the file holds no audio of this format */
    TAGS_REFUSED,  /* the iPod cannot play it. why says it */
    TAGS_IO,       /* a read failed: try again later */
};

enum { TAGS_WINDOW = 16384 };

struct tags_work {
    _Alignas(32) unsigned char window[TAGS_WINDOW];
    char small[512];
};

/* Reads the start and the end of a song and skips the rest. For MP3 it also
 * sets the length. The codec library knows it for the other formats. */
enum tags_result tags_read(struct source, enum tag_format, struct tags_work *, struct tags *);
#endif
