// SPDX-License-Identifier: GPL-3.0-only
#ifndef FOLDER_MATCH_H
#define FOLDER_MATCH_H
#include "row.h"
#include "sync.h"

/* Which file belongs to which song of the old library. */

enum { NONE = 0xffffffffu, SONGS_MOST = 32768, NAME_MOST = 255 };

/* Hashes of a path that ignore case and how accents are spelled. */
struct path_key {
    uint64_t whole, folder;
    uint32_t exact;        /* with case and spelling */
    uint32_t name, parent; /* of the file and of the folder it is in */
};

void path_key(const char *path, struct path_key *);
/* The root folder of a path: 0 Music, 1 TV Shows, 2 Playlists, 3 another. */
uint8_t path_root(const char *path);
/* Returns the bytes of a character. */
uint32_t utf8_put(char *out, uint32_t cp);

struct vector {
    void *items;
    uint32_t count, most;
};

enum known_state {
    KNOWN_KEEP,
    KNOWN_WAITS,  /* its folder is listed: is the file still there? */
    KNOWN_SEEN,   /* there, unchanged */
    KNOWN_UPDATE, /* there, with another content: read `file` */
    KNOWN_MOVED,  /* `file` is its new place */
    KNOWN_LOST,   /* gone, unless a move turns up */
    KNOWN_REMOVED,
};

/* A song of the old library. */
struct known {
    uint64_t key;
    uint32_t at, id, size, modified, exact, name, parent;
    uint32_t persistent[2], mark, sound, file, place, art;
    uint32_t folder; /* NONE for one that is gone */
    uint32_t cover;  /* with new_art: the ID, 0 for none */
    uint8_t new_art;
    uint8_t state, ours, root;
    uint8_t hidden;     /* its folder could not be read */
    uint8_t lent;       /* its mark came from the last backup: it may move, not go */
    uint8_t again;      /* with KNOWN_UPDATE: retry an unchanged song without retiring it */
    uint8_t repair_art; /* the cover ID is missing from ArtworkDB */
};

enum found_state { FOUND_NEW, FOUND_TAKEN, FOUND_UNREAD, FOUND_BAD };

/* A file that the old library does not have as it is. */
struct found {
    uint64_t key;
    uint32_t path; /* in texts */
    uint32_t size, modified, name, parent, place, folder;
    uint32_t length;  /* with the sample rate, 0 for not read */
    uint32_t content; /* of its tags, 0 for none or not read */
    uint8_t state, root;
};

/* A song in a folder that is a playlist. */
struct member {
    uint64_t key;
    uint32_t name; /* in texts */
};

enum list_kind { LIST_KEEP, LIST_FILE, LIST_FOLDER, LIST_DROP };

struct sync_list {
    uint32_t id, stamp, path, name; /* path, name: in texts. path 0: not known */
    uint32_t first, items;          /* the members, later the songs */
    uint8_t kind, root;
    uint8_t changed;  /* its folder is */
    uint8_t file;     /* a playlist file, not a folder of songs */
    uint8_t resolved; /* a file with at least one song */
    uint8_t fresh;    /* not in the old library like this */
    uint32_t folder;  /* in the tree */
};

/* A folder of the disk. */
struct folder {
    uint64_t key;
    uint32_t at;                                  /* in the tree */
    uint32_t picture, picture_size, picture_time; /* picture: its path in texts, 0 for none */
    uint32_t image;                               /* the ID of the picture */
    uint8_t flags, kind, lists;
    uint8_t rank;           /* of the picture's name, the least first */
    uint8_t picture_listed; /* the directory was read for its picture */
    uint8_t looked, result; /* looked: result says how reading the picture went */
};

struct songs {
    const struct sync_host *host;
    const struct sync_input *in;
    struct sync_counts *counts;
    struct vector known, found, texts, members, lists, folders;
    uint32_t *table, mask;
    uint32_t files[4]; /* the songs in the listed folders of each root */
    uint8_t missing;   /* a bit for each root that is not there */
    uint8_t unread;    /* some folder could not be listed */
    uint8_t replaced;  /* the library is not the one of the last import */
    int failed;        /* out of memory */
    int stopped;
    int ended; /* the import saves what it has */
    struct tags *tags;
    unsigned char *row;
};

/* Nonzero to end. */
int songs_step(struct songs *, uint32_t done, uint32_t songs);
void *vector_add(struct songs *, struct vector *, uint32_t each, uint32_t count);
uint32_t text_add(struct songs *, const char *);

static inline const char *text_at(const struct songs *s, uint32_t at)
{
    return (const char *)s->texts.items + at;
}

static inline struct known *known_at(const struct songs *s, uint32_t i)
{
    return (struct known *)s->known.items + i;
}

static inline struct found *found_at(const struct songs *s, uint32_t i)
{
    return (struct found *)s->found.items + i;
}

/* A place in the table: a song of the old library, or a file with TABLE_FILE. */
#define TABLE_FILE 0x80000000u
/* Rebuilds the table over the old songs, and with `all` as they will be with
 * the new ones. */
int songs_index(struct songs *, int all);
/* Find the sidecar of a folder that was skipped during matching. */
int songs_picture(struct songs *, struct folder *);
uint32_t songs_find(const struct songs *, uint64_t key);

/* Reads the old library, then the folders that changed, and pairs them. */
enum result songs_match(struct songs *, struct cursor *, const struct section *);
/* The tags and the row of a file. visit gets a song with a cover, or is NULL. */
enum tags_result song_build(struct songs *, const char *path, struct row_file *, uint32_t *bytes, song_visit,
                            void *context);
#endif
