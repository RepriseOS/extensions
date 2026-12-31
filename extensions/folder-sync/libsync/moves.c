/* SPDX-License-Identifier: GPL-3.0-only */
/* Adapted from aurelian-th/ipod-things Folder Sync for RepriseOS, 2026-12-14. */

#include "internal.h"

static int tag_eq(const struct track *t, uint32_t type, const uint8_t *v, int n, uint8_t *u16)
{
    const uint8_t *s;
    uint32_t sn, w;
    int have = mhod_find(t->m, t->ml, type, &s, &sn);

    if (v == NULL || !n) {
        return !have || !sn;
    }
    if (!have) {
        return 0;
    }

    w = u8to16(v, n, NULL, 0);
    if (w > 4 * PATHMAX - 2 || w != sn) {
        return 0;
    }

    u8to16(v, n, u16, 0);
    return !memcmp(u16, s, sn);
}

static int by_size(const void *a, const void *b)
{
    uint32_t x = ls_state.old_tracks[*(const int *)a].info->bytes,
             y = ls_state.old_tracks[*(const int *)b].info->bytes;
    return (x > y) - (x < y);
}

static int same_basename(const struct track *t, const uint16_t *name, int length, uint16_t *scratch)
{
    const uint8_t *data;
    uint32_t bytes;
    int end, start;

    if (!mhod_find(t->m, t->ml, 2, &data, &bytes) || bytes > 4 * PATHMAX - 2) {
        return 0;
    }

    end = loc_key(data, bytes, scratch);
    start = end;

    while (start > 0 && scratch[start - 1] != ':') {
        --start;
    }
    return end - start == length && u16ieq(scratch + start, name, length);
}

static int reads_fully(const char *path, uint32_t size)
{
    int fd = ls_open_r(path);
    if (fd < 0) {
        return 0;
    }
    while (size && !stopped()) {
        long n =
            ls_read(fd, ls_state.tagbuf, size < ls_state.tagbuf_cap ? (long)size : (long)ls_state.tagbuf_cap);
        if (n <= 0) {
            break;
        }
        size -= (uint32_t)n;
    }
    ls_close(fd);
    return !size;
}

/* 1 with the media's fields, 0 for a file that is no media, -1 when the disk
 * or a decoder that is off keeps that open. */
static int read_candidate(const char *path, uint32_t size, struct audio_info *ai, struct tags *tg)
{
    for (int i = 0; i < 2; i++) {
        ls_state.no_decoder = 0;
        if (read_audio(path, ai, tg, 0) >= 0) {
            return 1;
        }
        if (ls_state.no_decoder || !reads_fully(path, size)) {
            return -1;
        }
    }
    return 0;
}

/* A move keeps its format, byte count and samples. Without a count it keeps its duration and sample rate.
 * Never transfer history to an arbitrary copy when multiple missing tracks match. */
