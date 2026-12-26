/* SPDX-License-Identifier: GPL-3.0-only */
/* Adapted from aurelian-th/ipod-things Folder Sync for RepriseOS, 2026-12-14. */

#include "internal.h"

int trk_id_cmp(const void *a, const void *b)
{
    uint32_t x = ((const struct track *)a)->id, y = ((const struct track *)b)->id;
    return (x > y) - (x < y);
}

int aid_map_cmp(const void *a, const void *b)
{
    const struct aid_map *x = a, *y = b;

    if (x->id != y->id) {
        return x->id < y->id ? -1 : 1;
    }
    return (x->idx > y->idx) - (x->idx < y->idx);
}

static void emit_header(void)
{
    uint32_t mhbd_hl = read_le32(ls_state.header + 4);
    uint8_t mh0[0x6c];

    if (ls_state.o_mode == O_MEASURE) {
        emit_bytes(NULL, mhbd_hl);
        return;
    }

    memcpy(mh0, ls_state.header, 0x6c);
    write_le16(mh0 + 0x30, 1);
    if (ls_state.o_mode == O_WRITE && !ls_state.unsigned_db) {
        memcpy(mh0 + 0x58, ls_state.o_hash, 20);
    } else {
        memset(mh0 + 0x58, 0, 20);
    }

    emit_bytes(mh0, 0x6c);
    if (mhbd_hl >= 0xa0) {
        /* Classic uses HASH58. An optional HASH72 covers the old image only. */
        copy_db(0x6c, 6);
        emit_bytes(NULL, 46);
        copy_db(0xa0, mhbd_hl - 0xa0);
    } else if (mhbd_hl > 0x6c) {
        copy_db(0x6c, mhbd_hl - 0x6c);
    }
}

static void update_import_prefix(uint8_t *prefix, const struct imported *info)
{
    write_le16(prefix + LS_MARK + 6, info->flags);
    write_le32(prefix + LS_MARK + 12, info->stamp);
    if (!info->art_changed) {
        return;
    }

    write_le32(prefix + 0x160, info->art);
    write_le16(prefix + 0x7c, info->art ? 1 : 0);
    write_le32(prefix + 0x80, info->art_size);
    prefix[0xa4] = info->art ? 1 : 2;
}

/* Patch only the changed prefix and stream the remaining track bytes. */
static int emit_track(const struct track *track)
{
    uint8_t prefix[LS_MARK + 16];
    uint32_t bytes = track->hl + track->ml;
    uint32_t n = 0;

    if (ls_state.o_mode == O_MEASURE) {
        emit_bytes(NULL, bytes);
        return 0;
    }
    if (track->info != NULL) {
        n = sizeof(prefix);
    } else if (track->counts != NULL) {
        n = 0xb4;
    }
    if (n) {
        if (track->h != NULL) {
            memcpy(prefix, track->h, n);
        } else if (db_copy(track->offset, prefix, n) < 0) {
            return -1;
        }
        if (track->counts != NULL) {
            apply_counts(prefix, track->counts);
        }
        if (track->info != NULL) {
            update_import_prefix(prefix, track->info);
        }
        emit_bytes(prefix, n);
    }
    if (track->h != NULL) {
        emit_bytes(track->h + n, bytes - n);
    } else {
        copy_db(track->offset + n, bytes - n);
    }

    return 0;
}

static int emit_tracks(void)
{
    emit_bytes("mhlt", 4);
    emit_u32(92);
    emit_u32(ls_state.track_count);
    emit_bytes(NULL, 80);

    for (int t = 0; t < ls_state.track_count; ++t) {
        if (emit_track(&ls_state.tracks[t]) < 0) {
            return -1;
        }
    }

    return 0;
}

static void emit_albums(const struct section *section, const uint8_t *al_used)
{
    uint32_t lstart = ls_state.output_pos, n = 0;

    if (section != NULL) {
        copy_db(section->body, section->list);
    } else {
        emit_bytes("mhla", 4);
        emit_u32(0x5c);
        emit_u32(0);
        emit_bytes(NULL, 0x5c - 12);
    }

    for (int a = 0; a < ls_state.album_count; ++a) {
        if (al_used[a]) {
            put_album(&ls_state.albums[a]);
            ++n;
        }
    }

    patch_u32(lstart + 8, n);
}

static int is_deferred_playlist(uint64_t id)
{
    for (int i = 0; i < ls_state.playlist_count; ++i) {
        if (ls_state.playlists[i].deferred && ls_state.playlists[i].id == id) {
            return 1;
        }
    }

    return 0;
}

/* Preserve desktop and deferred entries before appending resolved playlists. */
static int emit_playlists(const struct section *section, uint32_t *ix)
{
    uint32_t pos = section->body + section->list, kept = 0, lstart = ls_state.output_pos;
    struct playlist master = {0};

    ls_state.next_item = ls_state.item_base;
    copy_db(section->body, section->list);

    for (uint32_t i = 0; i < section->count; ++i) {
        struct playlist pl;

        if (read_playlist(&pl, pos, section->body + section->bl) < 0) {
            return -1;
        }

        pos += pl.len;
        if (pl.header[20] == 1) {
            if (put_master(&pl, ix) < 0) {
                return -1;
            }
            master = pl;
        } else if (managed_playlist(read_le32(pl.header + 32))) {
            if (!is_deferred_playlist(read_le64(pl.header + 28))) {
                continue;
            }
            if (put_deferred_playlist(&pl) < 0) {
                return -1;
            }
        } else if (put_desktop_playlist(&pl) < 0) {
            return -1;
        }

        ++kept;
    }

    for (int i = 0; master.len && i < ls_state.playlist_count; ++i) {
        if (ls_state.playlists[i].deferred) {
            continue;
        }
        if (put_playlist(&master, &ls_state.playlists[i]) < 0) {
            return -1;
        }

        ++kept;
    }

    patch_u32(lstart + 8, kept);
    return 0;
}

int emit_db_body(uint32_t *ix, const uint8_t *al_used)
{
    ls_state.output_pos = 0;
    ls_state.fixup_index = 0;
    emit_header();

    for (int i = 0; i < ls_state.section_count; ++i) {
        const struct section *section = &ls_state.sections[i];
        uint32_t start = ls_state.output_pos;
        copy_db(section->offset, section->hl);
        switch (section->type) {
        case 1:
            if (emit_tracks() < 0) {
                return -1;
            }
            break;
        case 2:
        case 3:
            if (emit_playlists(section, ix) < 0) {
                return -1;
            }
            break;
        case 4:
            emit_albums(section, al_used);
            break;
        default:
            copy_db(section->body, section->bl);
            break;
        }

        patch_u32(start + 8, ls_state.output_pos - start);
        if (ls_state.output_error) {
            return -1;
        }
    }
    if (ls_state.album_section < 0 && ls_state.album_count > 0) {
        uint32_t start = ls_state.output_pos;
        emit_bytes("mhsd", 4);
        emit_u32(0x60);
        emit_u32(0);
        emit_u32(4);
        emit_bytes(NULL, 0x60 - 16);
        emit_albums(NULL, al_used);
        patch_u32(start + 8, ls_state.output_pos - start);
        patch_u32(20, (uint32_t)(ls_state.section_count + 1));
    }

    patch_u32(8, ls_state.output_pos);
    return ls_state.output_error ? -1 : 0;
}
