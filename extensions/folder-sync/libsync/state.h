/* SPDX-License-Identifier: GPL-3.0-only */
/* Adapted from aurelian-th/ipod-things Folder Sync for RepriseOS, 2026-12-14. */

#ifndef FOLDER_SYNC_LIBSYNC_STATE_H
#define FOLDER_SYNC_LIBSYNC_STATE_H

#include "records.h"
#include "../reader.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Shared state of one non-reentrant import. */
struct sync_context {
    int unsigned_db;
    const char *stage;

    uint8_t *arena;
    size_t used; /* Persistent bytes */
    size_t capacity;
    size_t scratch_used; /* Temporary bytes */
    size_t peak;
    size_t failed_request;
    struct ls_result *result;
    uint32_t id_counter;
    int fat_names; /* Use FAT name fallback */

    uint8_t *tagbuf;
    uint32_t tagbuf_cap;

    struct cover *covers;
    uint32_t picture_offset;
    uint32_t picture_size;
    uint64_t picture_hash;
    int picture_needed;
    int picture_valid;
    int picture_unsupported;

    const struct ls_opts *options;
    struct reader source;
    struct reader rows;
    int stage_rows;
    uint32_t buffered;
    int section_count;

    struct track *old_tracks;
    int old_count;
    struct track *tracks;
    int track_count;
    struct album *albums;
    int *album_buckets;
    uint32_t album_top;
    int album_count;
    int album_capacity; /* Reserved album slots */

    struct media_file *files;
    int file_count;
    struct file_chunk *first_chunk;
    struct file_chunk *last_chunk;
    de_t *entries; /* Directory stack */
    int entry_count;
    int album_section; /* Album section or -1 */
    uint32_t tmpl_hl;
    uint32_t next_item;
    uint32_t item_base; /* Existing item ID limit */
    uint32_t item_max;  /* Longest master item */

    int scanning_video;
    int in_playlist_root;
    int unread_music;
    int partial_music;
    int partial_lists;
    struct unreadable *unreadable;
    uint32_t count_stride;

    uint32_t fix_capacity;
    int o_mode;
    uint32_t output_pos;
    int output_error;
    struct fixup *fixups; /* Deferred field values */
    uint32_t fixup_count;
    uint32_t fixup_index;
    uint8_t *o_wbuf;
    uint32_t o_wcap;
    uint32_t o_wused;
    int o_wfd;
    int o_nj_have;

    struct key *keys;
    uint32_t *order_scratch; /* Half of the tracks, NULL without room */
    uint32_t *orders[6];     /* One per sort, kept for every pass, NULL without room */
    int order_ready[6];
    struct playlist_item *items; /* Master items */
    struct playlist_item pattern;
    struct playlist_source *playlists;
    int playlist_count;
    int pl_cap; /* Reserved playlist slots */
    int pl_changed;
    int music_missing;

    int no_decoder;
    char skip_reason[160];
    uint8_t id_seed[8]; /* Per-import identity seed */
    char row_path[PATHMAX];
    struct sha1 row_hash;
    uint8_t header[0x6c];
    struct section sections[16];
    char relative_path[PATHMAX];
    char full_path[PATHMAX]; /* Volume path scratch */
    struct embedded *pictures[256];
    struct h58_ctx o_h58;
    uint8_t o_hash[20];
    uint32_t o_nj[10];

    char db_path[PATHMAX];
    char new_path[PATHMAX];
    char backup_path[PATHMAX];
    char counts_path[PATHMAX];
    char pending_path[PATHMAX];
};

extern struct sync_context ls_state;

#ifdef __cplusplus
}
#endif

#endif /* FOLDER_SYNC_LIBSYNC_STATE_H */