int match_renames(void)
{
    int nnew = 0, nrem = 0, *rem, i, f;
    uint16_t *kb, *kb2;
    uint8_t *u16;
    size_t tsave = ls_state.scratch_used;

    for (f = 0; f < ls_state.file_count; ++f) {
        if (ls_state.files[f].old < 0) {
            ++nnew;
        }
    }

    for (i = 0; i < ls_state.old_count; ++i) {
        if (ls_state.old_tracks[i].ours && !ls_state.old_tracks[i].used) {
            ++nrem;
        }
    }
    if (!nnew || !nrem) {
        return 0;
    }

    TNEW(rem, nrem * sizeof(*rem));
    nrem = 0;

    for (i = 0; i < ls_state.old_count; ++i) {
        if (ls_state.old_tracks[i].ours && !ls_state.old_tracks[i].used) {
            rem[nrem++] = i;
        }
    }

    ls_qsort(rem, nrem, sizeof(*rem), by_size);
    TNEW(u16, 4 * PATHMAX);
    TNEW(kb, 4 * PATHMAX);
    TNEW(kb2, 4 * PATHMAX);

    for (f = 0; f < ls_state.file_count; ++f) {
        struct tags tg;
        struct audio_info ai;
        const uint8_t *title;
        const char *base;
        int titlen, fromname, bn, kn;
        int lo, hi;
        int match, best;

        if (ls_state.files[f].old >= 0 || ls_state.files[f].video) {
            continue; /* a moved video is added again */
        }

        lo = 0;
        hi = nrem;
        while (lo < hi) {
            int mid = (lo + hi) / 2;
            if (ls_state.old_tracks[rem[mid]].info->bytes < ls_state.files[f].size) {
                lo = mid + 1;
            } else {
                hi = mid;
            }
        }
        if (lo == nrem || ls_state.old_tracks[rem[lo]].info->bytes != ls_state.files[f].size) {
            continue;
        }

        LS_FORMAT(ls_state.full_path, sizeof(ls_state.full_path), "%s%s", ls_state.options->root,
                  ls_state.files[f].path);
        if (stopped()) {
            return stop_sync();
        }
        int read = read_candidate(ls_state.full_path, ls_state.files[f].size, &ai, &tg);
        if (read < 0) {
            ls_state.files[f].old = -2;
        }
        if (read <= 0) {
            continue;
        }

        pick_title(&ls_state.files[f], &tg, &title, &titlen, &fromname);
        for (base = ls_state.files[f].path, bn = 0; ls_state.files[f].path[bn]; ++bn) {
            if (ls_state.files[f].path[bn] == '/') {
                base = ls_state.files[f].path + bn + 1;
            }
        }
        bn = (int)strlen(base);
        kn = loc_key(u16, u8to16((const uint8_t *)base, bn, u16, 1), kb);
        match = -1;
        best = 0;
        for (i = lo; i < nrem; ++i) {
            const struct track *t;
            int hit = 0;
            struct track candidate;
            size_t saved;

            t = &ls_state.old_tracks[rem[i]];
            if (t->info->bytes != ls_state.files[f].size) {
                break;
            }
            if (t->used || t->info->type != ai.filetype ||
                (t->info->samples && !same_samples(&ai, t->info->samples))) {
                continue;
            }
            candidate = *t;
            saved = ls_state.scratch_used;
            if (load_row(&candidate) < 0) {
                return -1;
            }
            t = &candidate;
            if (!t->info->samples && !same_length(&ai, t->h)) {
                ls_state.scratch_used = saved;
                continue;
            }
            if (same_basename(t, kb, kn, kb2)) {
                hit = 2;
            }
            if (!hit && !fromname) {
                /* Before version 3, the artist field held the track artist. */
                hit = tag_eq(t, 1, title, titlen, u16) && tag_eq(t, 3, tg.v[T_ALBUM], tg.n[T_ALBUM], u16) &&
                      (tag_eq(t, 4, tg.n[T_ALBUMARTIST] ? tg.v[T_ALBUMARTIST] : tg.v[T_ARTIST],
                              tg.n[T_ALBUMARTIST] ? tg.n[T_ALBUMARTIST] : tg.n[T_ARTIST], u16) ||
                       tag_eq(t, 4, tg.v[T_ARTIST], tg.n[T_ARTIST], u16));
            }
            ls_state.scratch_used = saved;
            if (hit > best) {
                best = hit;
                match = i;
            } else if (hit == best) {
                match = -1;
            }
        }
        if (match >= 0) {
            ls_state.old_tracks[rem[match]].used = 1;
            ls_state.files[f].old = rem[match];
            ls_state.files[f].renamed = 1;
        }
    }

    /* An unread file may be any unmatched track of its size. */
    for (f = 0; f < ls_state.file_count; ++f) {
        struct media_file *file = &ls_state.files[f];
        if (file->old != -2) {
            continue;
        }
        int kept = 0;
        for (i = 0; i < nrem; ++i) {
            struct track *track = &ls_state.old_tracks[rem[i]];
            if (track->info->bytes != file->size || (track->used && !track->deferred)) {
                continue;
            }
            if (!track->used) {
                track->used = track->deferred = 1;
                ++ls_state.result->kept;
            }
            kept = 1;
        }
        if (kept) {
            ls_diagnostic("skip unread file as large as a missing track | %s", file->path);
            ++ls_state.result->skipped;
        } else {
            file->old = -1;
        }
    }
    ls_state.scratch_used = tsave;
    return 0;
}

