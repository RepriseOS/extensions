/* SPDX-License-Identifier: GPL-3.0-only */
/* Adapted from aurelian-th/ipod-things Folder Sync for RepriseOS, 2026-12-14. */

#ifndef FOLDER_SYNC_VERIFY_H
#define FOLDER_SYNC_VERIFY_H

#include "internal.h"

#ifdef __cplusplus
extern "C" {
#endif

/* State shared by the ordered checks on one complete iTunesDB image. */
struct verify_context {
    const uint8_t *db;
    uint32_t length;
    uint32_t first_section;
    const uint8_t *fwid;
    int require_marker;
    int legacy_allowed;
    int expected_playlists;

    uint8_t *workspace;
    size_t capacity;
    size_t used;
    char *message;
    size_t message_size;

    uint32_t album_count;
    uint32_t *sorted_albums;
    uint8_t *album_used;

    uint32_t track_count;
    uint32_t *track_ids;
    uint32_t *sorted_tracks;
};

struct verify_section {
    uint32_t type;
    uint32_t body;
    uint32_t end;
};

int verify_error(const struct verify_context *ctx, const char *reason, uint32_t offset);
void *verify_alloc(struct verify_context *ctx, uint32_t count, size_t width);
int verify_section_at(const struct verify_context *ctx, uint32_t offset, struct verify_section *section);
int verify_id_order(const struct verify_context *ctx, uint32_t *ids, uint32_t count, const char *error,
                    uint32_t offset);
uint32_t find_id(const uint32_t *ids, uint32_t count, uint32_t target);
int contains_id(const uint32_t *ids, uint32_t count, uint32_t target);
int verify_tracks(struct verify_context *ctx);
int verify_playlists(struct verify_context *ctx);

#ifdef __cplusplus
}
#endif

#endif /* FOLDER_SYNC_VERIFY_H */
