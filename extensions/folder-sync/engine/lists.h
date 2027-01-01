// SPDX-License-Identifier: GPL-3.0-only
#ifndef FOLDER_LISTS_H
#define FOLDER_LISTS_H
#include "match.h"

/* The playlists: M3U files, and the folders below Playlists. */

enum { LISTS_MOST = 4096, ENTRIES_MOST = 32768 };

struct old_list {
    uint32_t id, stamp, items, name; /* name: a hash */
    uint8_t claimed, keep;
};

struct playlists {
    struct songs *s;
    struct vector old, items;
    uint32_t at, item; /* for the writer */
    int changed;       /* they differ from the old library */
};

/* Our playlists of the old library. */
enum result playlists_read(struct playlists *, struct cursor *, const struct library *);
/* Reads the files that need it and finds their songs. Every song has its
 * place by now. Nonzero without memory. */
int playlists_resolve(struct playlists *);
struct lists playlists_out(struct playlists *);
void playlists_free(struct playlists *);
#endif
