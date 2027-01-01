// SPDX-License-Identifier: GPL-3.0-only
#ifndef FOLDER_ORDER_H
#define FOLDER_ORDER_H
#include <stddef.h>
#include <stdint.h>

/* The sorted lists of a library, from one block of memory. Every text is kept
 * once as a folded key and sorted once. The lists then follow in linear time. */
enum order_text {
    ORDER_TITLE,
    ORDER_ALBUM,
    ORDER_ARTIST,
    ORDER_ALBUM_ARTIST,
    ORDER_GENRE,
    ORDER_COMPOSER,
    ORDER_SHOW,
    ORDER_TEXTS,
};

enum { ORDER_RECENT = 4096, ORDER_BUCKETS = 2048, ORDER_KEY_MOST = 120 };

struct order_song {
    uint32_t key[ORDER_TEXTS];      /* where the key is, after order_sort its rank */
    uint32_t album, representative; /* first and representative song positions for sort 36 */
    uint16_t disc, track, season, episode;
    uint8_t compilation;
};

struct order_entry {
    uint32_t text, part; /* offset of the key, and the four bytes of it that sort now */
};

struct order {
    struct order_song *songs;
    uint32_t *lists[3];
    struct order_entry *entries; /* grows down, entries[-1] is the first */
    unsigned char *keys;
    uint32_t most, count, texts, used, room;
    const struct order_entry *letters; /* by rank */
    uint32_t ranks, shows, based;
    uint32_t recent[ORDER_RECENT];
    uint32_t buckets[ORDER_BUCKETS];
};

/* Bytes that hold any library of this many songs. Long keys are cut when the
 * memory gets short, never dropped. */
uint32_t order_bytes(uint32_t songs);
void order_begin(struct order *, void *memory, uint32_t bytes, uint32_t songs);
/* The next song. The caller sets its numbers. A text not given is empty. */
struct order_song *order_add(struct order *);
void order_text(struct order *, struct order_song *, enum order_text, const unsigned char *utf16,
                uint32_t bytes);
void order_sort(struct order *);

/* The songs of one list of the database, by its number there. Valid until the
 * next call. */
const uint32_t *order_list(struct order *, uint32_t kind);
/* A letter in lower case, for the common scripts. */
uint32_t order_lower(uint32_t c);
/* The letter a song has in that list, 0 for a digit. Negative when the list
 * has no letters. */
int order_letter(const struct order *, uint32_t kind, uint32_t song);
#endif