static int not_found(const char *path)
{
    int fd = ls_open_r(path);

    if (fd >= 0) {
        ls_close(fd);
    }
    return fd == LS_MISSING;
}

/* A library file whose absence decides what happens to the library: LS_MISSING
 * only when it is certain. */
int ls_open_known(const char *path)
{
    int fd = ls_open_r(path);
    if (fd != LS_MISSING || ls_absent(path)) {
        return fd;
    }
    ls_diagnostic("not found, but its folder does not confirm it | %s", path);
    return -1;
}

int missing_file(const char *path)
{
    int fd = ls_open_known(path);
    if (fd >= 0) {
        ls_close(fd);
    }
    return fd == LS_MISSING;
}

/* FAT enumeration can end without reporting an error. Confirm apparent
 * deletions by opening the original paths before dropping their records. */
int missing_track(const struct track *track, const char *moved_to)
{
    const uint8_t *s;
    uint32_t n;
    size_t root, pos;
    int paired;

    if (location(track, &s, &n) <= 0 || (n & 1)) {
        return 0;
    }

    root = strlen(ls_state.options->root);
    pos = root;
    if (root >= sizeof(ls_state.full_path)) {
        return 0;
    }

    memcpy(ls_state.full_path, ls_state.options->root, root);
    paired = 0;

    for (uint32_t i = 0; i < n; i += 2) {
        uint32_t c = read_le16(s + i);

        if (!c || pos + 6 >= sizeof(ls_state.full_path)) {
            return 0;
        }
        if (c >= 0xd800 && c <= 0xdfff) {
            uint32_t low;

            if (c > 0xdbff || i + 4 > n) {
                return 0;
            }
            low = read_le16(s + i + 2);
            if (low < 0xdc00 || low > 0xdfff) {
                return 0;
            }

            /* Check the spelling returned by the native directory iterator
             * as well as standard UTF-8 before confirming a deletion. */
            for (int j = 0; j < 2; ++j) {
                uint32_t unit = j ? low : c;
                ls_state.full_path[pos++] = (char)0xed;
                ls_state.full_path[pos++] = (char)(0x80 | ((unit >> 6) & 63));
                ls_state.full_path[pos++] = (char)(0x80 | (unit & 63));
            }
            paired = 1;
            i += 2;
        } else {
            pos += utf8_encode((uint8_t *)ls_state.full_path + pos, c == ':' ? '/' : c);
        }
    }

    ls_state.full_path[pos] = 0;
    if (paired) {
        memcpy(ls_state.relative_path, ls_state.options->root, root);
        utf8_clean(ls_state.relative_path + root, sizeof(ls_state.relative_path) - root,
                   ls_state.full_path + root, pos - root);
    }
    if (moved_to != NULL) {
        const char *original = ls_state.full_path + root;
        size_t left = pos - root, right = strlen(moved_to);

        while (left && right) {
            uint32_t a, b;
            unsigned x = utf8_next((const uint8_t *)original, left, &a);
            unsigned y = utf8_next((const uint8_t *)moved_to, right, &b);
            if (lowercase(a) != lowercase(b)) {
                break;
            }
            original += x;
            moved_to += y;
            left -= x;
            right -= y;
        }
        if (!left && !right) {
            return 1; /* FAT case-only rename */
        }
    }
    if (not_found(ls_state.full_path) && (!paired || not_found(ls_state.relative_path))) {
        return 1;
    }

    ls_diagnostic("cannot confirm deletion | %s", ls_state.full_path);
    return 0;
}
