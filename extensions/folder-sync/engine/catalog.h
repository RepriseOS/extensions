// SPDX-License-Identifier: GPL-3.0-only
#ifndef FOLDER_CATALOG_H
#define FOLDER_CATALOG_H
#include <stdint.h>
#include <stddef.h>

enum { PATH_BYTES = 4096, BLOCK_BYTES = 16384 };

struct track {
    uint32_t offset, length, id, modified, size;
    char path[PATH_BYTES]; /* Relative UTF-8. Empty for a row without a location. */
};

struct source {
    void *handle;
    uint32_t size;
    /* Read exactly n bytes. Nonzero on error or cancellation. */
    int (*read)(void *handle, uint32_t offset, void *out, uint32_t n);
};

struct workspace {
    _Alignas(32) unsigned char block[BLOCK_BYTES];
    struct track row;
};

typedef int (*visit_track)(void *, const struct track *);

enum result { COMPLETE, INVALID, IO_ERROR, STOPPED };
/* Visits are provisional until COMPLETE. A row is borrowed for one call. */
enum result catalog_read(struct source input, struct workspace *work, visit_track visit, void *ctx);

/* generation identifies the database snapshot, including the volume. */
struct snapshot {
    uint32_t size;
    unsigned char generation[32];
};

struct cache_writer {
    void *handle;
    int (*append)(void *, const void *, uint32_t);
    uint32_t sum, count;
    int failed;
};

void cache_begin(struct cache_writer *, struct snapshot, void *, int (*)(void *, const void *, uint32_t));
int cache_record(void *, const struct track *);
int cache_finish(struct cache_writer *);
enum result cache_read(struct source, struct workspace *, struct snapshot, visit_track, void *);
#endif
