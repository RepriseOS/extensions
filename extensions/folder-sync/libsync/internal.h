/* SPDX-License-Identifier: GPL-3.0-only */
/* Adapted from aurelian-th/ipod-things Folder Sync for RepriseOS, 2026-12-14. */

#ifndef FOLDER_SYNC_LIBSYNC_INTERNAL_H
#define FOLDER_SYNC_LIBSYNC_INTERNAL_H

#include <stdarg.h>

#if defined(__arm__)
#include "rv_libc.h"
#define LS_FORMAT rv_format
#else
#include <string.h>
#include <stdio.h>
#define LS_FORMAT snprintf
#endif
#include "../../shared/utf8.h"
#include "audio/audio.h"
#include "bytes.h"
#include "state.h"

#ifdef __cplusplus
extern "C" {
#endif

#define NEW(p, n)                    \
    do {                             \
        (p) = alloc_persistent((n)); \
        if ((p) == NULL) {           \
            return no_memory();      \
        }                            \
    } while (0)

#define TNEW(p, n)                \
    do {                          \
        (p) = alloc_scratch((n)); \
        if ((p) == NULL) {        \
            return no_memory();   \
        }                         \
    } while (0)

/* core.c */
void *alloc_persistent(size_t n);
void *alloc_scratch(size_t n);
int fail(const char *m);
int stopped(void);
int stop_sync(void);
int no_memory(void);

/* audio/tags.c */
int open_media(const char *path);

/* diagnostics.c */
int last_sync_idle(const char *root);
void finish_log(int result, struct ls_result *r, int was_idle);
void dir_failure(const char *path);

/* signature.c */
void sha1_init(struct sha1 *s);
void sha1_upd(struct sha1 *s, const void *data, uint32_t len);
void sha1_fin(struct sha1 *s, uint8_t out[20]);
void h58_init(struct h58_ctx *c, const uint8_t fwid[8]);
void h58_upd(struct h58_ctx *c, uint32_t pos, const void *data, uint32_t len);
void h58_fin(struct h58_ctx *c, uint8_t out[20]);
void new_dbid(uint8_t out[8]);

/* text.c */
unsigned filename_next(const uint8_t *s, size_t n, uint32_t *cp);
uint32_t u8to16(const uint8_t *s, int n, uint8_t *out, int colon);
uint32_t lowercase(uint32_t c);
uint32_t uppercase(uint32_t c);
int is_digit(uint32_t c);
int is_alnum(uint32_t c);
uint32_t nfc_pair(uint32_t b, uint32_t m);
int key_is(const uint8_t *k, int kn, const char *name);
uint32_t tag_num(const uint8_t *s, int n, int part);
int first_chars(const uint8_t *s, int n, int chars);
int has_ext(const char *n, const char *ext);

/* database.c */
int mhod_find(const uint8_t *m, uint32_t ml, uint32_t type, const uint8_t **s, uint32_t *n);
int root_matches(const uint8_t *s, uint32_t n, const char *root);
int is_ours(const uint8_t *h, const uint8_t *m, uint32_t ml, uint8_t *in_playlists);
const uint8_t *db_at(uint32_t pos, uint32_t n);
int db_copy(uint32_t pos, void *dest, uint32_t n);
int disk_strings(uint32_t pos, uint32_t bytes, const uint32_t *types, int count, const uint8_t **strings,
                 uint32_t *lengths, int temp, const struct key *previous);
int location(const struct track *t, const uint8_t **s, uint32_t *n);
int load_row(struct track *t);
int save_row(struct track *t, uint8_t *h);
int reopen_rows(void);
int parse_db(void);
#define ALBUM_BUCKETS 1024u
uint32_t album_bucket(const uint8_t *title, uint32_t tn, const uint8_t *artist, uint32_t an);
void album_link(int index);
int load_albums(void);

/* scan.c */
int compact_files(void);
int scan(int rl, int depth);

/* paths.c */
int loc_key(const uint8_t *u16, uint32_t bytes, uint16_t *out);
int u16ieq(const uint16_t *a, const uint16_t *b, int n);
int path_key(const char *path, uint16_t *key);
int index_track_paths(struct path_index *idx, const struct track *tracks, int count);
int lookup_path(struct path_index *idx, int n, int *found);
int match_files(void);
int retain_unreadable(void);

/* relink.c */
int relink_moves(void);

/* moves.c */
int match_renames(void);
int missing_file(const char *path);
int missing_track(const struct track *track, const char *moved_to);

/* tracks.c */
void pick_title(const struct media_file *f, const struct tags *tg, const uint8_t **title, int *titlen,
                int *fromname);
int needs_rebuild(const struct track *t);
int has_own_sound_check(const uint8_t *header);
uint32_t mhod_len(uint32_t n16);
uint8_t *put_mhod(uint8_t *o, uint32_t type, const uint8_t *s8, int n8, int colon);
int album_for(const uint8_t *al, int aln, const uint8_t *ar, int arn, uint32_t *id);
int needs_art(const struct media_file *f, const struct track *old);
void artwork_failed(struct media_file *f);
int recover_cover(struct media_file *f);
int make_track(struct media_file *f, uint32_t id, const struct track *old);

/* video.c */
int make_video(const struct media_file *f, uint32_t id, const struct track *old);

/* play_counts.c */
void apply_counts(uint8_t *h, const uint8_t *e);
int merge_playcounts(const char *path);

/* writer.c */
void emit_bytes(const void *d, uint32_t n);
void emit_u32(uint32_t v);
void patch_u32(uint32_t at, uint32_t v);
void copy_db(uint32_t pos, uint32_t bytes);
void put_album(const struct album *a);
int build_db(const char *out_path);

/* sort.c */
void rank_keys(uint32_t *ix);
void keep_orders(size_t reserve);
int put_index(int si, int st, uint32_t *ix);

/* playlist_records.c */
int read_playlist(struct playlist *pl, uint32_t pos, uint32_t end);
const uint8_t *child(uint32_t pos, uint32_t end, uint32_t min);
int playlist_limits(uint32_t *max_items);
int put_desktop_playlist(const struct playlist *pl);
int put_master(const struct playlist *pl, uint32_t *ix);
int put_deferred_playlist(const struct playlist *pl);
int put_playlist(const struct playlist *master, const struct playlist_source *pl);

/* playlists.c */
int managed_playlist(uint32_t tag);
int is_m3u(const char *n);
int compare_playlist_paths(const void *a, const void *b);
int add_playlist(const de_t *e, int ext);
int folder_playlist(const char **members, int count, int explicit_count);
int match_playlists(void);
int resolve_playlists(void);

/* m3u.c */
int read_m3u(struct playlist_source *pl, struct playlist_reader *r);

/* serialize.c */
int trk_id_cmp(const void *a, const void *b);
int aid_map_cmp(const void *a, const void *b);
int emit_db_body(uint32_t *ix, const uint8_t *al_used);

/* readback.c */
int verify_stream(const char *path, uint32_t expected_len, const uint8_t *fwid, uint8_t *image,
                  uint32_t chunk);

/* recovery.c */
void empty_library(void);
int restore_library(void);

int install_library(int fresh);

#ifdef __cplusplus
}
#endif

#endif /* FOLDER_SYNC_LIBSYNC_INTERNAL_H */
