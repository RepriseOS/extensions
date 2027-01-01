// SPDX-License-Identifier: GPL-3.0-only
#ifndef FOLDER_CATALOG_H
#define FOLDER_CATALOG_H
#include "records.h"

/* The songs of an iTunesDB. */
enum { PATH_BYTES = 4096, ROW_KNOWN = 0x264, OUR_SONG = 0x31534652 };

struct track {
    uint32_t offset, length, id, modified, size;
    uint32_t persistent[2], art;
    uint32_t mark, sound; /* the two words behind OUR_SONG */
    uint8_t ours;
    char path[PATH_BYTES]; /* Relative UTF-8. Empty without a location, or with one no file can have. */
};

typedef int (*visit_track)(void *, const struct track *);
/* at, end: the body of the section with the songs. Visits are provisional
 * until COMPLETE. The row is borrowed for one call. */
enum result catalog_read(struct cursor *, uint32_t at, uint32_t end, struct track *, visit_track, void *ctx);
/* The row at a place that catalog_read gave. */
void catalog_row(struct cursor *, uint32_t at, struct track *, visit_track, void *ctx);
#endif
