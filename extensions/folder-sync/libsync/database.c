/* SPDX-License-Identifier: GPL-3.0-only */
/* Adapted from aurelian-th/ipod-things Folder Sync for RepriseOS, 2026-12-14. */

#include "internal.h"

int mhod_find(const uint8_t *m, uint32_t ml, uint32_t type, const uint8_t **s, uint32_t *n)
{
    uint32_t o = 0;

    while (o + 40 <= ml) {
        uint32_t l = read_le32(m + o + 8);

        if (l < 24 || l > ml - o) {
            break;
        }
        if (read_le32(m + o + 12) == type) {
            uint32_t sl = read_le32(m + o + 28);
            if (l < 40 || sl > l - 40 || (sl & 1)) {
                break;
            }
            *s = m + o + 40;
            *n = sl;
            return 1;
        }

        o += l;
    }

    *s = NULL;
    *n = 0;
    return 0;
}

int root_matches(const uint8_t *s, uint32_t n, const char *root)
{
    for (uint32_t i = 0; root[i]; ++i) {
        uint32_t c;

        if (2 * i + 2 > n) {
            return 0;
        }

        c = read_le16(s + 2 * i);
        if (c >= 'A' && c <= 'Z') {
            c += 32;
        }
        if (c != (uint8_t)root[i]) {
            return 0;
        }
    }

    return 1;
}

int is_ours(const uint8_t *h, const uint8_t *m, uint32_t ml, uint8_t *in_playlists)
{
    const uint8_t *s;
    uint32_t n;
    int lists;

    if (read_le32(h + 4) < LS_MARK + 16 || memcmp(h + LS_MARK, "RFS1", 4) || !mhod_find(m, ml, 2, &s, &n)) {
        return 0;
    }

    lists = root_matches(s, n, ":playlists:");
    if (in_playlists != NULL) {
        *in_playlists = lists;
    }
    return lists || root_matches(s, n, ":music:") || root_matches(s, n, ":tv shows:");
}

/* Borrow bytes until the next access to this reader. */
const uint8_t *db_at(uint32_t pos, uint32_t n)
{
    struct reader *r = pos & STAGED_ROW ? &ls_state.rows : &ls_state.source;
    const uint8_t *p = window_at(r, pos & ~STAGED_ROW, n);

    if (p == NULL) {
        fail(r == &ls_state.rows ? "cannot read temporary tracks" : "cannot read iTunesDB");
    }
    return p;
}

int db_copy(uint32_t pos, void *dest, uint32_t n)
{
    struct reader *r = pos & STAGED_ROW ? &ls_state.rows : &ls_state.source;

    if (!read_range(r, pos & ~STAGED_ROW, dest, n)) {
        return fail(r == &ls_state.rows ? "cannot read temporary tracks" : "cannot read iTunesDB");
    }
    return 0;
}

/* One for a match, zero to copy or -1 on read failure. */
static int same_string(const struct key *previous, int index, uint32_t offset, uint32_t length)
{
    const uint8_t *data;

    if (previous == NULL || !length || previous->n[index] != length || length > WINDOW - READ_BLOCK) {
        return 0;
    }

    data = db_at(offset, length);
    if (data == NULL) {
        return -1;
    }
    return !memcmp(data, previous->s[index], length);
}

/* Keep only fields needed by the current pass. Unknown metadata stays on disk. */
int disk_strings(uint32_t pos, uint32_t bytes, const uint32_t *types, int count, const uint8_t **strings,
                 uint32_t *lengths, int temp, const struct key *previous)
{
    memset(strings, 0, count * sizeof(*strings));
    memset(lengths, 0, count * sizeof(*lengths));

    while (bytes >= 40) {
        const uint8_t *h = db_at(pos, 40);
        uint32_t len, type, n;

        if (h == NULL) {
            return -1;
        }

        len = read_le32(h + 8);
        type = read_le32(h + 12);
        n = read_le32(h + 28);
        if (len < 24 || len > bytes) {
            break;
        }

        for (int i = 0; i < count; ++i) {
            uint8_t *value;
            int same;

            if (types[i] != type || strings[i] != NULL || len < 40 || n > len - 40 || (n & 1)) {
                continue;
            }

            /* Adjacent tracks often share the album, artist, genre and composer. */
            same = same_string(previous, i, pos + 40, n);
            if (same < 0) {
                return -1;
            }
            if (same) {
                strings[i] = previous->s[i];
                lengths[i] = n;
                break;
            }
            value = temp ? alloc_scratch(n + 2) : alloc_persistent(n + 2);
            if (value == NULL) {
                return no_memory();
            }
            if (db_copy(pos + 40, value, n) < 0) {
                return -1;
            }
            strings[i] = value;
            lengths[i] = n;
            if (count == 1) {
                return 0;
            }
        }
        pos += len;
        bytes -= len;
    }

    return 0;
}

