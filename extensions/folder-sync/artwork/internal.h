/* SPDX-License-Identifier: GPL-3.0-only */

#ifndef FOLDER_SYNC_ARTWORK_INTERNAL_H
#define FOLDER_SYNC_ARTWORK_INTERNAL_H

#include "../libsync.h"
#include "../reader.h"
#include "../covers.h"
#include "osos-2.0.5.h"
#if defined(__arm__)
#include "rv_libc.h"
#define ART_FORMAT rv_format
#else
#include <stdio.h>
#include <string.h>
#define ART_FORMAT snprintf
#endif

#ifdef __cplusplus
extern "C" {
#endif

enum {
    SIDE = 320,
    FORMATS = 4,
    WORK = 16384,
#if defined(COVER_BATCH)
    MAX_COVERS = COVER_BATCH,
#elif defined(FOLDERSYNC_HOST_TEST)
    MAX_COVERS = 24,
#else
    MAX_COVERS = 4096,
#endif
    MAX_SIDE = 8192,
    STRIDE = MAX_SIDE / 8,
};

struct layout {
    uint32_t section;
    uint32_t list;
    uint32_t length;
    uint32_t count;
    uint32_t end;
    uint32_t next;
    unsigned height[FORMATS];
};

struct shard {
    char name[32];
    unsigned height;
    int fd;
};

struct raster;

extern const unsigned art_format[FORMATS];
extern const unsigned art_side[FORMATS];
extern struct shard art_files[FORMATS];
extern char art_current[1024], art_staged[1024], art_backup[1024];

/* raster.c */
void yield_if_due(struct raster *r);
int decode_cover(struct raster *r, const char *root, struct cover *cover);
int write_pixels(struct raster *r, struct shard *art_files);
size_t raster_size(void);
void raster_init(struct raster *r);
uint8_t *raster_row(struct raster *r);
uint8_t *raster_buffer(struct raster *r);

/* index.c */
uint32_t empty_index(uint8_t *db);
int artwork_layout(struct reader *src, struct layout *out);
unsigned build_image_record(uint8_t *row, const struct cover *c, struct shard *art_files, unsigned index);

/* publish.c */
int write_art_bytes(int fd, const uint8_t *data, uint32_t bytes);
int move_index(const char *from, const char *to);
const char *publish_index(struct reader *src, const struct layout *info, struct cover *covers,
                          uint32_t initial, uint32_t added, struct raster *r);

#ifdef __cplusplus
}
#endif

#endif /* FOLDER_SYNC_ARTWORK_INTERNAL_H */
