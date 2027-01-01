// SPDX-License-Identifier: GPL-3.0-only
#ifndef FOLDER_FOLDERS_H
#define FOLDER_FOLDERS_H
#include "rv_api.h"
#include "tree.h"

/* What the main module keeps in memory between syncs. */
struct folders_watch {
    struct writes blocks; /* 4096-byte blocks as the computer counts them, since the last commit */
    uint32_t stamp;       /* the saved tree these writes follow, 0 for none */
    uint8_t unknown;      /* a command changed the disk in an unknown way */
};

/* Before the computer's command runs. No files, no memory. */
void folders_command(struct folders_watch *, const uint8_t *cbw);

struct folders {
    struct tree tree; /* the folders as they are now */
    uint32_t *memory;
    uint32_t volume; /* which one it is */
};

enum folders_state {
    FOLDERS_SAME,    /* as at the last commit: nothing to import */
    FOLDERS_CHANGED, /* tree says where. folders_free frees it */
    FOLDERS_UNKNOWN, /* another file system, no memory or a disk error: no tree */
};

/* Compares the folders with the last commit. `rules` stands for everything
 * else an import depends on, such as its version and the formats it takes:
 * another value makes every folder changed. `all` lists every folder, for
 * changes that no computer made. Needs the mounted disk. */
enum folders_state folders_check(rv_extension_handle, struct folders_watch *, uint32_t rules, int all,
                                 struct folders *);
/* After the library holds what `folders` lists. Saves the tree in the cache.
 * The reader is for a library that the import replaced, or NULL. */
void folders_commit(rv_extension_handle, struct folders_watch *, uint32_t rules, struct folders *,
                    const struct tree_reader *);
/* Reads single folders. Returns what folders_close takes, NULL on an error. */
void *folders_open(rv_extension_handle, struct tree_reader *);
void folders_close(rv_extension_handle, void *);
void folders_free(rv_extension_handle, struct folders *);
#endif