/* One if found, zero if absent, negative on read failure. */
int location(const struct track *t, const uint8_t **s, uint32_t *n)
{
    if (t->h != NULL) {
        return mhod_find(t->m, t->ml, 2, s, n);
    }

    const uint32_t type = 2;

    if (disk_strings(t->offset + t->hl, t->ml, &type, 1, s, n, 1, NULL) < 0) {
        return -1;
    }
    return *s != NULL;
}

static int describe_row(struct track *t)
{
    const uint8_t *h = t->h;

    NEW(t->info, sizeof(*t->info));
    *t->info = (struct imported){.samples = read_le64(h + 0xbc),
                                 .type = read_le32(h + 24),
                                 .bytes = read_le32(h + 36),
                                 .mtime = read_le32(h + 32),
                                 .art = read_le32(h + 0x160),
                                 .art_size = read_le32(h + 0x80),
                                 .stamp = read_le32(h + LS_MARK + 12),
                                 .flags = read_le16(h + LS_MARK + 6),
                                 .rebuild = needs_rebuild(t)};
    t->own_sound_check = has_own_sound_check(h);
    t->ours = 1;
    return 0;
}

/* Materialize at most one old row in temporary space for comparison or editing. */
int load_row(struct track *t)
{
    TNEW(t->h, t->hl + t->ml);
    if (db_copy(t->offset, t->h, t->hl + t->ml) < 0) {
        return -1;
    }

    t->m = t->h + t->hl;
    return 0;
}

static int flush_rows(void)
{
    for (uint32_t off = 0; off < ls_state.buffered;) {
        long n = ls_write(ls_state.rows.fd, ls_state.rows.data + off, ls_state.buffered - off);

        if (n <= 0) {
            return fail("cannot write temporary tracks");
        }

        off += n;
    }

    ls_state.buffered = 0;
    return 0;
}

int save_row(struct track *t, uint8_t *h)
{
    uint32_t len = read_le32(h + 8);

    *t = (struct track){
        .id = read_le32(h + 16), .album = read_le32(h + 0x120), .hl = read_le32(h + 4), .h = h};
    t->ml = len - t->hl;
    t->m = h + t->hl;
    memcpy(t->dbid, h + 0x70, 8);
    if (describe_row(t) < 0) {
        return -1;
    }
    if (ls_state.stage_rows) {
        if (len > MAX_DB_SIZE - ls_state.rows.size) {
            return fail("new iTunesDB too large");
        }
        if (ls_state.rows.fd < 0) {
            uint8_t *buf;
            NEW(buf, WINDOW + ALIGNMENT - 1);
            ls_state.rows.data = aligned_buffer(buf);
            ls_state.rows.fd = ls_open_w(ls_state.row_path);
            if (ls_state.rows.fd < 0) {
                return fail("cannot stage temporary tracks");
            }
            sha1_init(&ls_state.row_hash);
        }
        t->offset = STAGED_ROW | ls_state.rows.size;
        t->h = NULL;
        t->m = NULL;
        ls_state.rows.size += len;
        sha1_upd(&ls_state.row_hash, h, len);
        while (len) {
            uint32_t part = WINDOW - ls_state.buffered;
            if (part > len) {
                part = len;
            }
            memcpy(ls_state.rows.data + ls_state.buffered, h, part);
            ls_state.buffered += part;
            h += part;
            len -= part;
            if (ls_state.buffered == WINDOW && flush_rows() < 0) {
                return -1;
            }
        }
    }

    ++ls_state.track_count;
    return 1;
}

