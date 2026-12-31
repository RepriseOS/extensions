/* SPDX-License-Identifier: GPL-3.0-only */
/* Adapted from aurelian-th/ipod-things Folder Sync for RepriseOS, 2026-12-14. */

#include "internal.h"
#include "osos-2.0.5.h"

/* Compose combining marks so decomposed filenames match the database. */
int loc_key(const uint8_t *u16, uint32_t bytes, uint16_t *out)
{
    int units = 0;

    for (uint32_t i = 0; i + 1 < bytes; i += 2) {
        uint16_t ch = read_le16(u16 + i);
        uint32_t composed = 0;

        if (units && ch >= 0x300 && ch <= 0x36f) {
            composed = Unicode_ComposePair(out[units - 1], ch);
        }

        if (composed) {
            out[units - 1] = (uint16_t)composed;
        } else {
            out[units++] = ch;
        }
    }

    return units;
}

int u16ieq(const uint16_t *a, const uint16_t *b, int n)
{
    for (int i = 0; i < n; ++i) {
        if (lowercase(a[i]) != lowercase(b[i])) {
            return 0;
        }
    }

    return 1;
}

static uint32_t key_hash(const uint16_t *k, int n, int fold)
{
    uint32_t h = 2166136261u;

    for (int i = 0; i < n; ++i) {
        h ^= fold ? lowercase(k[i]) : k[i];
        h *= 16777619u;
    }
    return h;
}

int path_key(const char *path, uint16_t *key)
{
    uint8_t *raw = (uint8_t *)key;
    return loc_key(raw, u8to16((const uint8_t *)path, strlen(path), raw, 1), key);
}

static int track_key(const struct track *t, uint16_t *key)
{
    const uint8_t *s;
    uint32_t n;
    size_t saved;
    int found, len;

    if (t->info != NULL && t->info->path != NULL) {
        return path_key(t->info->path, key);
    }

    saved = ls_state.scratch_used;
    found = location(t, &s, &n);
    len = found > 0 && n <= 4 * PATHMAX ? loc_key(s, n, key) : 0;
    ls_state.scratch_used = saved;
    return found < 0 ? -1 : len;
}

int index_track_paths(struct path_index *idx, const struct track *tracks, int count)
{
    uint32_t cap = 64;

    while (cap < 2 * (uint32_t)count + 2) {
        cap <<= 1;
    }

    idx->mask = cap - 1;
    idx->tracks = tracks;
    TNEW(idx->table, cap * sizeof(*idx->table));
    TNEW(idx->key, 4 * PATHMAX);
    TNEW(idx->other, 4 * PATHMAX);

    for (uint32_t j = 0; j < cap; ++j) {
        idx->table[j] = -1;
    }

    for (int i = 0; i < count; ++i) {
        int n = tracks != NULL ? track_key(&tracks[i], idx->key) : path_key(ls_state.files[i].path, idx->key);
        uint32_t h;

        if (n < 0) {
            return -1;
        }
        if (!n) {
            continue;
        }

        h = key_hash(idx->key, n, idx->tracks != NULL || ls_state.fat_names) & idx->mask;
        while (idx->table[h] >= 0) {
            h = (h + 1) & idx->mask;
        }
        idx->table[h] = i;
    }

    return 0;
}

static int find_path(struct path_index *idx, int n, int fold, int *found)
{
    int folded = -1;

    for (uint32_t h = key_hash(idx->key, n, idx->tracks != NULL || ls_state.fat_names) & idx->mask;
         idx->table[h] >= 0; h = (h + 1) & idx->mask) {
        int i = idx->table[h];
        int len;

        if (idx->tracks == NULL && ls_state.files[i].old != -1) {
            continue;
        }

        len = idx->tracks != NULL ? track_key(&idx->tracks[i], idx->other)
                                  : path_key(ls_state.files[i].path, idx->other);
        if (len < 0) {
            return -1;
        }
        if (len == n && !memcmp(idx->key, idx->other, n * 2)) {
            *found = i;
            return 0;
        }
        if (fold && len == n && u16ieq(idx->key, idx->other, n)) {
            folded = folded == -1 ? i : -2;
        }
    }

    *found = folded >= 0 ? folded : -1;
    return 0;
}

/* Resolve a playlist reference, preferring the exact spelling. */
int lookup_path(struct path_index *idx, int n, int *found)
{
    return find_path(idx, n, 1, found);
}

static void report_unmatched(const uint16_t *key, int n)
{
    size_t pos;

    if (!root_matches((const uint8_t *)key, 2 * n, ":music:") &&
        !root_matches((const uint8_t *)key, 2 * n, ":playlists:")) {
        return;
    }
    if (++ls_state.result->unmatched_desktop > 20) {
        return;
    }

    pos = 0;

    for (int j = 0; j < n && pos + 4 < sizeof(ls_state.full_path); ++j) {
        uint32_t cp = key[j];

        if (cp >= 0xd800 && cp <= 0xdbff && j + 1 < n && key[j + 1] >= 0xdc00 && key[j + 1] <= 0xdfff) {
            cp = 0x10000 + ((cp - 0xd800) << 10) + key[++j] - 0xdc00;
        }
        pos += utf8_encode((uint8_t *)ls_state.full_path + pos, cp == ':' ? '/' : cp);
    }

    ls_state.full_path[pos] = 0;
    ls_diagnostic("unmarked track absent from scan | %s", ls_state.full_path);
}

int match_files(void)
{
    size_t saved;
    struct path_index idx;

    if (!ls_state.file_count || !ls_state.old_count) {
        return 0;
    }

    saved = ls_state.scratch_used;

    if (index_track_paths(&idx, NULL, ls_state.file_count) < 0) {
        return -1;
    }

    for (int i = 0; i < ls_state.old_count; ++i) {
        struct track *track = &ls_state.old_tracks[i];
        int f, n = track_key(track, idx.key);
        /* Managed case changes go through move detection to update the stored spelling. */
        int fold = ls_state.fat_names && !track->ours;

        if (n < 0 || find_path(&idx, n, fold, &f) < 0) {
            return -1;
        }
        if (f < 0) {
            if (!track->ours) {
                report_unmatched(idx.key, n);
            }
            continue;
        }

        ls_state.files[f].old = track->ours ? i : -2;
        track->used = 1;
    }

    ls_state.scratch_used = saved;
    return 0;
}

/* Keep inaccessible subtrees out of both move detection and deletion. */
int retain_unreadable(void)
{
    size_t saved;
    uint16_t *key;

    if (ls_state.unreadable == NULL) {
        return 0;
    }

    saved = ls_state.scratch_used;

    TNEW(key, 4 * PATHMAX);

    for (int i = 0; i < ls_state.old_count; ++i) {
        int n;

        if (!ls_state.old_tracks[i].ours || ls_state.old_tracks[i].used) {
            continue;
        }

        n = track_key(&ls_state.old_tracks[i], key);
        if (n <= 0) {
            return fail("cannot verify existing path");
        }

        for (struct unreadable *d = ls_state.unreadable; d != NULL; d = d->next) {
            if (n <= d->units || key[d->units] != ':' || !u16ieq(key, d->key, d->units)) {
                continue;
            }
            ls_state.old_tracks[i].used = ls_state.old_tracks[i].deferred = 1;
            ++ls_state.result->kept;
            break;
        }
    }

    ls_state.scratch_used = saved;
    return 0;
}
