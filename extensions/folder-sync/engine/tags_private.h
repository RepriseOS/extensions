// SPDX-License-Identifier: GPL-3.0-only
#ifndef FOLDER_TAGS_PRIVATE_H
#define FOLDER_TAGS_PRIVATE_H
#include "tags.h"
#ifdef __arm__
#include "rv_libc.h"
#else
#include <string.h>
#endif

enum { COVER_SAMPLE = 1024 };

enum { SECTOR = 512, TAGS_PEEK = TAGS_WINDOW - SECTOR };

struct song {
    struct source in;
    unsigned char *window;
    uint32_t at, have; /* the part of the file in the window */
    int failed;
    char *small; /* 512 bytes */
    struct tags *out;
    uint32_t gain, norm, r128; /* Sound Check values by source, 0 for none */
};

/* n <= TAGS_PEEK bytes at an offset, until the next peek. NULL past the end or
 * after a failed read. */
const unsigned char *song_peek(struct song *, uint32_t at, uint32_t n);

/* A run of bytes that the file may hold in pieces. */
enum stream_kind { STREAM_PLAIN, STREAM_UNSYNCED, STREAM_OGG };

struct stream {
    struct song *song;
    enum stream_kind kind;
    uint32_t at, end; /* end: of the tag, or of this Ogg page's part */
    uint32_t page;    /* Ogg: the page that holds `at` */
    uint32_t serial;  /* Ogg */
    uint32_t segment; /* Ogg: the next lacing value of the page */
    int more;         /* Ogg: the packet goes on after `end` */
    int after_ff;
    int ended; /* a read came past the end */
};
struct stream stream_plain(struct song *, uint32_t at, uint32_t end);
/* The packet that starts at a segment of the page. */
struct stream stream_ogg(struct song *, uint32_t page, uint32_t segment);
int stream_get(struct stream *);                      /* -1 at the end */
int stream_copy(struct stream *, void *, uint32_t n); /* 0 when the end comes first */
int stream_skip(struct stream *, uint32_t n);

enum encoding { LATIN1, UTF16_BOM, UTF16_BE, UTF8 };

/* Decodes up to *left bytes to UTF-8, with room for `size` with its end. Stops
 * after a zero with `one`, else a zero becomes "; ". *left counts down. */
void stream_text(struct stream *, uint32_t *left, enum encoding, int one, char *out, uint32_t size);

int same_text(const char *, const char *); /* ASCII letters in any case */
void take_text(struct song *, enum tag_text, const char *);
void take_pair(const char *, uint32_t *number, uint32_t *total);
void take_year(struct song *, const char *);
/* A named comment that every format can carry. 1 when the name was known. */
int take_named(struct song *, const char *name, const char *value);
void take_r128(struct song *, const char *); /* only Vorbis comments carry it */
void take_cover(struct song *, enum cover_form, uint32_t type, uint32_t at, uint32_t size, uint32_t skip);
extern const char genres[148][24];

int read_id3(struct song *, uint32_t at, uint32_t end, uint32_t *after); /* 1 if there is one */
/* The tags at the end of the file: APE before ID3v1. Returns where they start. */
uint32_t read_tail_tags(struct song *, uint32_t end);

enum tags_result read_mp3(struct song *);
enum tags_result read_other(struct song *);
enum tags_result read_mp4(struct song *);
enum tags_result read_wav(struct song *);
enum tags_result read_aiff(struct song *);
enum tags_result refuse(struct song *, enum tags_result, const char *why);

static inline uint32_t le(const unsigned char *p, unsigned n)
{
    uint32_t v = 0;
    while (n--) {
        v = v << 8 | p[n];
    }
    return v;
}

static inline uint32_t be(const unsigned char *p, unsigned n)
{
    uint32_t v = 0;
    while (n--) {
        v = v << 8 | *p++;
    }
    return v;
}
#endif
