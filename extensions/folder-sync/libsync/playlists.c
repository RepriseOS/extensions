/* SPDX-License-Identifier: GPL-3.0-only */
/* Adapted from aurelian-th/ipod-things Folder Sync for RepriseOS, 2026-12-14. */

#include "internal.h"

int managed_playlist(uint32_t tag)
{
    return tag == PL_TAG || tag == PL_MUSIC;
}

static int reserve_playlist(void)
{
    struct playlist_source *next;

    if (ls_state.playlist_count < ls_state.pl_cap) {
        return 0;
    }

    ls_state.pl_cap = ls_state.pl_cap ? ls_state.pl_cap * 2 : 16;
    NEW(next, ls_state.pl_cap * sizeof(*next));
    if (ls_state.playlist_count) {
        memcpy(next, ls_state.playlists, ls_state.playlist_count * sizeof(*next));
    }

    ls_state.playlists = next;
    return 0;
}

static uint64_t playlist_id(const char *path)
{
    uint64_t h = 14695981039346656037ULL;

    for (; *path; ++path) {
        h ^= (uint8_t)*path;
        h *= 1099511628211ULL;
    }
    return (h & 0xffffffffULL) | (uint64_t)(ls_state.in_playlist_root ? PL_TAG : PL_MUSIC) << 32;
}

int is_m3u(const char *n)
{
    size_t l = strlen(n);

    if (n[0] == '.' && n[1] == '_') {
        return 0;
    }
    if (l > 4 && (n[l - 4] | 32) == '.' && (n[l - 3] | 32) == 'm' && n[l - 2] == '3' &&
        (n[l - 1] | 32) == 'u') {
        return 4;
    }
    if (l > 5 && n[l - 5] == '.' && (n[l - 4] | 32) == 'm' && n[l - 3] == '3' && (n[l - 2] | 32) == 'u' &&
        n[l - 1] == '8') {
        return 5;
    }

    return 0;
}

int compare_playlist_paths(const void *a, const void *b)
{
    const uint8_t *x = (const uint8_t *)((const struct playlist_source *)a)->path,
                  *y = (const uint8_t *)((const struct playlist_source *)b)->path;

    while (*x && *x == *y) {
        ++x;
        ++y;
    }
    return (int)*x - (int)*y;
}

/* One if registered, zero if skipped, negative on failure. */
int add_playlist(const de_t *e, int ext)
{
    size_t n, cap;
    char *path, *name;
    uint32_t stamp;

    if (ls_state.playlist_count == MAXPL) {
        ls_diagnostic("playlist limit %d | %s/%s", MAXPL, ls_state.relative_path, e->name);
        if (ls_state.in_playlist_root) {
            ls_state.partial_lists = 1;
        } else {
            ls_state.partial_music = 1;
        }
        ++ls_state.result->deferred_playlists;
        return 0;
    }
    if (reserve_playlist() < 0) {
        return -1;
    }

    n = strlen(e->name);
    cap = strlen(ls_state.relative_path) + n + 2;

    NEW(path, cap);
    NEW(name, n - ext + 1);
    LS_FORMAT(path, cap, "%s/%s", ls_state.relative_path, e->name);
    memcpy(name, e->name, n - ext);
    name[n - ext] = 0;
    /* FAT timestamps alone miss quick edits. */
    stamp = e->mtime ^ (e->size * 16777619u);
    ls_state.playlists[ls_state.playlist_count++] = (struct playlist_source){.path = path,
                                                                             .name = name,
                                                                             .nameln = (int)n - ext,
                                                                             .mtime = stamp,
                                                                             .size = e->size,
                                                                             .id = playlist_id(path)};
    return 1;
}

int folder_playlist(const char **members, int count, int explicit_count)
{
    char *path;
    size_t len;
    size_t base;
    uint32_t stamp;

    if (explicit_count) {
        struct playlist_source *pl = &ls_state.playlists[ls_state.playlist_count - 1];
        pl->members = members;
        pl->member_count = count;
        return 0;
    }
    if (ls_state.playlist_count == MAXPL) {
        if (ls_state.in_playlist_root) {
            ls_state.partial_lists = 1;
        } else {
            ls_state.partial_music = 1;
        }
        ++ls_state.result->deferred_playlists;
        ls_diagnostic("playlist limit %d | %s", MAXPL, ls_state.relative_path);
        return 0;
    }
    if (reserve_playlist() < 0) {
        return -1;
    }

    len = strlen(ls_state.relative_path);
    NEW(path, len + 1);
    memcpy(path, ls_state.relative_path, len + 1);
    base = len;

    while (base && path[base - 1] != '/') {
        --base;
    }

    stamp = 2166136261u;

    for (int i = 0; i < count; ++i) {
        stamp = (stamp ^ (uint32_t)playlist_id(members[i])) * 16777619u;
    }

    ls_state.playlists[ls_state.playlist_count++] = (struct playlist_source){.path = path,
                                                                             .name = path + base,
                                                                             .nameln = (int)(len - base),
                                                                             .mtime = stamp | 1,
                                                                             .size = count,
                                                                             .id = playlist_id(path),
                                                                             .members = members};
    ++ls_state.result->folder_playlists;
    return 0;
}

