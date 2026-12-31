// SPDX-License-Identifier: GPL-3.0-only
#ifndef FOLDER_SYNC_H
#define FOLDER_SYNC_H
#include "tags.h"
#include "tree.h"
#include "writer.h"

/* One import: compares the library with the folders and writes a new one when
 * they differ. */

enum sync_note {
    NOTE_IGNORED, /* no song, no playlist */
    NOTE_SKIPPED, /* a song that cannot be imported */
    NOTE_LATER,   /* could not be read, tried again next time */
    NOTE_LIST,    /* a playlist that is not as its file says */
    NOTE_ENTRY,   /* an entry of a playlist without a song */
    NOTE_KEPT,    /* a song that stays without its file */
    NOTE_CHANGED, /* added, moved, updated or removed */
};

/* What the screen says about a failed import. The log has why. */
enum sync_problem { PROBLEM_OTHER, PROBLEM_MEMORY, PROBLEM_NO_MUSIC, PROBLEM_OTHER_IPOD, PROBLEM_NOT_SAVED };

struct sync_host {
    void *handle;
    void *(*alloc)(void *, uint32_t bytes); /* aligned to 32, NULL without memory */
    void (*release)(void *, void *);
    /* visit gets a song with a cover while it is open, or is NULL. */
    enum tags_result (*song)(void *, const char *path, struct tags *, song_visit visit, void *context);
    /* Opens a picture for visit. Nonzero when that failed. */
    int (*picture)(void *, const char *path, song_visit visit, void *context);
    /* Nonzero ends the import. The old library stays. */
    int (*step)(void *, uint32_t done, uint32_t songs);
    void (*saving)(void *); /* all songs are read */
    void (*note)(void *, enum sync_note, const char *path, const char *why);
};

struct sync_input {
    const struct tree *tree;
    const struct tree_reader *reader;
    const unsigned char *device_id; /* 8 bytes */
    uint32_t now;                   /* seconds since 1904 */
    uint32_t seed;
};

enum sync_result {
    SYNC_DONE,
    SYNC_STOPPED,
    SYNC_FAILED, /* why says it. The old library stays */
};

struct sync_counts {
    uint32_t songs, added, updated, moved, removed, skipped, lists, foreign;
    uint32_t covers; /* new images */
    uint8_t wrote;
    uint8_t ended;   /* it was stopped, and saved what it had */
    uint8_t again;   /* something could not be read: do not commit the folders */
    uint8_t bare;    /* the covers could not be saved */
    uint8_t problem; /* for SYNC_FAILED, enum sync_problem */
    const char *why; /* for SYNC_FAILED */
};

enum sync_result sync_run(const struct sync_host *, const struct sync_input *, struct sync_counts *);
#endif
