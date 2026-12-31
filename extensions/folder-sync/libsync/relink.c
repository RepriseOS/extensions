/* SPDX-License-Identifier: GPL-3.0-only */

#include "internal.h"

/* A new file indexed by size and normalized filename. */
struct destination {
    uint32_t hash;
    int file;
    int source; /* Previous row index, -1 unknown, -2 ambiguous */
};

static int compare_destinations(const void *left, const void *right)
{
    const struct destination *a = left, *b = right;
    return (a->hash > b->hash) - (a->hash < b->hash);
}

static uint32_t name_hash(const uint16_t *key, int length, uint32_t size)
{
    uint32_t hash = size;

    while (length && key[length - 1] != ':') {
        hash = (hash ^ lowercase(key[--length])) * 16777619u;
    }
    return hash;
}

/* Reject ambiguous destinations, including hash collisions. */
static struct destination *unique_destination(struct destination *files, int count, uint32_t hash)
{
    int lo = 0, hi = count;

    while (lo < hi) {
        int mid = lo + (hi - lo) / 2;

        if (files[mid].hash < hash) {
            lo = mid + 1;
        } else {
            hi = mid;
        }
    }
    if (lo == count || files[lo].hash != hash || (lo + 1 < count && files[lo + 1].hash == hash)) {
        return NULL;
    }

    return files + lo;
}

/* Require the same record in the previous database, except for a cleared marker. */
static const uint8_t *previous_import(struct reader *prior, const struct track *track)
{
    uint32_t len = track->hl + track->ml;
    const uint8_t *old, *now;
    const uint32_t end = LS_MARK + 16;
    static const uint8_t cleared[12] = {0};

    if (track->ours || track->used || track->hl < end || len > WINDOW || !read_le64(track->dbid)) {
        return NULL;
    }

    old = window_at(prior, track->offset, len);
    if (old == NULL || memcmp(old + LS_MARK, "RFS1", 4) || read_le32(old + 24) == M4V_TYPE) {
        return NULL;
    }

    now = window_at(&ls_state.source, track->offset, len);
    if (now == NULL || read_le32(now + LS_MARK) ||
        (memcmp(now + LS_MARK + 4, cleared, 12) && memcmp(now + LS_MARK + 4, old + LS_MARK + 4, 12)) ||
        memcmp(now, old, LS_MARK) || memcmp(now + end, old + end, len - end)) {
        return NULL;
    }

    return is_ours(old, old + track->hl, track->ml, NULL) ? old : NULL;
}

static struct destination *find_destination(const uint8_t *header, struct destination *files, int count,
                                            uint16_t *path, uint16_t *other)
{
    const uint8_t *data;
    uint32_t bytes, hl = read_le32(header + 4), size = read_le32(header + 36);
    int end, start, n;
    struct destination *dest;

    if (!mhod_find(header + hl, read_le32(header + 8) - hl, 2, &data, &bytes) || bytes > 4 * PATHMAX) {
        return NULL;
    }
    if (!root_matches(data, bytes, ":music:") &&
        (ls_state.partial_lists || !root_matches(data, bytes, ":playlists:"))) {
        return NULL;
    }

    end = loc_key(data, bytes, path);
    dest = unique_destination(files, count, name_hash(path, end, size));
    if (dest == NULL || ls_state.files[dest->file].size != size ||
        mac_time(ls_state.files[dest->file].mtime) != read_le32(header + 32)) {
        return NULL;
    }

    start = end;

    while (start && path[start - 1] != ':') {
        --start;
    }

    n = path_key(ls_state.files[dest->file].path, other);
    if (n <= end - start || other[n - (end - start) - 1] != ':' ||
        !u16ieq(path + start, other + n - (end - start), end - start)) {
        return NULL;
    }

    return dest;
}

/* One on match, zero to keep both entries, negative on read failure. */
static int confirm_move(const struct destination *dest)
{
    struct media_file *file = &ls_state.files[dest->file];
    struct track *track = &ls_state.old_tracks[dest->source];
    struct tags tags;
    struct audio_info audio;
    const uint8_t *header;

    LS_FORMAT(ls_state.full_path, sizeof(ls_state.full_path), "%s%s", ls_state.options->root, file->path);
    if (read_audio(ls_state.full_path, &audio, &tags, 0) < 0) {
        return 0;
    }

    header = db_at(track->offset, 0xc4);
    if (header == NULL) {
        return -1;
    }
    if (!audio.v4_ns || !same_length(&audio, header) || audio.filetype != read_le32(header + 24)) {
        return 0;
    }

    file->old = dest->source;
    file->renamed = 1;
    track->ours = track->used = 1;
    return 1;
}

/* Recover moves only when the previous image proves ownership. */
int relink_moves(void)
{
    struct reader prior = {0};
    struct destination *files;
    uint16_t *path, *other;
    int count = 0;
    long bytes;
    const uint8_t *header;

    if (!ls_state.result->unmatched_desktop || ls_state.unreadable != NULL || ls_state.music_missing ||
        ls_state.partial_music) {
        return 0;
    }

    for (int i = 0; i < ls_state.file_count; ++i) {
        if (ls_state.files[i].old < 0 && !ls_state.files[i].video) {
            ++count;
        }
    }
    if (!count || ls_state.capacity - ls_state.used - ls_state.scratch_used <
                      count * sizeof(*files) + 8 * PATHMAX + WINDOW + ALIGNMENT + 8) {
        return 0;
    }

    TNEW(files, count * sizeof(*files));
    TNEW(path, 4 * PATHMAX);
    TNEW(other, 4 * PATHMAX);
    TNEW(prior.data, WINDOW + ALIGNMENT - 1);
    prior.data = aligned_buffer(prior.data);
    prior.fd = ls_open_r(ls_state.backup_path);
    if (prior.fd < 0) {
        return 0;
    }

    bytes = ls_fsize(prior.fd);
    prior.size = bytes > 0 && (unsigned long)bytes <= MAX_DB_SIZE ? bytes : 0;
    header = window_at(&prior, 0, 0x20);
    if (header == NULL || memcmp(header, "mhbd", 4) || read_le32(header + 8) != prior.size ||
        memcmp(header + 0x18, ls_state.header + 0x18, 8)) {
        ls_close(prior.fd);
        return 0;
    }

    count = 0;

    for (int i = 0; i < ls_state.file_count; ++i) {
        const struct media_file *file = &ls_state.files[i];

        if (file->old < 0 && !file->video) {
            int n = path_key(file->path, path);
            files[count++] = (struct destination){name_hash(path, n, file->size), i, -1};
        }
    }

    ls_qsort(files, count, sizeof(*files), compare_destinations);

    for (int i = 0; i < ls_state.old_count; ++i) {
        const uint8_t *old = previous_import(&prior, &ls_state.old_tracks[i]);
        struct destination *dest;

        if (old == NULL) {
            continue;
        }

        dest = find_destination(old, files, count, path, other);
        if (dest != NULL) {
            dest->source = dest->source == -1 ? i : -2;
            ls_state.old_tracks[i].own_sound_check = has_own_sound_check(old);
        }
    }

    ls_close(prior.fd);

    for (int i = 0; i < count; ++i) {
        if (files[i].source >= 0 && stopped()) {
            return stop_sync();
        }
        if (files[i].source >= 0 && confirm_move(files + i) < 0) {
            return -1;
        }
    }

    return 0;
}