static int match_playlist(const struct playlist *pl)
{
    uint64_t id = read_le64(pl->header + 28);
    uint32_t origin = read_le32(pl->header + 32);
    uint32_t stamp = read_le32(pl->header + 24);
    int found = 0;
    int partial;

    for (int i = 0; i < ls_state.playlist_count; ++i) {
        struct playlist_source *source = &ls_state.playlists[i];

        if (source->id != id) {
            continue;
        }

        found = 1;
        source->existing = 1;
        source->ntix = pl->items;
        /* A folder fallback must track changes to the folder even
         * when the associated M3U still has no playable entries. */
        source->fallback = source->member_count && stamp == mac_time(source->mtime ^ 0x80000000u);
        source->seen = stamp && (source->fallback || stamp == mac_time(source->mtime));
    }
    if (found) {
        return 0;
    }
    if (origin == PL_MUSIC && ls_state.music_missing) {
        return fail("cannot open /Music");
    }

    partial = origin == PL_TAG ? ls_state.partial_lists : ls_state.partial_music;
    if (!partial) {
        ++ls_state.pl_changed;
        return 0;
    }

    /* Managed playlists store a path hash only. When the scan is
     * incomplete, keep unmatched IDs from that root until retry. */
    if (origin == PL_TAG) {
        ls_diagnostic("incomplete /Playlists scan, keeping playlist id=%u", (unsigned)id);
    }
    if (reserve_playlist() < 0) {
        return -1;
    }

    ls_state.playlists[ls_state.playlist_count++] = (struct playlist_source){
        .id = id, .ntix = pl->items, .existing = 1, .seen = 1, .deferred = 1, .previous = pl->pos};
    ++ls_state.result->deferred_playlists;
    return 0;
}

/* Count pending changes so a failed playlist alone won't force a database rewrite. */
int match_playlists(void)
{
    for (int s = 0; s < ls_state.section_count; ++s) {
        uint32_t pos;

        if (ls_state.sections[s].type != 3) {
            continue;
        }

        pos = ls_state.sections[s].body + ls_state.sections[s].list;
        for (uint32_t k = 0; k < ls_state.sections[s].count; ++k) {
            struct playlist pl;

            if (read_playlist(&pl, pos, ls_state.sections[s].body + ls_state.sections[s].bl) < 0) {
                return -1;
            }
            pos += pl.len;
            if (pl.header[20] == 1 || !managed_playlist(read_le32(pl.header + 32))) {
                continue;
            }
            if (match_playlist(&pl) < 0) {
                return -1;
            }
        }
    }

    for (int i = 0; i < ls_state.playlist_count; ++i) {
        if (!ls_state.playlists[i].seen) {
            ++ls_state.pl_changed;
        }
    }

    return 0;
}

/* One if identical, zero if different, negative on error. */
static int same_playlist(const struct playlist_source *pl, uint32_t pos)
{
    struct playlist old;
    uint32_t end;
    int named;

    if (read_playlist(&old, pos, ls_state.source.size) < 0) {
        return -1;
    }
    if (old.items != (uint32_t)pl->ntix) {
        return 0;
    }

    end = pos + old.len;
    pos += old.hl;
    named = 0;

    for (uint32_t i = 0; i < old.metadata; ++i) {
        const uint8_t *h = child(pos, end, 16);
        uint32_t len;

        if (h == NULL) {
            return fail("playlist metadata bad");
        }

        len = read_le32(h + 8);
        if (read_le32(h + 12) == 1) {
            uint8_t name[40 + 2 * 256];
            uint32_t bytes = put_mhod(name, 1, (const uint8_t *)pl->name, pl->nameln, 0) - name;
            if (len != bytes) {
                return 0;
            }
            h = db_at(pos, bytes);
            if (h == NULL) {
                return -1;
            }
            if (memcmp(h + 40, name + 40, bytes - 40)) {
                return 0;
            }
            named = 1;
        }
        pos += len;
    }

    for (uint32_t i = 0; i < old.items; ++i) {
        const uint8_t *h = child(pos, end, 28);

        if (h == NULL) {
            return fail("playlist item bad");
        }
        if (read_le32(h + 24) != ls_state.tracks[pl->tix[i]].id) {
            return 0;
        }

        pos += read_le32(h + 8);
    }
    return named;
}

