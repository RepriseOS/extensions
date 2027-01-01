// SPDX-License-Identifier: GPL-3.0-only
#ifndef FOLDER_WRITER_H
#define FOLDER_WRITER_H
#include "order.h"
#include "catalog.h"

/* Writes a new iTunesDB from the old one in a single pass. Songs go straight
 * from the old file to the new one. What stays in memory is an entry per song
 * and per album. */

enum { SECTIONS_MOST = 32, HEAD_BYTES = 1024, FIRST_BYTES = 512, TEXT_MOST = 1024 };

enum section_kind { SECTION_SONGS = 1, SECTION_LISTS = 2, SECTION_PODCASTS = 3, SECTION_ALBUMS = 4 };

/* The high word of our playlist IDs. Folder Sync 0.1 used the second one for
 * some folders. */
enum { OUR_LIST = 0x52465331, OUR_OLD_LIST = 0x52465332 };

static inline int list_is_ours(const unsigned char *head)
{
    return word(head + 32) == OUR_LIST || word(head + 32) == OUR_OLD_LIST;
}

/* Where the parts of a database are. */
struct library {
    struct section {
        uint32_t kind, at, end;
    } sections[SECTIONS_MOST];

    uint32_t count, songs, albums, header;
};
/* COMPLETE, INVALID or IO_ERROR. */
enum result library_open(struct cursor *, struct library *);

struct file_out {
    void *handle;
    /* Writes n bytes at a place, at most at the end so far. Nonzero on error. */
    int (*write)(void *handle, uint32_t at, const void *, uint32_t n);
};

/* One entry of Play Counts. */
struct plays {
    uint32_t count, last, bookmark, rating, skips, last_skip;
};

/* What changes in a song that stays. */
struct edit {
    const char *path;          /* "Music/Artist/Song.mp3", NULL to keep it */
    const struct plays *plays; /* NULL for none */
    uint32_t mark;             /* with set_mark: OUR_SONG and the word behind it */
    uint32_t sound;            /* with set_sound: the word after that */
    uint32_t art, art_bytes;   /* with set_art: its image, 0 for none */
    uint8_t set_mark, set_sound, set_art;
};

struct list {
    uint32_t id;    /* the low word of the playlist's ID */
    uint32_t stamp; /* kept with it, to see whether its file changed */
    uint32_t items;
    const char *name; /* NULL: keep the playlist with this ID as it is */
};

/* The playlists of Folder Sync, in their order. Read once per section. */
struct lists {
    void *context;
    void (*restart)(void *);
    int (*next)(void *, struct list *);  /* 0 at the end, negative on error */
    int (*item)(void *, uint32_t *song); /* the place of the song in the new library */
};

struct album {
    uint64_t text, representative;
    uint32_t id, first, fallback, chosen; /* song positions plus one */
    uint8_t foreign;                      /* at least one member belongs to another program */
};

struct writer {
    struct cursor *old;
    const struct library *library;
    struct file_out out, spill_out;
    struct source spill_in;
    struct order *order;
    uint32_t *ids, *names; /* names: two words of persistent ID for each song */
    struct album *albums;
    uint32_t *slots;
    uint32_t albums_count, albums_most, albums_used, slots_mask;
    uint32_t next_song, next_album, now, most;
    uint32_t library_id[2];
    uint32_t written, held, spilled, spill_held;
    uint32_t sum, patch_sum, patch_weight; /* see writer_sum */
    uint32_t songs_at;
    uint32_t random;
    int sorted, failed;
    int full; /* failed for want of new_albums: start again with one for each song */
    unsigned char *buffer;
    uint32_t room;
    unsigned char first[FIRST_BYTES]; /* a copy, to set all its sizes with one write */
    unsigned char spill[4096], head[HEAD_BYTES], words[3][TEXT_MOST];
};

/* For so many added songs and new albums. An album is new as well when another
 * program took it out of the list, which nobody can know before. */
uint32_t writer_bytes(const struct library *, uint32_t added, uint32_t new_albums);

struct writer_setup {
    struct cursor *old;            /* its file has size 0 for a new library */
    const struct library *library; /* of that file */
    struct file_out out;
    struct file_out spill_out; /* a scratch file for the new albums */
    struct source spill_in;
    struct order *order;
    void *memory; /* writer_bytes, aligned to 8 */
    /* The disk takes about as long to add 4 KB to a file as to add 128 KB:
     * half a megabyte is worth its memory. */
    unsigned char *buffer;
    uint32_t buffer_bytes;
    uint32_t bytes, added, new_albums;
    uint32_t next_song; /* above every ID in the old library */
    uint32_t now;       /* seconds since 1904 */
    uint32_t seed;
};

void writer_begin(struct writer *, const struct writer_setup *);
/* The row at `at` of the old file. The order of the calls is the order of the
 * songs. Nonzero on error. */
int writer_keep(struct writer *, uint32_t at, const struct edit *);
/* A new or replaced row from row_build. id 0 takes a new ID. */
int writer_add(struct writer *, unsigned char *row, uint32_t bytes, uint32_t id);
/* What an entry of Play Counts changes in the head of a row. */
void row_plays(unsigned char *head, uint32_t size, const struct plays *);
int writer_finish(struct writer *, const struct lists *);
/* After writer_finish: record_sum over the file. */
uint32_t writer_sum(const struct writer *);
#endif
