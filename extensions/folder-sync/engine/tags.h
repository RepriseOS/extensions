// SPDX-License-Identifier: GPL-3.0-only
#ifndef FOLDER_TAGS_H
#define FOLDER_TAGS_H
#include <stdint.h>
#include "records.h"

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
    uint8_t variable;               /* an MP3 with a changing bitrate */
    uint32_t season, episode, kind; /* kind: the iTunes media kind, 0 for none */
    uint8_t cover;                  /* enum cover_form */
    uint32_t cover_at, cover_size, cover_skip;
    uint32_t cover_print; /* a hash of its first bytes, 0 for none */
    const char *why;      /* for the log, when the result is not TAGS_OK */
};

/* Apple's player picks its parser by the name of the file, so these are the
 * formats it plays itself. TAGS_OTHER is any file of a format extension: its
 * content says what kind of tags it has. */
enum tag_format { TAGS_MP3, TAGS_MP4, TAGS_WAV, TAGS_AIFF, TAGS_OTHER };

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

/* A song or a picture while its file is open. The window can be used again.
 * tags: NULL for a picture. */
typedef void (*song_visit)(void *context, const struct source *, struct tags_work *, const struct tags *);

/* A format's own tag reader. It reports to the song it is given: positive when
 * it knew the file, 0 when not, negative when a read failed. */
struct song;

struct tags_own {
    void *context;
    int (*read)(void *context, struct song *);
};

enum tags_block { TAGS_ID3, TAGS_COMMENTS, TAGS_PICTURE };

void tags_field(struct song *, const char *name, const char *value);
void tags_block(struct song *, enum tags_block, uint32_t at, uint32_t size);

/* Reads the start and the end of a song and skips the rest. Apple's formats
 * also get their length. The codec library knows it for the others. own may be
 * NULL and counts for TAGS_OTHER. */
enum tags_result tags_read(struct source, enum tag_format, const struct tags_own *own, struct tags_work *,
                           struct tags *);
#endif