/* Moving /Playlists into Music may add wrapper folders. A path suffix
 * alone cannot distinguish unrelated mixes with the same filename. */
static int reconcile_moved_list(const struct playlist_source *pl)
{
    static const char prefix[] = "/MUSIC/PLAYLISTS/";
    const char *suffix;

    if (!ls_state.partial_lists || pl->existing || !pl->ntix ||
        !key_is((const uint8_t *)pl->path, sizeof(prefix) - 1, prefix)) {
        return 0;
    }

    suffix = pl->path + sizeof(prefix) - 1;

    while (*suffix) {
        uint64_t old;

        LS_FORMAT(ls_state.full_path, sizeof(ls_state.full_path), "/Playlists/%s", suffix);
        old = ((uint64_t)PL_TAG << 32) | (uint32_t)playlist_id(ls_state.full_path);
        for (int j = ls_state.playlist_count - 1; j >= 0 && ls_state.playlists[j].path == NULL; --j) {
            int same;

            if (ls_state.playlists[j].id != old) {
                continue;
            }
            same = same_playlist(pl, ls_state.playlists[j].previous);
            if (same <= 0) {
                return same;
            }
            ls_diagnostic("moved playlist | %s", pl->path);
            ls_state.playlists[j] = ls_state.playlists[--ls_state.playlist_count];
            --ls_state.result->deferred_playlists;
            --ls_state.result->playlists;
            return 0;
        }

        while (*suffix && *suffix != '/') {
            ++suffix;
        }
        if (*suffix) {
            ++suffix;
        }
    }

    return 0;
}

static int resolve_m3u(struct playlist_source *pl, struct playlist_reader *r)
{
    size_t saved = ls_state.scratch_used;
    uint32_t count = pl->size / 2 + 1;
    int rc;

    if (count > PL_ITEMS) {
        count = PL_ITEMS;
    }

    TNEW(r->items, count * sizeof(*r->items));
    rc = read_m3u(pl, r);
    ls_state.scratch_used = saved;
    if (rc <= 0) {
        return rc;
    }

    pl->deferred = 1;
    ++ls_state.result->deferred_playlists;
    if (!pl->existing) {
        --ls_state.result->playlists;
    }
    if (!pl->seen) {
        --ls_state.pl_changed;
    }

    return 0;
}

static int resolve_folder(struct playlist_source *pl, struct path_index *idx)
{
    uint32_t count = pl->member_count ? pl->member_count : pl->size;

    pl->ntix = 0;
    NEW(pl->tix, count * sizeof(*pl->tix));

    for (uint32_t j = 0; j < count; ++j) {
        int track;

        if (lookup_path(idx, path_key(pl->members[j], idx->key), &track) < 0) {
            return -1;
        }
        if (track >= 0) {
            pl->tix[pl->ntix++] = track;
        } else {
            ++ls_state.result->unmatched;
        }
    }

    ls_diagnostic("folder playlist %s tracks=%d/%u", pl->path, pl->ntix, count);
    return 0;
}

int resolve_playlists(void)
{
    struct path_index idx;
    struct playlist_reader *r;
    size_t tsave = ls_state.scratch_used;

    if (!ls_state.playlist_count) {
        return 0;
    }
    if (index_track_paths(&idx, ls_state.tracks, ls_state.track_count) < 0) {
        return -1;
    }

    TNEW(r, sizeof(*r));
    r->idx = &idx;

    for (int i = 0; i < ls_state.playlist_count; ++i) {
        struct playlist_source *pl;

        if (ls_state.playlists[i].deferred) {
            continue;
        }

        pl = &ls_state.playlists[i];
        if (pl->members == NULL || pl->member_count) {
            if (resolve_m3u(pl, r) < 0) {
                return -1;
            }
            if (pl->deferred) {
                continue;
            }
        }
        if (pl->members != NULL && resolve_folder(pl, &idx) < 0) {
            return -1;
        }
        if (reconcile_moved_list(pl) < 0) {
            return -1;
        }
    }

    ls_state.scratch_used = tsave;
    return 0;
}
