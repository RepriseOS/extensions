// SPDX-License-Identifier: GPL-3.0-only
#ifndef FOLDER_TREE_H
#define FOLDER_TREE_H
#include <stdint.h>
#include "fat.h"
#include "writes.h"

/* The folders a sync depends on, in one block of words that is also its saved
 * form. Offsets count words from its start. 0 is no offset. */
struct tree {
    uint32_t *words;
    uint32_t capacity, used;
    uint32_t folders, changed, unread, listed;
};

enum tree_kind {
    TREE_VOLUME = 1, /* the root folder: only the folders below count */
    TREE_CONTROL,    /* iPod_Control: only iTunes counts */
    TREE_DATABASE,   /* iPod_Control/iTunes: only iTunesDB counts */
    TREE_MUSIC,
    TREE_SHOWS,
    TREE_PLAYLISTS,
};

enum tree_flag {
    TREE_CHANGED = 1, /* its files or its path differ from the old tree */
    TREE_UNREAD = 2,  /* not listed: its files and folders are unknown */
    TREE_LISTS = 4,   /* it holds playlist files */
};

struct tree_folder {
    uint32_t at, cluster, parent; /* parent: offset, 0 for the root folder */
    uint8_t kind, flags;
    uint64_t path; /* tree_hash of tree_path */
};

/* Lists the folders of a volume. */
struct tree_reader {
    void *handle;
    uint32_t root; /* the cluster of the root folder */
    /* at: the folder in the tree, for its path. Without clusters it gives each
     * folder a number of its own and no extents, and tree_build gets no writes. */
    enum fat_result (*list)(void *handle, const struct tree *, uint32_t at, uint32_t cluster,
                            const struct fat_visitor *);
};
struct tree_reader tree_volume(struct fat_volume *);

enum tree_result { TREE_OK, TREE_FULL, TREE_FAILED, TREE_STOPPED };

/* No folder owns a written block and none is unread: nothing to do. */
int tree_untouched(const struct tree *, const struct writes *);
/* Builds a tree. A folder of old without a written block is copied without a
 * read. old may be NULL. writes NULL stands for unknown writes. The trees
 * need separate storage. TREE_FULL: try again with more capacity. */
enum tree_result tree_build(struct tree *, const struct tree_reader *, const struct tree *old,
                            const struct writes *);
/* After an import: `to` is the settled tree with the library as it is now. Only
 * the folder of the library is listed. Unread folders stay unread. */
enum tree_result tree_commit(struct tree *to, const struct tree_reader *, struct tree *from);
/* The folder at an offset, or the first one for 0. Returns 0 at the end. */
int tree_folder(const struct tree *, uint32_t at, struct tree_folder *);
uint32_t tree_next(const struct tree *, uint32_t at);
/* "Music/Artist", empty for the root folder. 0 if it does not fit. */
int tree_path(const struct tree *, uint32_t at, char *out, uint32_t size);

uint64_t tree_hash(const char *path);
/* Whether words[0..used) from a file can be used as a tree. Sets the counts. */
int tree_valid(struct tree *);
/* Clears TREE_CHANGED: the library holds these folders. */
void tree_settle(struct tree *);
/* Files the importer never looks at. */
int tree_ignores(const struct fat_entry *);
int tree_is_list(const char *name);
#endif