int reopen_rows(void)
{
    uint8_t expected[20], actual[20];

    if (ls_state.rows.fd < 0) {
        return 0;
    }
    if (flush_rows() < 0) {
        return -1;
    }

    sha1_fin(&ls_state.row_hash, expected);

    for (unsigned chunk = WINDOW;; chunk = RETRY_BYTES) {
        int rc = ls_close(ls_state.rows.fd);
        ls_state.rows.fd = -1;
        if (rc || flush_for_readback()) {
            return fail("cannot flush temporary tracks");
        }

        ls_state.rows.fd = ls_open_r(ls_state.row_path);
        if (ls_state.rows.fd < 0 || ls_fsize(ls_state.rows.fd) != (long)ls_state.rows.size) {
            return fail("cannot reopen temporary tracks");
        }

        sha1_init(&ls_state.row_hash);
        for (uint32_t pos = 0; pos < ls_state.rows.size; pos += chunk) {
            uint32_t n = ls_state.rows.size - pos;
            if (n > chunk) {
                n = chunk;
            }
            if (ls_read(ls_state.rows.fd, ls_state.rows.data, n) != (long)n) {
                return fail("cannot read temporary tracks");
            }
            sha1_upd(&ls_state.row_hash, ls_state.rows.data, n);
        }
        sha1_fin(&ls_state.row_hash, actual);
        if (!memcmp(expected, actual, 20)) {
            return 0;
        }
        if (chunk == RETRY_BYTES) {
            return fail("temporary track verification failed");
        }

        ls_diagnostic("retry temporary track verification");
    }
}

static int check_playlist_sizes(const struct section *sec, uint32_t end)
{
    uint32_t pos = sec->body + sec->list;

    for (uint32_t j = 0; j < sec->count; ++j) {
        const uint8_t *pl = db_at(pos, 40);
        uint32_t head, size;

        if (pl == NULL || memcmp(pl, "mhyp", 4)) {
            return fail("invalid playlist");
        }

        head = read_le32(pl + 4);
        size = read_le32(pl + 8);
        if (head < 40 || size < head || size > end - pos || read_le32(pl + 16) > (size - head) / 28) {
            return fail("invalid playlist size");
        }

        pos += size;
    }
    return 0;
}

static int read_import_marker(struct track *t)
{
    const uint8_t *mark = db_at(t->offset + LS_MARK, 4);
    size_t saved = ls_state.scratch_used;

    if (mark == NULL) {
        return -1;
    }
    if (memcmp(mark, "RFS1", 4)) {
        return 0;
    }
    if (load_row(t) < 0) {
        return -1;
    }
    if (is_ours(t->h, t->m, t->ml, &t->in_playlists) && describe_row(t) < 0) {
        return -1;
    }

    t->h = NULL;
    t->m = NULL;
    ls_state.scratch_used = saved;
    return 0;
}

int parse_db(void)
{
    uint32_t o;
    int tracks;

    if (db_copy(0, ls_state.header, sizeof(ls_state.header)) < 0) {
        return -1;
    }

    o = read_le32(ls_state.header + 4);
    ls_state.section_count = ls_state.old_count = 0;
    ls_state.album_section = -1;
    tracks = -1;
    if (memcmp(ls_state.header, "mhbd", 4) || o < sizeof(ls_state.header) || o > ls_state.source.size ||
        read_le32(ls_state.header + 8) != ls_state.source.size) {
        return fail("iTunesDB header not understood");
    }

    while (o < ls_state.source.size) {
        const uint8_t *h = db_at(o, 16);
        uint32_t hl, tl, type;
        struct section *sec;
        int idx;
        const uint8_t *b;

        if (h == NULL || memcmp(h, "mhsd", 4) || ls_state.section_count == 16) {
            return fail("iTunesDB section not understood");
        }

        hl = read_le32(h + 4);
        tl = read_le32(h + 8);
        type = read_le32(h + 12);
        if (hl < 16 || tl < hl || tl > ls_state.source.size - o) {
            return fail("iTunesDB section size bad");
        }

        sec = &ls_state.sections[ls_state.section_count];
        *sec = (struct section){type, o, hl, o + hl, tl - hl, 0, 0};
        o += tl;
        idx = ls_state.section_count++;
        if (type < 1 || type > 4) {
            continue;
        }

        b = db_at(sec->body, 12);
        if (b == NULL || sec->bl < 12) {
            return fail("iTunesDB list bad");
        }

        sec->list = read_le32(b + 4);
        sec->count = read_le32(b + 8);
        if (sec->list < 12 || sec->list > sec->bl || sec->count > (sec->bl - sec->list) / 32) {
            return fail("invalid list count");
        }
        if (type == 1) {
            if (memcmp(b, "mhlt", 4) || tracks >= 0) {
                return fail("iTunesDB track list bad");
            }
            tracks = idx;
        } else if (type == 4) {
            if (memcmp(b, "mhla", 4) || ls_state.album_section >= 0) {
                return fail("iTunesDB album list bad");
            }
            ls_state.album_section = idx;
        } else {
            if (memcmp(b, "mhlp", 4)) {
                return fail("invalid playlist list");
            }
            if (check_playlist_sizes(sec, o) < 0) {
                return -1;
            }
        }
    }
    if (tracks < 0) {
        return fail("missing track list");
    }

    struct section *sec = &ls_state.sections[tracks];

    ls_state.old_count = sec->count;
    ls_state.tmpl_hl = MHIT_DEFLEN;
    uint32_t pos = sec->body + sec->list;

    if ((uint32_t)ls_state.old_count > (sec->bl - sec->list) / 0x170) {
        return fail("invalid track count");
    }

    NEW(ls_state.old_tracks, (ls_state.old_count + 1) * sizeof(*ls_state.old_tracks));
    memset(ls_state.old_tracks, 0, (ls_state.old_count + 1) * sizeof(*ls_state.old_tracks));

    for (int k = 0; k < ls_state.old_count; ++k) {
        const uint8_t *h = db_at(pos, 0x170);
        uint32_t hl, tl;
        struct track *t;

        if (h == NULL || memcmp(h, "mhit", 4)) {
            return fail("iTunesDB track bad");
        }

        hl = read_le32(h + 4);
        tl = read_le32(h + 8);
        if (hl < 0x170 || tl < hl || tl > sec->body + sec->bl - pos) {
            return fail("iTunesDB track size bad");
        }
        if (!k) {
            ls_state.tmpl_hl = hl;
        }
        t = &ls_state.old_tracks[k];
        t->offset = pos;
        t->hl = hl;
        t->ml = tl - hl;
        t->id = read_le32(h + 16);
        t->album = read_le32(h + 0x120);
        memcpy(t->dbid, h + 0x70, 8);
        if (hl >= LS_MARK + 16 && read_import_marker(t) < 0) {
            return -1;
        }

        pos += tl;
    }
    return 0;
}

