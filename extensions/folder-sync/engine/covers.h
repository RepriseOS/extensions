// SPDX-License-Identifier: GPL-3.0-only
#ifndef FOLDER_COVERS_H
#define FOLDER_COVERS_H
#include "files.h"
#include "picture.h"
#include "tags.h"

/* The covers of the songs: ArtworkDB and the files with the pixels.
 *
 * A picture gets its ID as soon as it is decoded, so that the row of its song
 * is written once. The pixels go to new files. ArtworkDB is replaced after
 * them and before the library, so that every stop leaves a pair that fits. */

enum { COVER_SIZES = 4, COVERS_IN_FILE = 1000, COVERS_AT_ONCE = 8 };

struct image {
    uint32_t id; /* 0: the picture is damaged */
    uint32_t bytes, print;
    uint32_t modified; /* of a picture file, 0 for one inside a song */
    uint32_t song[2];  /* for a new one: the persistent ID of its first song */
};

struct cover_size {
    uint16_t id, width, height;
    uint8_t there;
    uint32_t bytes;
    struct disk_file file;
    unsigned char *pixels; /* of the covers that wait to be written */
};

enum covers_state {
    COVERS_CLOSED,
    COVERS_READY,
    COVERS_OFF, /* ArtworkDB is not one this can extend. It stays as it is */
};

struct covers {
    struct heap heap;
    enum covers_state state;
    const char *why; /* for COVERS_OFF */
    int unread;      /* with it: ArtworkDB can be fine */
    int failed;      /* the disk is full: write the library again without covers */
    struct image *images;
    uint32_t count, most, old; /* old: how many ArtworkDB had */
    uint32_t next, first;      /* first: the first new ID */
    uint32_t in_file, waiting, room;
    /* The last cover inside a song. The next song of an album has the same. */
    uint32_t last, last_print, last_bytes; /* last: its place in images */
    uint32_t added;                        /* by covers_finish */
    uint32_t rows;                         /* the next row of the cover that is being made */
    struct cover_size sizes[COVER_SIZES];
    unsigned char *batch, *scratch;
    struct scale scale[COVER_SIZES + 1];
    int unordered;                 /* the old index has IDs out of order */
    int there;                     /* ArtworkDB is there: */
    uint32_t part, list, list_end; /* the part with its images, their list and where that ends */
};

enum cover_result {
    COVER_SET,
    COVER_BAD,
    COVER_LATER, /* a read failed, or there is no memory */
};

/* Reads ArtworkDB, once. */
enum covers_state covers_open(struct covers *);
/* The image of a picture: the one that ArtworkDB has already, or a new one.
 * tags say where it is in a song. NULL: the whole file is one, of this time. */
enum cover_result covers_take(struct covers *, const struct source *, struct tags_work *, const struct tags *,
                              uint32_t modified, struct image **);
/* By ID, NULL for none. */
struct image *covers_find(const struct covers *, uint32_t id);
/* Puts the new images into ArtworkDB. Nonzero on error: the old one is there
 * and the new files are gone. */
int covers_finish(struct covers *);
/* Without covers_finish it removes the new files. */
void covers_close(struct covers *);
#endif
