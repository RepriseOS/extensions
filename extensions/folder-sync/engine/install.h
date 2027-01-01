// SPDX-License-Identifier: GPL-3.0-only
#ifndef FOLDER_INSTALL_H
#define FOLDER_INSTALL_H
#include "writer.h"

/* The last steps of an import: sign the new library, then put it in place.
 * The names are those of Folder Sync 0.1, so that each version finishes what
 * another one left. */
enum library_file {
    FILE_LIBRARY, /* iTunesDB */
    FILE_NEW,     /* iTunesDB.rfs-new */
    FILE_OLD,     /* iTunesDB.rfs-old, the library before the last import */
    FILE_PLAYS,   /* Play Counts */
    FILE_PENDING, /* Play Counts.rfs-pending */
    FILE_ROWS,    /* iTunesDB.rfs-rows of 0.1 */
    LIBRARY_FILES
};

struct library_folder {
    void *handle;
    /* A bit for each file. Nonzero when the folder cannot be listed: a failed
     * open does not say that a file is missing. */
    int (*list)(void *, uint32_t *present);
    int (*rename)(void *, enum library_file from, enum library_file to); /* to does not exist */
    int (*remove)(void *, enum library_file);
};

enum recovery {
    RECOVERED,        /* a library is there */
    RECOVERED_NEW,    /* there never was one */
    RECOVER_CONFLICT, /* plays without their library, or two sets of them */
    RECOVER_FAILED,
};
/* Before an import: ends or takes back one that was interrupted. */
enum recovery library_recover(const struct library_folder *);
/* FILE_NEW becomes the library, which has the plays. On an error the old
 * library and its plays are back, or library_recover brings them. */
int library_install(const struct library_folder *);

/* Reads the new library back, compares it with what was written and signs it.
 * device_id: Platform_GetFireWireGuidBytes, least significant byte first.
 * buffer: any size from 512 bytes. */
enum result library_sign(const struct file_out *, const struct source *, uint32_t sum,
                         const unsigned char device_id[8], unsigned char *buffer, uint32_t bytes);

/* Play Counts, for the songs of the old library in their order. */
struct play_file {
    struct cursor file;
    uint32_t at, each, count;
};
enum result plays_open(struct play_file *, uint32_t songs);
/* 1 with plays, 0 without, negative on an error. */
int plays_read(struct play_file *, uint32_t song, struct plays *);
#endif