/* Bucket of an album by its title and artist, both UTF-16 (FNV-1a). */
uint32_t album_bucket(const uint8_t *title, uint32_t tn, const uint8_t *artist, uint32_t an)
{
    uint32_t h = 2166136261u;
    for (uint32_t i = 0; i < tn; i++) {
        h = (h ^ title[i]) * 16777619u;
    }
    h = (h ^ 0xff) * 16777619u;
    for (uint32_t i = 0; i < an; i++) {
        h = (h ^ artist[i]) * 16777619u;
    }
    return (h ^ h >> 16) & (ALBUM_BUCKETS - 1);
}

void album_link(int i)
{
    struct album *a = &ls_state.albums[i];
    int *first = &ls_state.album_buckets[album_bucket(a->k[0], a->kn[0], a->k[1], a->kn[1])];
    a->next = *first;
    *first = i;
    if (a->id > ls_state.album_top) {
        ls_state.album_top = a->id;
    }
}

int load_albums(void)
{
    const struct section *sec;
    uint32_t pos;

    NEW(ls_state.album_buckets, ALBUM_BUCKETS * sizeof(*ls_state.album_buckets));
    for (unsigned i = 0; i < ALBUM_BUCKETS; ++i) {
        ls_state.album_buckets[i] = -1;
    }
    ls_state.album_count = 0;
    ls_state.album_capacity = ls_state.file_count + 1;
    if (ls_state.album_section >= 0) {
        ls_state.album_capacity += ls_state.sections[ls_state.album_section].count;
    }

    NEW(ls_state.albums, ls_state.album_capacity * sizeof(*ls_state.albums));
    if (ls_state.album_section < 0) {
        return 0;
    }

    sec = &ls_state.sections[ls_state.album_section];
    pos = sec->body + sec->list;
    const uint32_t types[] = {200, 201};

    for (uint32_t k = 0; k < sec->count; ++k) {
        const uint8_t *h = db_at(pos, 32);
        uint32_t hl, tl;
        struct album *a;

        if (h == NULL || memcmp(h, "mhia", 4)) {
            return fail("iTunesDB album bad");
        }

        hl = read_le32(h + 4);
        tl = read_le32(h + 8);
        if (hl < 32 || tl < hl || tl > sec->body + sec->bl - pos) {
            return fail("iTunesDB album size bad");
        }

        a = &ls_state.albums[ls_state.album_count++];
        *a = (struct album){.offset = pos, .len = tl, .id = read_le32(h + 16)};
        if (disk_strings(pos + hl, tl - hl, types, 2, a->k, a->kn, 0, NULL) < 0) {
            return -1;
        }

        pos += tl;
    }
    /* Keep the first record first when the source has duplicate albums. */
    for (int i = ls_state.album_count; i--;) {
        album_link(i);
    }
    return 0;
}
